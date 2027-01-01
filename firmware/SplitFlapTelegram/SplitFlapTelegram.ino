// Split-flap display firmware for Morgan Manly's printed modules, adapted to:
//   ESP32-WROOM-32 devkit (30 pin)
//   4x 74HC595, each driving TWO neighbouring modules' ULN2003 boards
//   8x 28BYJ-48 (5 V)
//   8x A3144 hall sensors all wired onto ONE shared sense line
//   messages over Telegram
// Libraries (Arduino Library Manager): UniversalTelegramBot (Brian Lough),
//   ArduinoJson (6.21.x, NOT 7.x), WiFiManager (tzapu).
// Board: "ESP32 Dev Module".
//
// Setup (like the jar):
//   1. Power it. It homes the drums, then makes a WiFi called SETUP_AP_NAME.
//   2. Join that WiFi on a phone; a setup page opens (or go to 192.168.4.1). Pick home WiFi, save.
//   3. On the same WiFi open http://splitflap.local (or the IP the bot sends you).
//      Settings page: send a message, home, calibrate each module, speed, page time, startup text.
//   Changed WiFi? Telegram /wifireset or the "Forget WiFi" button, and it reopens the setup WiFi.
//
// How positioning works with one shared sensor wire:
//   * At startup each module is homed on its own while the others stand still, so the
//     sensor line can only be changing because of that module. Each module's real
//     steps-per-turn and the width of its magnet window are measured.
//   * After that, positions are counted in steps. Whenever the sensor line drops while
//     exactly one moving module is expected to be at its magnet, that module is re-synced.

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <WiFiManager.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <UniversalTelegramBot.h>
#include <Preferences.h>
#include "esp_timer.h"

#include "secrets.h"   // bot token, allowed chats, setup WiFi + settings password. See secrets.example.h.
#include "flaptext.h"

// ===================== USER CONFIG =====================
const int NUM_MODULES = 8;
const int STEPS_PER_REV = 2048;      // nominal; the real value is measured per module at homing
const uint32_t STEP_US_DEFAULT = 2200;  // time per step (settings page can change it). Lower = faster.
const bool REVERSE = false;          // flip if the drums spin the wrong way
const int RESYNC_TOL = 60;           // steps of drift allowed before a re-sync is trusted

const int PIN_DATA = 23;   // 74HC595 #1 (in module 1) pin 14 SER
const int PIN_CLK = 22;    // all 595s pin 11 SRCLK
const int PIN_LATCH = 21;  // all 595s pin 12 RCLK
const int PIN_SENSE = 32;  // shared A3144 output line (internal pull-up)
// =======================================================
// Flap order, starting at the magnet: blank, A-Z, then 0-9 or the ten emojis (see flaptext.h).
// Which of the two this board has is picked on the settings page, so both boards run the same code.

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
WiFiManager wm;
WebServer server(80);
esp_timer_handle_t stepTimer;

// Settings kept in flash (settings page)
struct Settings {
  String name = "Split-Flap";     // page title
  String bootMsg = "HELLO";       // shown after homing at power-up
  int holdS = 4;                  // seconds each page of a long message stays up
  int stepUs = STEP_US_DEFAULT;
  int flapSet = NUMBERS;          // last 10 flaps: NUMBERS, EMOJI_SET_1 or EMOJI_SET_2
} cfg;
String lastReport = "Not homed yet.";
String lastShown = "";
volatile bool homeRequested = false;
bool webStarted = false, wasConnected = false, sentOnline = false;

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

// Runs every cfg.stepUs in the esp_timer task, so Telegram/WiFi never stall the motors.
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
    int idx = max(0, flapIndex(s[i], cfg.flapSet));   // no such flap = blank
    portENTER_CRITICAL(&mux);
    Module& m = mods[i];
    m.charIdx = idx;
    if (m.homed) { m.target = charStep(m, idx); m.moving = (m.pos != m.target); }
    portEXIT_CRITICAL(&mux);
  }
}

// ---------- pages ----------
String pages[32];
int pageCount = 0, pageIdx = 0;
uint32_t pageShownAt = 0;
bool pageWaiting = false;

void queueMessage(String text) {
  text = normalize(text, cfg.flapSet);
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
  lastShown = text;
  for (int i = 0; i < pageCount; i++) while (pages[i].length() < NUM_MODULES) pages[i] += ' ';
  showText(pages[0]);
  pageWaiting = true; pageShownAt = 0;
}

void servicePages() {
  if (!pageWaiting || !allIdle()) return;
  if (pageShownAt == 0) { pageShownAt = millis(); return; }
  if (pageIdx + 1 >= pageCount) { pageWaiting = false; return; }
  if (millis() - pageShownAt >= (uint32_t)cfg.holdS * 1000) { showText(pages[++pageIdx]); pageShownAt = 0; }
}

// ---------- settings storage ----------
void loadSettings() {
  for (int i = 0; i < NUM_MODULES; i++) mods[i].offset = prefs.getInt(("o" + String(i)).c_str(), 300);
  cfg.name = prefs.getString("name", cfg.name);
  cfg.bootMsg = prefs.getString("boot", cfg.bootMsg);
  cfg.holdS = constrain(prefs.getInt("hold", cfg.holdS), 2, 15);
  cfg.stepUs = constrain(prefs.getInt("step", cfg.stepUs), 1600, 4000);
  cfg.flapSet = constrain(prefs.getInt("flaps", cfg.flapSet), NUMBERS, EMOJI_SET_2);
}
void saveSettings() {
  prefs.putString("name", cfg.name);
  prefs.putString("boot", cfg.bootMsg);
  prefs.putInt("hold", cfg.holdS);
  prefs.putInt("step", cfg.stepUs);
  prefs.putInt("flaps", cfg.flapSet);
}
void saveOffsets() {
  for (int i = 0; i < NUM_MODULES; i++) prefs.putInt(("o" + String(i)).c_str(), mods[i].offset);
}
void applySpeed() {
  esp_timer_stop(stepTimer);
  esp_timer_start_periodic(stepTimer, cfg.stepUs);
}
void reaim(int n) {   // after an offset change, go forward round to the new spot
  portENTER_CRITICAL(&mux);
  if (mods[n].homed) { mods[n].target = charStep(mods[n], mods[n].charIdx); mods[n].moving = true; }
  portEXIT_CRITICAL(&mux);
}
String settingsUrl() { return "http://splitflap.local  (or http://" + WiFi.localIP().toString() + ")"; }

// ---------- telegram ----------
bool allowed(const String& id) {
  for (auto c : ALLOWED_CHATS) if (id == c) return true;
  return false;
}

void handleMessage(const String& chat, String text) {
  text.trim();
  if (text == "/start" || text == "/help") {
    bot.sendMessage(chat, String("Send any text to show it, 8 per page.\n") +
                          (cfg.flapSet != NUMBERS ? "Emojis: " + readable("\x01\x02\x03\x04\x05\x06\x07\x08\x09\x0A", cfg.flapSet) + " (<3 also works). Numbers get spelled out.\n"
                                          : String("Letters and numbers only.\n")) +
                          "/home - re-home all modules (about a minute)\n"
                          "/nudge N D - shift module N (1-8) by D steps, e.g. /nudge 3 -12\n"
                          "/cal N S - set module N offset to S steps\n/status - offsets, turns, errors\n"
                          "/settings - link to the settings page\n/wifireset - forget WiFi, reopen setup");
  } else if (text == "/home") {
    bot.sendMessage(chat, "Homing, about a minute...");
    lastReport = homeAll();
    bot.sendMessage(chat, lastReport);
  } else if (text.startsWith("/cal ") || text.startsWith("/nudge ")) {
    bool nudge = text.startsWith("/nudge ");
    int a = text.indexOf(' '), b = text.indexOf(' ', a + 1);
    int n = text.substring(a + 1, b).toInt() - 1;
    int v = text.substring(b + 1).toInt();
    if (b < 0 || n < 0 || n >= NUM_MODULES) { bot.sendMessage(chat, "Usage: /nudge N D or /cal N S"); return; }
    mods[n].offset = nudge ? mods[n].offset + v : v;
    saveOffsets();
    reaim(n);
    bot.sendMessage(chat, "Module " + String(n + 1) + " offset = " + String(mods[n].offset));
  } else if (text == "/status") {
    String s;
    for (int i = 0; i < NUM_MODULES; i++)
      s += String(i + 1) + ": offset " + mods[i].offset + ", " + mods[i].spr + " steps/turn, window " +
           mods[i].window + (mods[i].homed ? "" : ", NOT HOMED") + "\n";
    s += "WiFi " + String(WiFi.RSSI()) + " dBm. Settings: " + settingsUrl();
    bot.sendMessage(chat, s);
  } else if (text == "/settings") {
    bot.sendMessage(chat, "Settings page (same WiFi): " + settingsUrl());
  } else if (text == "/wifireset") {
    bot.sendMessage(chat, "Forgetting WiFi and restarting into setup (join \"" + String(SETUP_AP_NAME) + "\").");
    delay(500);
    wm.resetSettings();
    ESP.restart();
  } else {
    queueMessage(text);
    String shown;
    for (int i = 0; i < pageCount; i++) { if (i) shown += " | "; shown += pages[i]; }
    bot.sendMessage(chat, "Showing: " + readable(shown, cfg.flapSet));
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

// ---------- settings page ----------
bool authed() {
  if (strlen(SETTINGS_PASSWORD) == 0) return true;
  if (server.authenticate("flap", SETTINGS_PASSWORD)) return true;
  server.requestAuthentication();
  return false;
}
String esc(String s) {
  s.replace("&", "&amp;"); s.replace("<", "&lt;"); s.replace(">", "&gt;");
  s.replace("'", "&#39;"); s.replace("\"", "&quot;");
  return s;
}
void redirect(const String& msg) {
  String m = msg; m.replace(" ", "+");
  server.sendHeader("Location", "/?ok=" + m);
  server.send(303);
}

void handleRoot() {
  if (!authed()) return;
  String h;
  h.reserve(9000);
  h += F("<!doctype html><html><head><meta charset='utf-8'>"
         "<meta name='viewport' content='width=device-width,initial-scale=1'><title>");
  h += esc(cfg.name);
  h += F("</title><style>"
         "body{font-family:-apple-system,system-ui,sans-serif;background:#111;color:#eee;"
         "margin:0 auto;padding:20px;max-width:480px}"
         "h1{font-size:22px}h2{font-size:17px;margin:28px 0 0;color:#cfcfcf;border-top:1px solid #333;padding-top:18px}"
         "label{display:block;margin:14px 0 6px;font-size:15px;color:#bbb}"
         "input[type=text],input[type=number],select{width:100%;font-size:17px;padding:10px;border-radius:10px;"
         "border:0;background:#222;color:#eee;box-sizing:border-box}"
         "input[type=range]{width:100%}"
         "button{width:100%;font-size:17px;padding:14px;margin-top:12px;border:0;border-radius:12px;"
         "background:#e5e5e5;color:#111;font-weight:600}"
         "button.alt{background:#333;color:#eee}button.warn{background:#5a1d1d;color:#fff}"
         ".board{display:flex;gap:4px;margin:14px 0}.board span{flex:1;background:#000;color:#bdbdbd;"
         "font:700 26px/48px ui-monospace,monospace;text-align:center;border-radius:4px;border:1px solid #2a2a2a}"
         ".ok{background:#1f3d1f;padding:10px;border-radius:10px}"
         ".row{display:flex;gap:8px}.row>*{flex:1}"
         ".grid{display:grid;grid-template-columns:repeat(4,1fr);gap:8px}"
         ".grid input{text-align:center}small{color:#888}"
         "</style></head><body>");
  h += "<h1>" + esc(cfg.name) + "</h1>";
  if (server.hasArg("ok")) h += "<p class='ok'>" + esc(server.arg("ok")) + "</p>";

  // what the board shows right now
  String now = (pageCount > 0) ? pages[pageIdx] : String("        ");
  h += F("<div class='board'>");
  for (int i = 0; i < NUM_MODULES; i++) {
    char c = (i < (int)now.length()) ? now[i] : ' ';
    if (c == ' ') h += F("<span>&nbsp;</span>");
    else h += "<span>" + readable(String(c), cfg.flapSet) + "</span>";
  }
  h += F("</div>");

  h += F("<form method='post' action='/show'><label>Show a message</label>"
         "<input type='text' name='t' maxlength='200' placeholder='Type anything'>"
         "<button type='submit'>Show it</button></form>");
  h += F("<form method='post' action='/action'><div class='row'>"
         "<button class='alt' name='a' value='clear'>Clear</button>"
         "<button class='alt' name='a' value='home'>Re-home</button></div></form>");
  h += "<small>Homing: " + esc(lastReport) + "</small>";

  h += F("<form method='post' action='/save'><h2>General</h2>");
  h += "<label>Board name (page title)</label><input type='text' name='name' maxlength='24' value='" + esc(cfg.name) + "'>";
  h += "<label>Startup message (shown after power-up)</label><input type='text' name='boot' maxlength='64' value='" + esc(cfg.bootMsg) + "'>";
  h += "<label>Seconds per page of a long message: " + String(cfg.holdS) + "</label>"
       "<input type='range' name='hold' min='2' max='15' value='" + String(cfg.holdS) + "'>";
  h += F("<label>Flip speed</label><select name='step'>");
  const int speeds[] = {3200, 2600, 2200, 1900, 1700};
  const char* names[] = {"Slow (quietest)", "Relaxed", "Normal", "Fast", "Fastest (may skip)"};
  for (int i = 0; i < 5; i++)
    h += "<option value='" + String(speeds[i]) + "'" + (cfg.stepUs == speeds[i] ? " selected" : "") + ">" + names[i] + "</option>";
  h += F("</select><label>Last 10 flaps on this board</label><select name='flaps'>");
  for (int i = NUMBERS; i <= EMOJI_SET_2; i++)
    h += "<option value='" + String(i) + "'" + (cfg.flapSet == i ? " selected" : "") + ">" +
         (i == NUMBERS ? String("Numbers 0-9") : "Set " + String(i) + ": " + readable("\x01\x02\x03\x04\x05\x06\x07\x08\x09\x0A", i)) + "</option>";
  h += F("</select><button type='submit'>Save</button></form>");

  h += F("<form method='post' action='/cal'><h2>Calibrate letters</h2>"
         "<small>Show a test pattern, then raise a module's number if its letter stops early, lower it if it overshoots. "
         "About 55 steps = one letter.</small><div class='grid' style='margin-top:12px'>");
  for (int i = 0; i < NUM_MODULES; i++)
    h += "<div><small>" + String(i + 1) + (mods[i].homed ? "" : " !") + "</small><input type='number' name='o" + String(i) +
         "' value='" + String(mods[i].offset) + "'></div>";
  h += F("</div><button type='submit'>Save offsets</button></form>");
  h += F("<form method='post' action='/action'><div class='row'>"
         "<button class='alt' name='a' value='blank'>All blank</button>"
         "<button class='alt' name='a' value='abc'>ABCDEFGH</button>"
         "<button class='alt' name='a' value='extra'>");
  h += cfg.flapSet != NUMBERS ? "First 8 emojis" : "12345678";
  h += F("</button></div></form>");

  h += F("<h2>Status</h2><small>");
  for (int i = 0; i < NUM_MODULES; i++)
    h += "Module " + String(i + 1) + ": " + (mods[i].homed ? "homed, " : "NOT homed, ") + String(mods[i].spr) +
         " steps/turn, window " + String(mods[i].window) + "<br>";
  h += "WiFi " + esc(WiFi.SSID()) + ", " + String(WiFi.RSSI()) + " dBm, IP " + WiFi.localIP().toString() + "</small>";
  h += F("<form method='post' action='/action' onsubmit=\"return confirm('Forget WiFi and restart into setup?')\">"
         "<button class='warn' name='a' value='wifi'>Forget WiFi</button></form></body></html>");
  server.send(200, "text/html", h);
}

void handleShow() {
  if (!authed()) return;
  String t = server.arg("t");
  if (t.length()) queueMessage(t);
  redirect("Showing it.");
}

void handleSave() {
  if (!authed()) return;
  if (server.hasArg("name")) { String n = server.arg("name"); n.trim(); if (n.length()) cfg.name = n.substring(0, 24); }
  if (server.hasArg("boot")) cfg.bootMsg = server.arg("boot").substring(0, 64);
  if (server.hasArg("hold")) cfg.holdS = constrain(server.arg("hold").toInt(), 2, 15);
  if (server.hasArg("step")) cfg.stepUs = constrain(server.arg("step").toInt(), 1600, 4000);
  if (server.hasArg("flaps")) cfg.flapSet = constrain(server.arg("flaps").toInt(), NUMBERS, EMOJI_SET_2);
  saveSettings();
  applySpeed();
  redirect("Saved.");
}

void handleCal() {
  if (!authed()) return;
  for (int i = 0; i < NUM_MODULES; i++) {
    String k = "o" + String(i);
    if (!server.hasArg(k)) continue;
    int v = server.arg(k).toInt();
    if (v != mods[i].offset) { mods[i].offset = v; reaim(i); }
  }
  saveOffsets();
  redirect("Offsets saved.");
}

void handleAction() {
  if (!authed()) return;
  String a = server.arg("a");
  if (a == "clear") { queueMessage(""); redirect("Cleared."); }
  else if (a == "home") { homeRequested = true; redirect("Homing, about a minute. Refresh to see the result."); }
  else if (a == "blank") { queueMessage(""); redirect("All blank."); }
  else if (a == "abc") { queueMessage("ABCDEFGH"); redirect("Showing ABCDEFGH."); }
  else if (a == "extra") {
    queueMessage(cfg.flapSet != NUMBERS ? readable("\x01\x02\x03\x04\x05\x06\x07\x08", cfg.flapSet) : String("12345678"));
    redirect("Showing the test pattern.");
  }
  else if (a == "wifi") {
    server.send(200, "text/html", "<meta name='viewport' content='width=device-width'><body style='font-family:sans-serif'>"
                "Forgetting WiFi. Join <b>" + esc(SETUP_AP_NAME) + "</b> to set it up again.</body>");
    delay(800);
    wm.resetSettings();
    ESP.restart();
  } else redirect("Unknown action.");
}

void startWeb() {
  MDNS.end();
  if (MDNS.begin("splitflap")) MDNS.addService("http", "tcp", 80);
  if (!webStarted) {
    server.on("/", HTTP_GET, handleRoot);
    server.on("/show", HTTP_POST, handleShow);
    server.on("/save", HTTP_POST, handleSave);
    server.on("/cal", HTTP_POST, handleCal);
    server.on("/action", HTTP_POST, handleAction);
    server.begin();
    webStarted = true;
  }
}

// ---------- setup / loop ----------
void setup() {
  Serial.begin(115200);
  pinMode(PIN_DATA, OUTPUT); pinMode(PIN_CLK, OUTPUT); pinMode(PIN_LATCH, OUTPUT);
  writeShift(0);
  pinMode(PIN_SENSE, INPUT_PULLUP);

  prefs.begin("flap", false);
  loadSettings();

  esp_timer_create_args_t args = {};
  args.callback = &stepTick;
  args.name = "step";
  esp_timer_create(&args, &stepTimer);
  esp_timer_start_periodic(stepTimer, cfg.stepUs);

  lastReport = homeAll();
  Serial.println(lastReport);
  queueMessage(cfg.bootMsg);

  // WiFi: saved network, or a setup WiFi with a captive page (non-blocking, like the jar)
  WiFi.mode(WIFI_STA);
  wm.setConfigPortalBlocking(false);
  wm.setConnectTimeout(20);
  wm.setConfigPortalTimeout(0);
  wm.setTitle("Split-Flap setup");
  if (wm.autoConnect(SETUP_AP_NAME, SETUP_AP_PASSWORD)) Serial.println("WiFi up: " + WiFi.localIP().toString());
  else Serial.println("No WiFi yet: setup WiFi \"" + String(SETUP_AP_NAME) + "\" is open");

  bot.maxMessageLength = 8192;   // an emoji takes 12 bytes in Telegram's JSON; the default 1500 cuts off long messages
  tls.setInsecure();   // same choice as the jar: skips Telegram certificate checking
}

void loop() {
  wm.process();
  bool portal = wm.getConfigPortalActive();
  bool connected = WiFi.status() == WL_CONNECTED;

  if (connected && !portal) {
    if (!webStarted || !wasConnected) startWeb();
    server.handleClient();
    if (!sentOnline) {
      sentOnline = true;
      bot.sendMessage(ALLOWED_CHATS[0], cfg.name + " is online. Settings: " + settingsUrl());
    }
    pollTelegram();
  }
  wasConnected = connected && !portal;

  if (homeRequested) {
    homeRequested = false;
    lastReport = homeAll();
  }
  servicePages();
  delay(5);
}
