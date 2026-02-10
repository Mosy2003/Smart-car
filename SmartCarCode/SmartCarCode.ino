#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DHT.h>

// ====== YOUR PHONE HOTSPOT DETAILS ======
const char* HOTSPOT_SSID     = "Mohammad";
const char* HOTSPOT_PASSWORD = "mohammad";

// ====== MOTOR DRIVER PINS (ESP32 → L298N) ======
const int enA = 22;
const int in1 = 16;
const int in2 = 17;

const int enB = 23;
const int in3 = 18;
const int in4 = 19;

// ====== ULTRASONIC SENSOR PINS ======
const int trigPin = 32;
const int echoPin = 33;   // use divider to 3.3V

// ====== BUZZER PIN ======
const int buzzerPin = 27;

// ====== INDICATOR LED PINS ======
const int leftLedPin  = 25;
const int rightLedPin = 26;

// ====== RGB LED PINS (common cathode) ======
const int rgbRedPin   = 4;
const int rgbGreenPin = 5;
const int rgbBluePin  = 21;

// ====== DHT11 ======
#define DHTPIN 14
#define DHTTYPE DHT11
DHT dht(DHTPIN, DHTTYPE);

float currentTempC     = NAN;
float currentHumidity  = NAN;
unsigned long lastDhtReadTime = 0;
const unsigned long DHT_READ_INTERVAL = 2000;

// ====== CONTROL CONSTANTS ======
const int MAX_SPEED = 255;
const int DEADZONE  = 5;

// ====== BUZZER (OBSTACLE + HORN) ======
unsigned long lastBeepTime = 0;
bool buzzerState = false;
const int BEEP_INTERVAL = 200;

bool hornActive = false;                 // horn pressed
unsigned long hornEndTime = 0;
const unsigned long HORN_DURATION = 1000; // 1 second horn

// ====== DISTANCE ======
float currentDistanceCm = -1.0f;
unsigned long lastDistanceMeasureTime = 0;
const unsigned long DIST_MEASURE_INTERVAL = 150;
const float OBSTACLE_THRESHOLD_CM = 20.0f;

// ====== INDICATORS ======
bool leftIndicatorOn  = false;
bool rightIndicatorOn = false;
bool leftLedState     = false;
bool rightLedState    = false;
unsigned long lastBlinkTime = 0;
const unsigned long BLINK_INTERVAL = 400;

// ====== ENGINE STATE ======
bool engineOn = false;

// ====== RGB STATE ======
bool rgbAuto = false;
uint8_t rgbR = 0, rgbG = 0, rgbB = 0;
uint16_t rgbHue = 0;
unsigned long lastRgbUpdate = 0;
const unsigned long RGB_UPDATE_INTERVAL = 40;

// ====== WEB SERVER ======
WebServer server(80);

// Forward declarations
void stopMotors();

// ========================================================
//                       RGB HELPERS
// ========================================================

void setRgb(uint8_t r, uint8_t g, uint8_t b) {
  rgbR = r;
  rgbG = g;
  rgbB = b;
  analogWrite(rgbRedPin,   r);
  analogWrite(rgbGreenPin, g);
  analogWrite(rgbBluePin,  b);
}

void hsvToRgb(uint16_t h, uint8_t s, uint8_t v,
              uint8_t &outR, uint8_t &outG, uint8_t &outB) {
  uint8_t region = h / 60;
  uint16_t remainder = (h - (region * 60)) * 255 / 60;

  uint8_t p = (v * (255 - s)) / 255;
  uint8_t q = (v * (255 - ((s * remainder) / 255))) / 255;
  uint8_t t = (v * (255 - ((s * (255 - remainder)) / 255))) / 255;

  switch(region) {
    default:
    case 0: outR = v; outG = t; outB = p; break;
    case 1: outR = q; outG = v; outB = p; break;
    case 2: outR = p; outG = v; outB = t; break;
    case 3: outR = p; outG = q; outB = v; break;
    case 4: outR = t; outG = p; outB = v; break;
    case 5: outR = v; outG = p; outB = q; break;
  }
}

void updateRgbAuto() {
  if (!rgbAuto || !engineOn) return;
  unsigned long now = millis();
  if (now - lastRgbUpdate < RGB_UPDATE_INTERVAL) return;
  lastRgbUpdate = now;

  rgbHue = (rgbHue + 2) % 360;
  uint8_t r, g, b;
  hsvToRgb(rgbHue, 255, 255, r, g, b);
  setRgb(r, g, b);
}

// ========================================================
//                     MOTOR FUNCTIONS
// ========================================================

void setSide(int enPin, int pinA, int pinB, int speed) {
  speed = constrain(speed, -MAX_SPEED, MAX_SPEED);

  if (abs(speed) < 10) {
    digitalWrite(pinA, LOW);
    digitalWrite(pinB, LOW);
    analogWrite(enPin, 0);
    return;
  }

  if (speed > 0) {
    digitalWrite(pinA, HIGH);
    digitalWrite(pinB, LOW);
  } else {
    digitalWrite(pinA, LOW);
    digitalWrite(pinB, HIGH);
  }

  analogWrite(enPin, abs(speed));
}

void drive(int leftSpeed, int rightSpeed) {
  if (!engineOn) {
    stopMotors();
    return;
  }
  setSide(enA, in1, in2, rightSpeed);
  setSide(enB, in3, in4, leftSpeed);
}

void stopMotors() {
  analogWrite(enA, 0);
  analogWrite(enB, 0);
  digitalWrite(in1, LOW);
  digitalWrite(in2, LOW);
  digitalWrite(in3, LOW);
  digitalWrite(in4, LOW);
}

// ========================================================
//                ULTRASONIC SENSOR FUNCTION
// ========================================================

float measureDistanceCm() {
  digitalWrite(trigPin, LOW);
  delayMicroseconds(2);
  digitalWrite(trigPin, HIGH);
  delayMicroseconds(10);
  digitalWrite(trigPin, LOW);

  unsigned long duration = pulseIn(echoPin, HIGH, 25000UL);
  if (duration == 0) return -1.0f;

  float distance = (duration * 0.0343f) / 2.0f;
  return distance;
}

// ========================================================
//                DHT11 READ FUNCTION
// ========================================================

void updateDht() {
  if (!engineOn) return;

  unsigned long now = millis();
  if (now - lastDhtReadTime < DHT_READ_INTERVAL) return;
  lastDhtReadTime = now;

  float h = dht.readHumidity();
  float t = dht.readTemperature();

  if (!isnan(h) && !isnan(t)) {
    currentHumidity = h;
    currentTempC    = t;
  }
}

// ========================================================
//                HTML DASHBOARD PAGE
// ========================================================

const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta charset="UTF-8">
<title>ESP32 Car</title>
<style>
  :root {
    --bg-card: #020617;
    --bg-body: radial-gradient(circle at top, #1f2937 0, #020617 55%);
    --border-soft: #1f2937;
    --text-main: #e5e7eb;
    --text-muted: #9ca3af;

    --dist-safe-bg: #022c22;
    --dist-safe-border: #16a34a;
    --dist-safe-glow: rgba(22,163,74,0.6);

    --dist-danger-bg: #3f1212;
    --dist-danger-border: #ef4444;
    --dist-danger-glow: rgba(239,68,68,0.6);

    --dist-neutral-bg: #020617;
    --dist-neutral-border: #374151;
    --dist-neutral-glow: rgba(15,23,42,0.4);
  }

  * { box-sizing:border-box; }

  body {
    margin:0;
    background: var(--bg-body);
    color: var(--text-main);
    font-family:Arial, sans-serif;
    display:flex;
    justify-content:center;
    align-items:center;
    min-height:100vh;
  }
  .card {
    background:var(--bg-card);
    border-radius:18px;
    padding:18px;
    width:340px;
    max-width:95vw;
    text-align:center;
    box-shadow:0 20px 45px rgba(0,0,0,0.9);
    border:1px solid var(--border-soft);
  }
  h1 {
    font-size:18px;
    margin:0 0 4px;
    letter-spacing:0.12em;
    text-transform:uppercase;
  }
  .subtitle {
    font-size:11px;
    color:var(--text-muted);
    margin-bottom:10px;
  }

  .status-box {
    margin-bottom:6px;
    padding:8px 12px;
    border-radius:12px;
    font-size:13px;
    display:flex;
    align-items:center;
    justify-content:space-between;
    border:1px solid var(--dist-neutral-border);
    background:var(--dist-neutral-bg);
    box-shadow:0 0 16px var(--dist-neutral-glow);
    transition:background 0.2s ease, border-color 0.2s ease, box-shadow 0.2s ease, transform 0.1s ease;
  }
  .status-box .label {
    font-size:11px;
    text-transform:uppercase;
    letter-spacing:0.08em;
    color:var(--text-muted);
  }
  .status-box .value {
    font-size:14px;
    font-weight:600;
  }
  .status-box.safe {
    background:var(--dist-safe-bg);
    border-color:var(--dist-safe-border);
    box-shadow:0 0 18px var(--dist-safe-glow);
  }
  .status-box.danger {
    background:var(--dist-danger-bg);
    border-color:var(--dist-danger-border);
    box-shadow:0 0 18px var(--dist-danger-glow);
  }
  .status-box.neutral {
    background:var(--dist-neutral-bg);
    border-color:var(--dist-neutral-border);
    box-shadow:0 0 16px var(--dist-neutral-glow);
  }

  .status-box.safe .value { color:#4ade80; }
  .status-box.danger .value { color:#fca5a5; }
  .status-box.neutral .value { color:#e5e7eb; }

  .indicator-row {
    display:flex;
    justify-content:center;
    gap:10px;
    margin:8px 0 10px;
  }
  .ind-btn {
    flex:1;
    padding:6px 8px;
    border-radius:999px;
    border:none;
    font-size:12px;
    cursor:pointer;
    background:#020617;
    color:var(--text-main);
    border:1px solid #374151;
    box-shadow:0 8px 16px rgba(0,0,0,0.8);
    transition:transform 0.08s ease, box-shadow 0.1s ease, background 0.1s ease, border-color 0.1s ease, opacity 0.1s;
  }
  .ind-btn.on {
    background:#facc15;
    color:#111827;
    border-color:#fbbf24;
    box-shadow:0 10px 22px rgba(202,138,4,0.8);
  }
  .ind-btn:active {
    transform:translateY(1px);
    box-shadow:0 5px 10px rgba(0,0,0,0.7) inset;
  }
  .ind-btn.disabled {
    opacity:0.4;
    cursor:not-allowed;
  }

  #joy-container {
    width:230px;
    height:230px;
    border-radius:50%;
    margin:8px auto 6px;
    background:radial-gradient(circle at 30% 25%, #111827, #020617 60%);
    position:relative;
    touch-action:none;
    box-shadow:
      inset 0 0 18px rgba(0,0,0,1),
      0 14px 30px rgba(0,0,0,0.9);
  }
  #joy-handle {
    width:80px;
    height:80px;
    border-radius:50%;
    background:radial-gradient(circle at 30% 20%, #60a5fa, #2563eb 65%);
    position:absolute;
    left:50%;
    top:50%;
    transform:translate(-50%,-50%);
    box-shadow:
      0 10px 22px rgba(0,0,0,0.9),
      0 0 0 2px rgba(191,219,254,0.3);
    touch-action:none;
  }
  #info {
    margin-top:8px;
    font-size:11px;
    color:var(--text-muted);
  }

  #engine-btn {
    margin-top:10px;
    width:100%;
    padding:9px 12px;
    border-radius:999px;
    border:none;
    font-size:14px;
    cursor:pointer;
    transition:transform 0.08s ease, box-shadow 0.1s ease, background 0.1s ease;
  }
  #engine-btn.off {
    background:#374151;
    color:#e5e7eb;
    box-shadow:0 8px 18px rgba(15,23,42,0.9);
  }
  #engine-btn.on {
    background:linear-gradient(135deg,#22c55e,#16a34a);
    color:#ecfdf5;
    box-shadow:0 10px 24px rgba(22,163,74,0.9);
  }
  #engine-btn:active {
    transform:translateY(1px);
    box-shadow:0 5px 12px rgba(0,0,0,0.7) inset;
  }

  .horn-btn {
    margin-top:8px;
    width:100%;
    padding:9px 12px;
    border-radius:999px;
    border:none;
    font-size:14px;
    cursor:pointer;
    background:linear-gradient(135deg,#ef4444,#b91c1c);
    color:#f9fafb;
    box-shadow:0 10px 22px rgba(127,29,29,0.8);
    transition:transform 0.08s ease, box-shadow 0.1s ease, background 0.1s ease;
  }
  .horn-btn:active {
    transform:translateY(1px);
    box-shadow:0 5px 12px rgba(0,0,0,0.7) inset;
  }

  .rgb-section {
    margin-top:10px;
    text-align:left;
  }
  .rgb-title {
    font-size:11px;
    color:var(--text-muted);
    margin-bottom:4px;
  }
  .rgb-row {
    display:flex;
    gap:8px;
    margin-bottom:6px;
  }
  .rgb-row input[type="color"] {
    flex:1;
    height:32px;
    border-radius:999px;
    border:none;
    padding:0;
    background:transparent;
  }
  .rgb-btn {
    flex:1;
    padding:6px 8px;
    border-radius:999px;
    border:none;
    font-size:12px;
    cursor:pointer;
    background:#111827;
    color:#e5e7eb;
    border:1px solid #374151;
    box-shadow:0 6px 14px rgba(0,0,0,0.8);
    transition:transform 0.08s ease, box-shadow 0.1s ease, background 0.1s ease, border-color 0.1s ease, opacity 0.1s;
  }
  .rgb-btn:active {
    transform:translateY(1px);
    box-shadow:0 4px 10px rgba(0,0,0,0.7) inset;
  }
  .rgb-btn.disabled {
    opacity:0.4;
    cursor:not-allowed;
  }
</style>
</head>
<body>
<div class="card">
  <h1>ESP32 CAR</h1>
  <div class="subtitle">Hotspot Joystick • Engine Lock • Sensors</div>

  <div id="distance" class="status-box neutral">
    <span class="label">Distance</span>
    <span class="value">Engine OFF</span>
  </div>

  <div id="dht" class="status-box neutral">
    <span class="label">Environment</span>
    <span class="value">Engine OFF</span>
  </div>

  <div class="indicator-row">
    <button id="btn-left"  class="ind-btn disabled" onclick="toggleLeft()">Left Indicator</button>
    <button id="btn-right" class="ind-btn disabled" onclick="toggleRight()">Right Indicator</button>
  </div>

  <div id="joy-container">
    <div id="joy-handle"></div>
  </div>

  <div id="info">Joystick: x 0, y 0</div>

  <!-- NEW HORN BUTTON (between JS and Engine) -->
  <button id="horn-btn" class="horn-btn" onclick="beepHorn()">Horn</button>

  <button id="engine-btn" class="off" onclick="toggleEngine()">Engine OFF</button>

  <div class="rgb-section">
    <div class="rgb-title">RGB LED</div>
    <div class="rgb-row">
      <input type="color" id="colorPicker" value="#00fff0">
      <button id="rgb-set"  class="rgb-btn disabled" onclick="setRgbColor()">Set</button>
    </div>
    <div class="rgb-row">
      <button id="rgb-auto" class="rgb-btn disabled" onclick="setRgbAuto()">Auto</button>
      <button id="rgb-off"  class="rgb-btn disabled" onclick="setRgbOff()">Off</button>
    </div>
  </div>
</div>

<script>
const container   = document.getElementById('joy-container');
const handle      = document.getElementById('joy-handle');
const info        = document.getElementById('info');
const distBox     = document.getElementById('distance');
const distValue   = distBox.querySelector('.value');
const dhtBox      = document.getElementById('dht');
const dhtValue    = dhtBox.querySelector('.value');

const btnLeft     = document.getElementById('btn-left');
const btnRight    = document.getElementById('btn-right');
const engineBtn   = document.getElementById('engine-btn');

const colorPicker = document.getElementById('colorPicker');
const rgbSetBtn   = document.getElementById('rgb-set');
const rgbAutoBtn  = document.getElementById('rgb-auto');
const rgbOffBtn   = document.getElementById('rgb-off');

let active=false, lastSend=0;
const maxRadius=100;
let leftOn=false, rightOn=false;
let engineOn=false;
const DIST_THRESHOLD = 20;

function setRgbControlsEnabled(enable) {
  const elems = [rgbSetBtn, rgbAutoBtn, rgbOffBtn];
  elems.forEach(btn => {
    if (enable) {
      btn.classList.remove('disabled');
      btn.disabled = false;
    } else {
      btn.classList.add('disabled');
      btn.disabled = true;
    }
  });
  colorPicker.disabled = !enable;
}

function applyEngineUi() {
  if (engineOn) {
    engineBtn.classList.remove('off');
    engineBtn.classList.add('on');
    engineBtn.textContent = "Engine ON";

    btnLeft.classList.remove('disabled');
    btnRight.classList.remove('disabled');

    setRgbControlsEnabled(true);
  } else {
    engineBtn.classList.remove('on');
    engineBtn.classList.add('off');
    engineBtn.textContent = "Engine OFF";

    leftOn = false;
    rightOn = false;
    btnLeft.classList.remove('on');
    btnRight.classList.remove('on');
    btnLeft.classList.add('disabled');
    btnRight.classList.add('disabled');

    distBox.classList.remove('safe','danger');
    distBox.classList.add('neutral');
    distValue.textContent = "Engine OFF";

    dhtBox.classList.remove('safe','danger');
    dhtBox.classList.add('neutral');
    dhtValue.textContent = "Engine OFF";

    setRgbControlsEnabled(false);
    setRgbOff();
  }
}

function toggleEngine() {
  engineOn = !engineOn;
  fetch(`/engine?state=${engineOn?'on':'off'}`)
    .then(r => r.text())
    .catch(()=>{});
  applyEngineUi();
}

// HORN button → ask ESP32 to beep for 1s
function beepHorn() {
  if (!engineOn) return;
  fetch('/horn').catch(()=>{});
}

function sendJoy(x,y){
  if(Date.now()-lastSend<80) return;
  lastSend=Date.now();
  fetch(`/joy?x=${Math.round(x)}&y=${Math.round(y)}`).catch(()=>{});
}

function updateHandle(x,y){
  const r = container.getBoundingClientRect();
  const cx = r.left + r.width/2;
  const cy = r.top  + r.height/2;
  let dx = x - cx, dy = y - cy;
  const d = Math.hypot(dx,dy);

  if(d > maxRadius){
    dx = dx/d*maxRadius;
    dy = dy/d*maxRadius;
  }

  handle.style.left = (50 + dx/r.width*100) + "%";
  handle.style.top  = (50 + dy/r.height*100) + "%";

  const nx = dx/maxRadius*100;
  const ny = -dy/maxRadius*100;

  info.textContent = `Joystick: x ${nx.toFixed(0)}, y ${ny.toFixed(0)}`;
  sendJoy(nx,ny);
}

function resetHandle(){
  handle.style.left="50%";
  handle.style.top ="50%";
  info.textContent="Joystick: x 0, y 0";
  sendJoy(0,0);
}

// Mouse events
container.addEventListener('mousedown',e=>{active=true;updateHandle(e.clientX,e.clientY);});
window.addEventListener('mousemove',e=>{if(active)updateHandle(e.clientX,e.clientY);});
window.addEventListener('mouseup',()=>{active=false;resetHandle();});

// Touch events
container.addEventListener('touchstart',e=>{
  e.preventDefault(); active=true;
  const t=e.touches[0];
  updateHandle(t.clientX,t.clientY);
},{passive:false});

container.addEventListener('touchmove',e=>{
  e.preventDefault();
  if(active){
    const t=e.touches[0];
    updateHandle(t.clientX,t.clientY);
  }
},{passive:false});

container.addEventListener('touchend',e=>{
  e.preventDefault(); active=false; resetHandle();
},{passive:false});

// Distance polling
setInterval(()=>{
  fetch('/distance')
    .then(r=>r.text())
    .then(v=>{
      const trimmed = v.trim();
      distBox.classList.remove('safe','danger','neutral');

      if (trimmed === "OFF") {
        distValue.textContent = "Engine OFF";
        distBox.classList.add('neutral');
        return;
      }

      const d = parseFloat(trimmed);
      if (isNaN(d) || d < 0) {
        distValue.textContent = "N/A";
        distBox.classList.add('neutral');
      } else {
        distValue.textContent = d.toFixed(1) + " cm";
        if (d < DIST_THRESHOLD) {
          distBox.classList.add('danger');
        } else {
          distBox.classList.add('safe');
        }
      }
    })
    .catch(()=>{
      distValue.textContent = "N/A";
      distBox.classList.remove('safe','danger');
      distBox.classList.add('neutral');
    });
},500);

// DHT polling
setInterval(()=>{
  fetch('/dht')
    .then(r=>r.text())
    .then(txt=>{
      const trimmed = txt.trim();
      if (trimmed === "OFF") {
        dhtValue.textContent = "Engine OFF";
        dhtBox.classList.remove('safe','danger');
        dhtBox.classList.add('neutral');
        return;
      }

      const parts = trimmed.split(',');
      const t = parseFloat(parts[0]);
      const h = parseFloat(parts[1]);

      if (isNaN(t) || isNaN(h)) {
        dhtValue.textContent = "Temp: -- °C | Humidity: -- %";
      } else {
        dhtValue.textContent = "Temp: " + t.toFixed(1) + " °C | Humidity: " + h.toFixed(0) + " %";
      }
    })
    .catch(()=>{
      dhtValue.textContent = "Temp: -- °C | Humidity: -- %";
    });
},1000);

// Indicators
function toggleLeft(){
  if (!engineOn) return;
  leftOn = !leftOn;
  fetch(`/indicator?side=left&state=${leftOn?'on':'off'}`).catch(()=>{});
  if(leftOn) btnLeft.classList.add('on'); else btnLeft.classList.remove('on');
}
function toggleRight(){
  if (!engineOn) return;
  rightOn = !rightOn;
  fetch(`/indicator?side=right&state=${rightOn?'on':'off'}`).catch(()=>{});
  if(rightOn) btnRight.classList.add('on'); else btnRight.classList.remove('on');
}

// RGB controls
function hexToRgb(hex) {
  const h = hex.replace('#','');
  const r = parseInt(h.substring(0,2),16);
  const g = parseInt(h.substring(2,4),16);
  const b = parseInt(h.substring(4,6),16);
  return {r,g,b};
}
function setRgbColor(){
  if (!engineOn) return;
  const {r,g,b} = hexToRgb(colorPicker.value);
  fetch(`/rgb?mode=solid&r=${r}&g=${g}&b=${b}`).catch(()=>{});
}
function setRgbAuto(){
  if (!engineOn) return;
  fetch('/rgb?mode=auto').catch(()=>{});
}
function setRgbOff(){
  fetch('/rgb?mode=off').catch(()=>{});
}

window.addEventListener('load', () => {
  applyEngineUi();
});
</script>
</body>
</html>
)rawliteral";

// ========================================================
//                   SERVER HANDLERS
// ========================================================

void handleRoot() { server.send_P(200, "text/html", INDEX_HTML); }

void handleJoy() {
  if(!server.hasArg("x") || !server.hasArg("y")){
    server.send(400,"text/plain","Missing values");
    return;
  }

  int x = constrain(server.arg("x").toInt(), -100, 100);
  int y = constrain(server.arg("y").toInt(), -100, 100);

  if (!engineOn) {
    stopMotors();
    server.send(200, "text/plain", "ENGINE_OFF");
    return;
  }

  if (abs(x) < DEADZONE) x = 0;
  if (abs(y) < DEADZONE) y = 0;

  if(x==0 && y==0){
    stopMotors();
    server.send(200,"text/plain","STOP");
    return;
  }

  int base = y * 255 / 100;
  int turn = x * 255 / 100 * 0.6;

  int leftSpeed  = base + turn;
  int rightSpeed = base - turn;

  drive(leftSpeed, rightSpeed);
  server.send(200, "text/plain","OK");
}

void handleDistance() {
  if (!engineOn) {
    server.send(200, "text/plain", "OFF");
    return;
  }
  char buf[16];
  dtostrf(currentDistanceCm, 0, 1, buf);
  server.send(200, "text/plain", buf);
}

void handleDht() {
  if (!engineOn) {
    server.send(200, "text/plain", "OFF");
    return;
  }
  char buf[32];
  if (isnan(currentTempC) || isnan(currentHumidity)) {
    strcpy(buf, "nan,nan");
  } else {
    snprintf(buf, sizeof(buf), "%.1f,%.1f", currentTempC, currentHumidity);
  }
  server.send(200, "text/plain", buf);
}

void handleIndicator() {
  if (!engineOn) {
    leftIndicatorOn = false;
    rightIndicatorOn = false;
    digitalWrite(leftLedPin, LOW);
    digitalWrite(rightLedPin, LOW);
    server.send(200, "text/plain", "ENGINE_OFF");
    return;
  }

  if (!server.hasArg("side") || !server.hasArg("state")) {
    server.send(400, "text/plain", "Missing args");
    return;
  }

  String side  = server.arg("side");
  String state = server.arg("state");
  bool on = (state == "on");

  if (side == "left") {
    leftIndicatorOn = on;
    leftLedState = false;
    digitalWrite(leftLedPin, LOW);
  } else if (side == "right") {
    rightIndicatorOn = on;
    rightLedState = false;
    digitalWrite(rightLedPin, LOW);
  }

  server.send(200, "text/plain", "OK");
}

// /rgb?mode=...
void handleRgb() {
  if (!engineOn) {
    rgbAuto = false;
    setRgb(0,0,0);
    server.send(200, "text/plain", "ENGINE_OFF");
    return;
  }

  String mode = server.hasArg("mode") ? server.arg("mode") : "solid";

  if (mode == "auto") {
    rgbAuto = true;
    server.send(200, "text/plain", "AUTO");
  } else if (mode == "off") {
    rgbAuto = false;
    setRgb(0,0,0);
    server.send(200, "text/plain", "OFF");
  } else {
    if (server.hasArg("r") && server.hasArg("g") && server.hasArg("b")) {
      int r = constrain(server.arg("r").toInt(), 0, 255);
      int g = constrain(server.arg("g").toInt(), 0, 255);
      int b = constrain(server.arg("b").toInt(), 0, 255);
      rgbAuto = false;
      setRgb(r,g,b);
      server.send(200, "text/plain", "OK");
    } else {
      server.send(400, "text/plain", "Missing r/g/b");
    }
  }
}

// NEW: horn handler → 1 second buzzer
void handleHorn() {
  if (!engineOn) {
    server.send(200, "text/plain", "ENGINE_OFF");
    return;
  }
  hornActive = true;
  hornEndTime = millis() + HORN_DURATION;
  digitalWrite(buzzerPin, HIGH);
  server.send(200, "text/plain", "HORN");
}

// /engine?state=on|off
void handleEngine() {
  if (!server.hasArg("state")) {
    server.send(400, "text/plain", "Missing state");
    return;
  }

  String state = server.arg("state");
  engineOn = (state == "on");

  // Flash both indicators once
  digitalWrite(leftLedPin, HIGH);
  digitalWrite(rightLedPin, HIGH);
  delay(150);
  digitalWrite(leftLedPin, LOW);
  digitalWrite(rightLedPin, LOW);

  if (!engineOn) {
    stopMotors();
    hornActive = false;
    digitalWrite(buzzerPin, LOW);
    buzzerState = false;

    leftIndicatorOn = false;
    rightIndicatorOn = false;
    leftLedState = false;
    rightLedState = false;
    digitalWrite(leftLedPin, LOW);
    digitalWrite(rightLedPin, LOW);

    rgbAuto = false;
    setRgb(0,0,0);
  }

  server.send(200, "text/plain", engineOn ? "ON" : "OFF");
}

// ========================================================
//                       SETUP
// ========================================================

void setup() {
  pinMode(enA, OUTPUT);
  pinMode(enB, OUTPUT);
  pinMode(in1, OUTPUT);
  pinMode(in2, OUTPUT);
  pinMode(in3, OUTPUT);
  pinMode(in4, OUTPUT);

  pinMode(buzzerPin, OUTPUT);
  digitalWrite(buzzerPin, LOW);

  pinMode(trigPin, OUTPUT);
  pinMode(echoPin, INPUT);
  digitalWrite(trigPin, LOW);

  pinMode(leftLedPin, OUTPUT);
  pinMode(rightLedPin, OUTPUT);
  digitalWrite(leftLedPin, LOW);
  digitalWrite(rightLedPin, LOW);

  pinMode(rgbRedPin, OUTPUT);
  pinMode(rgbGreenPin, OUTPUT);
  pinMode(rgbBluePin, OUTPUT);
  setRgb(0,0,0);

  stopMotors();

  Serial.begin(115200);
  dht.begin();

  WiFi.mode(WIFI_STA);
  WiFi.begin(HOTSPOT_SSID, HOTSPOT_PASSWORD);

  Serial.print("Connecting");
  int t=0;
  while(WiFi.status()!=WL_CONNECTED && t<40){
    delay(500); Serial.print(".");
    t++;
  }
  Serial.println();
  Serial.print("IP: ");
  Serial.println(WiFi.localIP());

  server.on("/",          handleRoot);
  server.on("/joy",       handleJoy);
  server.on("/distance",  handleDistance);
  server.on("/dht",       handleDht);
  server.on("/indicator", handleIndicator);
  server.on("/engine",    handleEngine);
  server.on("/rgb",       handleRgb);
  server.on("/horn",      handleHorn);   // NEW horn endpoint

  server.begin();
  Serial.println("HTTP server started");
}

// ========================================================
//                        LOOP
// ========================================================

void loop() {
  server.handleClient();
  unsigned long now = millis();

  if(engineOn && now - lastDistanceMeasureTime >= DIST_MEASURE_INTERVAL){
    lastDistanceMeasureTime = now;
    currentDistanceCm = measureDistanceCm();
  }

  updateDht();
  updateRgbAuto();

  // ----- HORN has priority over obstacle beep -----
  if (hornActive) {
    if ((long)(millis() - hornEndTime) >= 0) {
      hornActive = false;
      digitalWrite(buzzerPin, LOW);
    } else {
      digitalWrite(buzzerPin, HIGH);
    }
  } else {
    // Obstacle beeping
    if (engineOn && currentDistanceCm > 0 && currentDistanceCm < OBSTACLE_THRESHOLD_CM) {
      if (millis() - lastBeepTime >= BEEP_INTERVAL) {
        lastBeepTime = millis();
        buzzerState = !buzzerState;
        digitalWrite(buzzerPin, buzzerState ? HIGH : LOW);
      }
    } else {
      digitalWrite(buzzerPin, LOW);
      buzzerState = false;
    }
  }

  // Indicator blinking
  if (now - lastBlinkTime >= BLINK_INTERVAL) {
    lastBlinkTime = now;

    if (engineOn && leftIndicatorOn) {
      leftLedState = !leftLedState;
      digitalWrite(leftLedPin, leftLedState ? HIGH : LOW);
    } else {
      digitalWrite(leftLedPin, LOW);
      leftLedState = false;
    }

    if (engineOn && rightIndicatorOn) {
      rightLedState = !rightLedState;
      digitalWrite(rightLedPin, rightLedState ? HIGH : LOW);
    } else {
      digitalWrite(rightLedPin, LOW);
      rightLedState = false;
    }
  }
}
