// Split-flap display firmware for Morgan Manly's printed modules, adapted to:
//   ESP32-WROOM-32 devkit (30 pin)
//   4x 74HC595, each driving TWO neighbouring modules' ULN2003 boards
//   8x 28BYJ-48 (5 V)
//   8x A3144 hall sensors all wired onto ONE shared sense line
//   messages over Telegram
// Libraries (Arduino Library Manager): UniversalTelegramBot (Brian Lough), ArduinoJson.
// Board: "ESP32 Dev Module".
//
// How positioning works with one shared sensor wire:
//   * At startup each module is homed on its own while the others stand still, so the
//     sensor line can only be changing because of that module. Each module's real
//     steps-per-turn and the width of its magnet window are measured.
//   * After that, positions are counted in steps. Whenever the sensor line drops while
//     exactly one moving module is expected to be at its magnet, that module is re-synced.

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <UniversalTelegramBot.h>
#include <Preferences.h>
#include "esp_timer.h"

// ===================== USER CONFIG =====================
const char* WIFI_SSID = "your-wifi";
const char* WIFI_PASS = "PASTE_WIFI_PASSWORD_HERE";
const char* BOT_TOKEN = "PASTE_BOT_TOKEN_HERE";
const char* ALLOWED_CHATS[] = { "111111111", "222222222" };   // from @userinfobot

const int NUM_MODULES = 8;
// Flap order on Morgan's drum, starting with the flap at the magnet: blank, A-Z, 0-9.
const char CHARSET[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
const char HEART_CHAR = '~';         // only used if you print a heart flap and put '~' in CHARSET

const int STEPS_PER_REV = 2048;      // nominal; the real value is measured per module at homing
const uint32_t STEP_US = 2200;       // time per step. Lower = faster. Raise if motors skip.
const bool REVERSE = false;          // flip if the drums spin the wrong way
const uint32_t PAGE_HOLD_MS = 4000;  // how long each 8-char page of a long message stays up
const int RESYNC_TOL = 60;           // steps of drift allowed before a re-sync is trusted

const int PIN_DATA = 23;   // 74HC595 #1 (in module 1) pin 14 SER
const int PIN_CLK = 22;    // all 595s pin 11 SRCLK
const int PIN_LATCH = 21;  // all 595s pin 12 RCLK
const int PIN_SENSE = 32;  // shared A3144 output line (internal pull-up)
// =======================================================

const int NUM_CHARS = sizeof(CHARSET) - 1;
const uint8_t PHASES[4] = { 0b0011, 0b0110, 0b1100, 0b1001 };  // two-coil full step

struct Module {
  volatile int pos = 0;          // steps since the magnet's falling edge
  volatile int target = 0;
  volatile bool moving = false;  // moving toward target
  volatile int raw = 0;          // extra raw steps to take (used while homing)
  volatile int spr = STEPS_PER_REV;
  int window = 0;                // how many steps the magnet holds the line low
  int offset = 0;                // steps from magnet edge to the blank flap (calibrated)
  int charIdx = 0;               // character currently wanted
  bool homed = false;
  uint8_t phase = 0;
};
Module mods[NUM_MODULES];

enum HState { H_IDLE, H_SEEK, H_WINDOW, H_LAP, H_PARK, H_DONE, H_FAIL };
volatile int homingIdx = -1;
volatile HState hstate = H_IDLE;
volatile int hcount = 0;
bool lastSense = false;

portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
Preferences prefs;
WiFiClientSecure tls;
UniversalTelegramBot bot(BOT_TOKEN, tls);

// ---------- low level ----------
void writeShift(uint32_t bits) {
  digitalWrite(PIN_LATCH, LOW);
  for (int chip = 3; chip >= 0; chip--) {            // farthest chip first; chip 0 sits in module 1
    uint8_t b = (bits >> (chip * 8)) & 0xFF;
    for (int i = 7; i >= 0; i--) {
      digitalWrite(PIN_DATA, (b >> i) & 1);
      digitalWrite(PIN_CLK, HIGH);
      digitalWrite(PIN_CLK, LOW);
    }
  }
  digitalWrite(PIN_LATCH, HIGH);
}

int charStep(const Module& m, int idx) {
  long s = m.offset + lroundf((float)idx * m.spr / NUM_CHARS);
  return ((s % m.spr) + m.spr) % m.spr;
}
int distToZero(const Module& m) {                   // how far pos is from the magnet edge
  int d = m.pos % m.spr;
  return min(d, m.spr - d);
}

// Runs every STEP_US in the esp_timer task, so Telegram/WiFi never stall the motors.
void stepTick(void*) {
  uint32_t bits = 0;
  portENTER_CRITICAL(&mux);
  bool sense = digitalRead(PIN_SENSE) == LOW;       // A3144 pulls low at its magnet
  bool fall = sense && !lastSense, rise = !sense && lastSense;
  lastSense = sense;

  // re-sync during normal moves: only trust an edge one moving module can explain
  if (fall && homingIdx < 0) {
    int who = -1, n = 0;
    for (int i = 0; i < NUM_MODULES; i++)
      if (mods[i].moving && distToZero(mods[i]) <= RESYNC_TOL) { who = i; n++; }
    if (n == 1) mods[who].pos = 0;
  }

  // homing state machine for the one module being homed
  if (homingIdx >= 0) {
    Module& m = mods[homingIdx];
    if (hstate == H_SEEK && fall) { m.pos = 0; hcount = 0; hstate = H_WINDOW; }
    else if (hstate == H_WINDOW && rise) { m.window = hcount; hstate = H_LAP; }
    else if (hstate == H_LAP && fall) {
      if (hcount > STEPS_PER_REV * 9 / 10 && hcount < STEPS_PER_REV * 11 / 10) m.spr = hcount;
      m.pos = 0; m.raw = m.window + 60; hstate = H_PARK;   // park just past the window so the line goes high
    }
    else if (hstate == H_PARK && m.raw == 0) { m.homed = true; hstate = H_DONE; }
    if ((hstate == H_SEEK || hstate == H_WINDOW || hstate == H_LAP) && hcount > STEPS_PER_REV * 3) hstate = H_FAIL;
  }

  for (int i = 0; i < NUM_MODULES; i++) {
    Module& m = mods[i];
    bool step = false;
    if (i == homingIdx && (hstate == H_SEEK || hstate == H_WINDOW || hstate == H_LAP)) step = true;
    else if (m.raw > 0) { m.raw--; step = true; }
    else if (m.moving) { if (m.pos == m.target) m.moving = false; else step = true; }
    if (!step) continue;
    m.phase = REVERSE ? (m.phase + 3) & 3 : (m.phase + 1) & 3;
    m.pos = (m.pos + 1) % m.spr;
    if (i == homingIdx) hcount++;
    bits |= (uint32_t)PHASES[m.phase] << (i * 4);
  }
  portEXIT_CRITICAL(&mux);
  writeShift(bits);   // modules that didn't step get 0 = coils off, no heat
}

// ---------- control ----------
bool allIdle() {
  for (int i = 0; i < NUM_MODULES; i++) if (mods[i].moving || mods[i].raw > 0) return false;
  return homingIdx < 0;
}
void waitIdle(uint32_t timeoutMs) {
  uint32_t t = millis();
  while (!allIdle() && millis() - t < timeoutMs) delay(5);
}
void rawMove(int i, int steps) {
  portENTER_CRITICAL(&mux); mods[i].raw = steps; portEXIT_CRITICAL(&mux);
}

// Blocking: home every module one at a time. Returns a short report.
String homeAll() {
  for (int i = 0; i < NUM_MODULES; i++) { mods[i].moving = false; mods[i].raw = 0; mods[i].homed = false; }
  // 1. If some drum is parked on its magnet the line is held low: nudge modules until it frees up.
  for (int pass = 0; pass < 3 && digitalRead(PIN_SENSE) == LOW; pass++)
    for (int i = 0; i < NUM_MODULES && digitalRead(PIN_SENSE) == LOW; i++) { rawMove(i, 400); waitIdle(3000); delay(20); }
  if (digitalRead(PIN_SENSE) == LOW) return "Sensor line stuck low: check the sense wiring.";

  // 2. Home each module alone.
  String report;
  for (int i = 0; i < NUM_MODULES; i++) {
    portENTER_CRITICAL(&mux);
    hcount = 0; hstate = H_SEEK; homingIdx = i; lastSense = false;
    portEXIT_CRITICAL(&mux);
    uint32_t t = millis();
    while (hstate != H_DONE && hstate != H_FAIL && millis() - t < 30000) delay(5);
    if (hstate != H_DONE) report += "Module " + String(i + 1) + ": magnet not found\n";
    portENTER_CRITICAL(&mux); homingIdx = -1; hstate = H_IDLE; mods[i].raw = 0; portEXIT_CRITICAL(&mux);
  }
  // 3. Everyone to their current character together.
  for (int i = 0; i < NUM_MODULES; i++) {
    portENTER_CRITICAL(&mux);
    if (mods[i].homed) { mods[i].target = charStep(mods[i], mods[i].charIdx); mods[i].moving = true; }
    portEXIT_CRITICAL(&mux);
  }
  return report.length() ? report : "All 8 modules homed.";
}

void showText(const String& s) {   // s is exactly NUM_MODULES chars
  for (int i = 0; i < NUM_MODULES; i++) {
    const char* p = strchr(CHARSET, s[i]);
    int idx = p ? p - CHARSET : 0;
    portENTER_CRITICAL(&mux);
    Module& m = mods[i];
    m.charIdx = idx;
    if (m.homed) { m.target = charStep(m, idx); m.moving = (m.pos != m.target); }
    portEXIT_CRITICAL(&mux);
  }
}

String normalize(String in) {
  in.replace("<3", String(HEART_CHAR));
  in.replace("\xE2\x9D\xA4\xEF\xB8\x8F", String(HEART_CHAR));
  in.replace("\xE2\x9D\xA4", String(HEART_CHAR));
  String out;
  for (unsigned i = 0; i < in.length(); i++) {
    char c = toupper((unsigned char)in[i]);
    if ((unsigned char)c >= 0x80) { while (i + 1 < in.length() && ((unsigned char)in[i + 1] & 0xC0) == 0x80) i++; c = ' '; }
    out += (c != '\0' && strchr(CHARSET, c)) ? c : ' ';
  }
  return out;
}

// ---------- pages ----------
String pages[32];
int pageCount = 0, pageIdx = 0;
uint32_t pageShownAt = 0;
bool pageWaiting = false;

void queueMessage(String text) {
  text = normalize(text);
  pageCount = 0; pageIdx = 0;
  String line;
  int start = 0;
  while (start <= (int)text.length() && pageCount < 32) {
    int sp = text.indexOf(' ', start);
    String word = text.substring(start, sp < 0 ? text.length() : sp);
    start = (sp < 0) ? text.length() + 1 : sp + 1;
    while (word.length() > NUM_MODULES && pageCount < 31) {
      if (line.length()) { pages[pageCount++] = line; line = ""; }
      pages[pageCount++] = word.substring(0, NUM_MODULES);
      word = word.substring(NUM_MODULES);
    }
    if (!word.length()) continue;
    if (line.length() + (line.length() ? 1 : 0) + word.length() > NUM_MODULES) { pages[pageCount++] = line; line = ""; }
    line += (line.length() ? " " : "") + word;
  }
  if (line.length() && pageCount < 32) pages[pageCount++] = line;
  if (pageCount == 0) pages[pageCount++] = "";
  for (int i = 0; i < pageCount; i++) while (pages[i].length() < NUM_MODULES) pages[i] += ' ';
  showText(pages[0]);
  pageWaiting = true; pageShownAt = 0;
}

void servicePages() {
  if (!pageWaiting || !allIdle()) return;
  if (pageShownAt == 0) { pageShownAt = millis(); return; }
  if (pageIdx + 1 >= pageCount) { pageWaiting = false; return; }
  if (millis() - pageShownAt >= PAGE_HOLD_MS) { showText(pages[++pageIdx]); pageShownAt = 0; }
}

// ---------- telegram ----------
bool allowed(const String& id) {
  for (auto c : ALLOWED_CHATS) if (id == c) return true;
  return false;
}
void saveOffsets() {
  for (int i = 0; i < NUM_MODULES; i++) prefs.putInt(("o" + String(i)).c_str(), mods[i].offset);
}

void handleMessage(const String& chat, String text) {
  text.trim();
  if (text == "/start" || text == "/help") {
    bot.sendMessage(chat, "Send any text to show it (8 per page, <3 = heart if you printed one).\n"
                          "/home - re-home all modules (about a minute)\n"
                          "/nudge N D - shift module N (1-8) by D steps, e.g. /nudge 3 -12\n"
                          "/cal N S - set module N offset to S steps\n/status - offsets, turns, errors");
  } else if (text == "/home") {
    bot.sendMessage(chat, "Homing, about a minute...");
    bot.sendMessage(chat, homeAll());
  } else if (text.startsWith("/cal ") || text.startsWith("/nudge ")) {
    bool nudge = text.startsWith("/nudge ");
    int a = text.indexOf(' '), b = text.indexOf(' ', a + 1);
    int n = text.substring(a + 1, b).toInt() - 1;
    int v = text.substring(b + 1).toInt();
    if (b < 0 || n < 0 || n >= NUM_MODULES) { bot.sendMessage(chat, "Usage: /nudge N D or /cal N S"); return; }
    mods[n].offset = nudge ? mods[n].offset + v : v;
    saveOffsets();
    portENTER_CRITICAL(&mux);
    if (mods[n].homed) { mods[n].target = charStep(mods[n], mods[n].charIdx); mods[n].moving = true; }  // goes forward round to the new spot
    portEXIT_CRITICAL(&mux);
    bot.sendMessage(chat, "Module " + String(n + 1) + " offset = " + String(mods[n].offset));
  } else if (text == "/status") {
    String s;
    for (int i = 0; i < NUM_MODULES; i++)
      s += String(i + 1) + ": offset " + mods[i].offset + ", " + mods[i].spr + " steps/turn, window " +
           mods[i].window + (mods[i].homed ? "" : ", NOT HOMED") + "\n";
    bot.sendMessage(chat, s);
  } else {
    queueMessage(text);
    String shown;
    for (int i = 0; i < pageCount; i++) { if (i) shown += " | "; shown += pages[i]; }
    shown.replace(String(HEART_CHAR), "<3");
    bot.sendMessage(chat, "Showing: " + shown);
  }
}

void pollTelegram() {
  static uint32_t last = 0;
  if (millis() - last < 1000) return;
  last = millis();
  int n = bot.getUpdates(bot.last_message_received + 1);
  while (n) {
    for (int i = 0; i < n; i++) {
      String chat = bot.messages[i].chat_id;
      if (allowed(chat)) handleMessage(chat, bot.messages[i].text);
    }
    n = bot.getUpdates(bot.last_message_received + 1);
  }
}

// ---------- setup / loop ----------
void setup() {
  Serial.begin(115200);
  pinMode(PIN_DATA, OUTPUT); pinMode(PIN_CLK, OUTPUT); pinMode(PIN_LATCH, OUTPUT);
  writeShift(0);
  pinMode(PIN_SENSE, INPUT_PULLUP);

  prefs.begin("flap", false);
  for (int i = 0; i < NUM_MODULES; i++) mods[i].offset = prefs.getInt(("o" + String(i)).c_str(), 300);

  esp_timer_handle_t t;
  esp_timer_create_args_t args = {};
  args.callback = &stepTick;
  args.name = "step";
  esp_timer_create(&args, &t);
  esp_timer_start_periodic(t, STEP_US);

  Serial.println(homeAll());

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) delay(300);
  tls.setCACert(TELEGRAM_CERTIFICATE_ROOT);
  Serial.println("WiFi up: " + WiFi.localIP().toString());
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) { WiFi.reconnect(); delay(1000); return; }
  pollTelegram();
  servicePages();
  delay(10);
}
