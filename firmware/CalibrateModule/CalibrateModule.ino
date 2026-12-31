// Calibrate ONE split-flap module on the bench, from a phone. No Serial Monitor, no extra libraries.
// Board: "ESP32 Dev Module".
//
// Wiring (same as MotorHallTest, no 74HC595)
//   ULN2003 IN1..IN4  -> GPIO 25, 26, 27, 14
//   ULN2003 + / -     -> VIN (5 V) / GND
//   A3144 VCC / GND   -> VIN (5 V) / GND
//   A3144 OUT         -> GPIO 32   (LOW when the magnet's south face is close)
//
// Use
//   1. Upload, then power the ESP32 from a 5 V 2 A phone charger instead of the computer.
//   2. On a phone join the WiFi "FlapCal", password "flapflap". Stay on it if it says "no internet".
//   3. Open http://192.168.4.1 and work down the page.
//   Nothing moves until you press something. BOOT button: stop if moving, otherwise find the magnet.
//   The blue LED is on while the sensor sees the magnet.
//
// It uses the same full steps, zero point and flap maths as SplitFlapTelegram.ino,
// so the offset it finds can be typed straight into that firmware's settings page.

#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include "esp_timer.h"

const char* AP_NAME = "FlapCal";
const char* AP_PASS = "flapflap";        // at least 8 characters

const int COIL[4] = {25, 26, 27, 14};
const int HALL = 32;
const int LED = 2;
const int BUTTON = 0;                    // BOOT

const int NUM_FLAPS = 37;                // blank, A-Z, then ten digits or emojis
const int NOMINAL = 2048;                // full steps per drum turn; the real number is measured
const int RESYNC_TOL = 60;               // same as the main firmware: more drift than this is a fault
const int MAX_TURNS = 20;
const uint8_t PHASES[4] = {0b0011, 0b0110, 0b1100, 0b1001};   // two-coil full step, bit 0 = IN1

// Saved in flash
bool reverseDir = true;                  // a guess; button 1 on the page checks it
int offsetSteps = 300;                   // magnet edge -> middle of the blank flap
int spr = NOMINAL;                       // measured steps per turn
int stepUs = 3200;                       // time per step
bool calibrated = false;

// Shared with the step timer
enum Job { IDLE, MOVE, MEASURE };
enum Fail { NO_FAULT, NO_MAGNET, STUCK_LOW, LOST };
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
volatile Job job = IDLE;
volatile Fail fail = NO_FAULT;
volatile bool sense = false, homed = false;
volatile int pos = 0;                    // steps since the magnet's falling edge
volatile int todo = 0;                   // steps left in a MOVE
volatile int sinceFall = 0, turnsWanted = 0, turnsDone = -1, window = 0;
volatile int lap[MAX_TURNS];
volatile int glitches = 0, missed = 0, passes = 0, lastDrift = 0, worstDrift = 0;
volatile bool sawHigh = false, seenThisTurn = true;
int phase = 0;

esp_timer_handle_t timer;
Preferences prefs;
WebServer server(80);
int shown = -1;                          // flap we last asked for, -1 = unknown
bool walking = false;
uint32_t restedAt = 0;
String note = "Ready. Nothing has moved yet.";

void coils(uint8_t bits) {
  for (int i = 0; i < 4; i++) digitalWrite(COIL[i], (bits >> i) & 1);
}

// Runs every stepUs microseconds, so the web page can't stall the motor.
void tick(void*) {
  portENTER_CRITICAL(&mux);
  // three matching reads, or keep the old value: ignores motor noise on the wire
  int low = 0;
  for (int i = 0; i < 3; i++) low += digitalRead(HALL) == LOW;
  bool was = sense;
  if (low == 3) sense = true;
  if (low == 0) sense = false;
  bool fall = sense && !was, rise = !sense && was;
  if (!sense) sawHigh = true;

  if (job == MEASURE) {
    if (fall) {
      if (turnsDone < 0) { turnsDone = 0; sinceFall = 0; }
      else if (sinceFall < NOMINAL / 2) glitches++;                 // second edge in one turn
      else { lap[turnsDone] = sinceFall; turnsDone++; sinceFall = 0; }
      if (sinceFall == 0) pos = 0;
      if (turnsDone >= turnsWanted) {
        long sum = 0;
        for (int i = 0; i < turnsDone; i++) sum += lap[i];
        spr = (sum + turnsDone / 2) / turnsDone;
        homed = true; seenThisTurn = true; job = IDLE;
      }
    } else if (rise && turnsDone >= 0 && sinceFall < NOMINAL / 2) window = sinceFall;
    if (job == MEASURE && sinceFall > NOMINAL * 5 / 2) {
      fail = turnsDone >= 0 ? LOST : (sawHigh ? NO_MAGNET : STUCK_LOW);
      homed = false; job = IDLE;
    }
  } else if (job == MOVE && homed && fall) {
    int d = pos > spr / 2 ? pos - spr : pos;                        // + = magnet came late (skipped steps)
    if (abs(d) <= spr / 4) {
      passes++; lastDrift = d;
      if (abs(d) > abs(worstDrift)) worstDrift = d;
      todo = max(0, todo + d);                                      // still land on the right flap
      pos = 0; seenThisTurn = true;
    } else glitches++;
  }

  uint8_t bits = 0;
  if (job == MOVE && todo <= 0) job = IDLE;
  if (job != IDLE) {
    phase = (phase + (reverseDir ? 3 : 1)) & 3;
    bits = PHASES[phase];
    pos++; sinceFall++;
    if (pos >= spr) { pos -= spr; seenThisTurn = false; }
    if (job == MOVE) {
      todo--;
      if (homed && !seenThisTurn && pos == spr / 4) { missed++; seenThisTurn = true; }
    }
  }
  portEXIT_CRITICAL(&mux);
  coils(bits);                                                      // 0 when still: no heat
  digitalWrite(LED, sense);
}

// ---------- control ----------
int flapStep(int idx) {
  long s = offsetSteps + lroundf((float)idx * spr / NUM_FLAPS);
  return ((s % spr) + spr) % spr;
}
void stopAll() {
  portENTER_CRITICAL(&mux); job = IDLE; todo = 0; portEXIT_CRITICAL(&mux);
  walking = false;
}
void addSteps(int n) {                   // taps add up
  portENTER_CRITICAL(&mux);
  if (job != MEASURE) { todo = (job == MOVE ? todo : 0) + n; job = MOVE; fail = NO_FAULT; }
  portEXIT_CRITICAL(&mux);
  shown = -1;
}
void gotoFlap(int idx) {
  int t = flapStep(idx);
  portENTER_CRITICAL(&mux);
  todo = (t - pos + spr) % spr; job = MOVE; fail = NO_FAULT;
  portEXIT_CRITICAL(&mux);
  shown = idx;
}
void measure(int turns) {
  stopAll();
  portENTER_CRITICAL(&mux);
  turnsWanted = constrain(turns, 1, MAX_TURNS);
  turnsDone = -1; sinceFall = 0; window = 0;
  glitches = missed = passes = lastDrift = worstDrift = 0;
  sawHigh = !sense; homed = false; fail = NO_FAULT; job = MEASURE;
  portEXIT_CRITICAL(&mux);
  shown = -1;
}
void save() {
  prefs.putBool("rev", reverseDir); prefs.putInt("off", offsetSteps); prefs.putInt("spr", spr);
  prefs.putInt("us", stepUs); prefs.putBool("cal", calibrated);
}
void setSpeed(int us) {
  stepUs = constrain(us, 1600, 4000);    // the range the main firmware accepts
  esp_timer_stop(timer);
  esp_timer_start_periodic(timer, stepUs);
}

// ---------- web ----------
const char PAGE[] = R"HTML(<!doctype html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Flap calibration</title><style>
body{font:16px/1.4 -apple-system,system-ui,sans-serif;background:#111;color:#eee;margin:0 auto;padding:0 16px 40px;max-width:480px}
#top{position:sticky;top:0;background:#111;padding:12px 0;border-bottom:1px solid #333}
#line{display:flex;gap:8px;align-items:center}#mag{flex:1;padding:12px;border-radius:10px;background:#222}
#mag.on{background:#1d5c2c}#note{min-height:44px;margin-top:8px}
h2{font-size:17px;margin:26px 0 4px}p{color:#bbb;margin:4px 0 8px}
button,select,input{font:inherit;font-weight:600;padding:13px 6px;border:0;border-radius:10px;background:#333;color:#eee}
button.go{background:#e5e5e5;color:#111}#stop{background:#8c1f1f;padding:12px 20px}
.r{display:flex;gap:8px;margin-top:8px}.r>*{flex:1;min-width:0}
#g{display:grid;grid-template-columns:repeat(7,1fr);gap:6px}#g button{padding:11px 0}#g .on{background:#e5e5e5;color:#111}
#res{background:#222;border-radius:10px;padding:12px;white-space:pre-line}
</style></head><body>
<div id="top"><div id="line"><div id="mag">Connecting...</div><button id="stop">STOP</button></div><div id="note"></div></div>

<h2>1. Direction</h2><p>The top of the drum must roll toward you.</p>
<div class="r"><button class="go" data-c="jog" data-v="256">Turn a little</button><button data-c="rev">Wrong way, flip it</button></div>

<h2>2. Find the magnet</h2><p>Turns the drum and counts steps per turn.</p>
<div class="r"><button class="go" data-c="measure" data-v="5">Measure 5 turns</button><button data-c="measure" data-v="20">20 turns</button></div>
<div class="r"><select id="us"><option value="4000">Slowest, 8 s a turn</option><option value="3200">Slow, 6.5 s</option>
<option value="2600">Relaxed, 5.3 s</option><option value="2200">Normal, 4.5 s</option><option value="1900">Fast, 3.9 s</option>
<option value="1700">Fastest, 3.5 s</option></select></div>

<h2>3. Set the blank</h2><p>Step forward until the blank is showing, then in small steps. Press the white button the moment it flips to <b>A</b>.</p>
<div class="r"><button data-c="jog" data-v="3">+3</button><button data-c="jog" data-v="10">+10</button><button data-c="jog" data-v="55">+1 flap</button><button data-c="back">-1 flap</button></div>
<p>-1 flap goes the whole way round, because the drum only runs forward.</p>
<div class="r"><button class="go" data-c="mark">It just flipped to A</button></div>

<h2>4. Check</h2><p>Tap a flap, or walk through all of them. The board should match what's lit here.</p>
<div id="g"></div>
<div class="r"><button class="go" data-c="walk">Walk through all</button><button data-c="flap" data-v="0">Blank</button></div>
<p>Shows the flap before the right one? Later. The flap after? Earlier.</p>
<div class="r"><button data-c="nudge" data-v="-5">Earlier 5</button><button data-c="nudge" data-v="5">Later 5</button></div>

<h2>Results</h2><div id="res"></div>
<script>
const F=[" ",..."ABCDEFGHIJKLMNOPQRSTUVWXYZ","❤️","🥰","🐵","😘","😼","👀","😊","😋","😢","🫰"],$=i=>document.getElementById(i);
F.forEach((f,i)=>{const b=document.createElement("button");b.textContent=f==" "?"\u25A1":f;b.dataset.c="flap";b.dataset.v=i;$("g").append(b)});
let busy=false;
const call=async(u,o)=>{const r=await fetch(u,{...o,signal:AbortSignal.timeout(4000)});draw(await r.json())};
const lost=()=>{$("mag").textContent="Lost the ESP32. Still on FlapCal WiFi?";$("mag").className=""};
const cmd=(c,v)=>call("/c?c="+c+"&v="+(v||0),{method:"POST"}).catch(lost);
document.addEventListener("click",e=>{const b=e.target.closest("[data-c]");if(b)cmd(b.dataset.c,b.dataset.v)});
$("stop").onclick=()=>cmd("stop");$("us").onchange=e=>cmd("speed",e.target.value);
const draw=s=>{$("mag").textContent=(s.mag?"Magnet: YES":"Magnet: no")+(s.busy?", moving":"");$("mag").className=s.mag?"on":"";
$("note").textContent=s.note;$("res").textContent=s.res;if(document.activeElement!=$("us"))$("us").value=s.us;
[...$("g").children].forEach((b,i)=>b.className=i==s.shown?"on":"")};
setInterval(async()=>{if(busy)return;busy=true;try{await call("/s")}catch(e){lost()}busy=false},500);
</script></body></html>)HTML";

String measureText() {
  int n = turnsDone;
  if (n < 1) return "";
  int lo = lap[0], hi = lap[0];
  String s = "Turns:";
  for (int i = 0; i < n; i++) { lo = min(lo, (int)lap[i]); hi = max(hi, (int)lap[i]); s += " " + String(lap[i]); }
  s += "\nSpread: " + String(hi - lo) + " steps";
  return s;
}

void sendState() {
  String s = "{\"mag\":" + String(sense ? "true" : "false") + ",\"busy\":" + (job != IDLE ? "true" : "false") +
             ",\"shown\":" + String(shown) + ",\"us\":" + String(stepUs) + ",\"note\":\"" + note + "\",\"res\":\"";
  String r = "Offset: " + (calibrated ? String(offsetSteps) : String("not set yet")) +
             "\nSteps per turn: " + (homed ? String(spr) : String("not measured since power-up")) +
             "\nREVERSE = " + (reverseDir ? "true" : "false") + "\nTime per step: " + String(stepUs) + " us";
  if (homed) r += "\n" + measureText() + "\nMagnet width: " + String(window) + " steps\nMagnet passes since: " + String(passes) +
                  ", worst drift " + String(worstDrift) + ", missed " + String(missed) + ", extra blips " + String(glitches);
  r.replace("\n", "\\n");
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", s + r + "\"}");
}

void handleCmd() {
  String c = server.arg("c");
  int v = server.arg("v").toInt();
  bool needsMagnet = c == "mark" || c == "flap" || c == "walk" || c == "nudge" || c == "back";
  if (c == "stop") { stopAll(); shown = -1; note = "Stopped."; }
  else if (job == MEASURE) note = "Still measuring. Press STOP first.";
  else if (needsMagnet && !homed) note = "Do step 2 first, so it knows where the magnet is.";
  else if (c == "mark" && job != IDLE) note = "Let it stop moving, then press that.";
  else if (c == "jog") { walking = false; addSteps(constrain(v, 1, NOMINAL)); note = "Turning."; }
  else if (c == "back") { walking = false; addSteps(spr - lroundf((float)spr / NUM_FLAPS)); note = "Goes round to the flap before."; }
  else if (c == "rev") {
    stopAll(); reverseDir = !reverseDir; homed = false; calibrated = false; shown = -1; save();
    note = "Direction flipped. Press Turn a little to check, then redo steps 2 and 3.";
  }
  else if (c == "measure") { measure(v); note = "Looking for the magnet..."; }
  else if (c == "speed") { setSpeed(v); save(); note = "Speed changed."; }
  else if (c == "mark") {                // blank covers the one flap-width before this point; aim for its middle
    offsetSteps = ((pos - (int)lroundf(spr / (2.0f * NUM_FLAPS))) % spr + spr) % spr;
    calibrated = true; save(); gotoFlap(0);
    note = "Saved. Offset " + String(offsetSteps) + ". It goes round to the blank now.";
  }
  else if (!calibrated) note = "Do step 3 first, so it knows where the blank is.";
  else if (c == "flap") { walking = false; gotoFlap(constrain(v, 0, NUM_FLAPS - 1)); note = "The lit flap below should be showing once it stops."; }
  else if (c == "walk") { walking = true; gotoFlap(0); note = "Walking through all 37."; }
  else if (c == "nudge") {
    walking = false; offsetSteps = ((offsetSteps + v) % spr + spr) % spr; save();
    gotoFlap(max(0, shown)); note = "Offset is now " + String(offsetSteps) + ", saved.";
  }
  sendState();
}

// Say what happened once the motor stops.
void finished(Job was) {
  if (fail == NO_MAGNET) note = "Never saw the magnet in 2.5 turns. Is the drum turning? If so: magnet south face out, sensor wiring, or gap too big.";
  else if (fail == STUCK_LOW) note = "Sensor says magnet the whole time. Check the OUT wire on GPIO 32 and that the drum turns.";
  else if (fail == LOST) note = "Saw the magnet, then lost it. The drum probably jammed or slipped, or the sensor gap is marginal.";
  else if (was == MEASURE && turnsDone >= turnsWanted) {
    int lo = lap[0], hi = lap[0];
    for (int i = 0; i < turnsDone; i++) { lo = min(lo, (int)lap[i]); hi = max(hi, (int)lap[i]); }
    save();
    if (spr < 2020 || spr > 2065)   // these motors are geared to 2038 or 2048
      note = "BAD: " + String(spr) + " steps per turn, should be about 2038. Something slips or jams. Try a slower speed.";
    else if (hi - lo > 27) note = "BAD: turns differ by " + String(hi - lo) + " steps, over half a flap. It's skipping steps. Try a slower speed.";
    else if (hi - lo > 10) note = "Usable, but turns differ by " + String(hi - lo) + " steps. Look for rubbing.";
    else note = "Good: " + String(spr) + " steps per turn, turns within " + String(hi - lo) + " steps.";
    if (glitches) note += " Sensor also blipped " + String(glitches) + " times.";
  }
  else if (was == MOVE && missed) note = "Went past the magnet " + String(missed) + " time(s) without seeing it. Redo step 2.";
  else if (was == MOVE && abs(worstDrift) > RESYNC_TOL) note = "Skipped about " + String(abs(worstDrift)) + " steps on a turn. Try a slower speed.";
  else if (was == MOVE && !walking && note == "Turning.") note = "Stopped.";
}

void setup() {
  for (int i = 0; i < 4; i++) pinMode(COIL[i], OUTPUT);
  coils(0);
  pinMode(LED, OUTPUT);
  pinMode(HALL, INPUT_PULLUP);
  pinMode(BUTTON, INPUT_PULLUP);
  prefs.begin("flapcal", false);         // its own drawer: doesn't touch the main firmware's settings
  reverseDir = prefs.getBool("rev", reverseDir);
  offsetSteps = prefs.getInt("off", offsetSteps);
  spr = prefs.getInt("spr", spr);
  calibrated = prefs.getBool("cal", false);

  esp_timer_create_args_t args = {};
  args.callback = &tick;
  args.name = "step";
  esp_timer_create(&args, &timer);
  setSpeed(prefs.getInt("us", stepUs));

  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_NAME, AP_PASS);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);    // bench range is plenty, and it draws less from USB
  server.on("/", HTTP_GET, []() { server.send(200, "text/html", PAGE); });
  server.on("/s", HTTP_GET, sendState);
  server.on("/c", HTTP_POST, handleCmd);
  server.begin();
}

void loop() {
  static Job last = IDLE;
  static bool lastBtn = HIGH;
  static uint32_t btnAt = 0;
  server.handleClient();

  bool b = digitalRead(BUTTON);
  if (b != lastBtn && millis() - btnAt > 50) {
    btnAt = millis(); lastBtn = b;
    if (b == LOW) {
      if (job != IDLE) { stopAll(); shown = -1; note = "Stopped."; }
      else { measure(5); note = "Looking for the magnet..."; }
    }
  }

  Job now = job;
  if (last != IDLE && now == IDLE) {
    if (note != "Stopped.") finished(last);
    restedAt = millis();
  }
  last = now;

  if (walking && now == IDLE && millis() - restedAt > 1500) {
    if (missed || abs(worstDrift) > RESYNC_TOL) walking = false;
    else if (shown >= NUM_FLAPS - 1 || shown < 0) { walking = false; gotoFlap(0); note = "Walk finished, back to blank."; }
    else gotoFlap(shown + 1);
  }
  delay(2);
}
