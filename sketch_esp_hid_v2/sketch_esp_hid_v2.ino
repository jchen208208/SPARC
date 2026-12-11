// sparc as a ble media remote, no spotify api or app needed
#include <NimBLEDevice.h>
#include <NimBLEHIDDevice.h>

#include <Wire.h>
#include "Adafruit_VL53L0X.h"
Adafruit_VL53L0X lox = Adafruit_VL53L0X();

#include <FastLED.h>

// defines which variables we use
#define BOARD 2  // 2 = PCB v2, 1 = PCB v1, 0 = perfboard

// preprocessor directive
#if BOARD == 2
  #define LED_PIN 15
  #define I2C_SDA 16
  #define I2C_SCL 17
  const int ledPause = 27;  // status led
  #define BATT_PIN 0  // TODO: check v2 schematic
#elif BOARD == 1
  #define LED_PIN 15
  #define I2C_SDA 17
  #define I2C_SCL 16
  const int ledPause = 27;
  #define BATT_PIN 0  // TODO: check v1 schematic
#else
  #define LED_PIN 18
  #define I2C_SDA 21
  #define I2C_SCL 22
  const int ledPause = 4;
  #define BATT_PIN 36  // perfboard, divider goes here
#endif

#define NUMPIXELS 8

CRGB leds[NUMPIXELS];

// media keys + a scroll-only mouse. NO keyboard, iOS hides the on-screen keyboard if one's connected
// mouse is just for scroll mode (reels/shorts)
static const uint8_t MEDIA_ID = 1;
static const uint8_t MOUSE_ID = 2;
static uint8_t reportMap[] = {
  0x05, 0x0C,  // usage page (consumer)
  0x09, 0x01,  // consumer control
  0xA1, 0x01,  // collection (application)
  0x85, MEDIA_ID,  // report id 1
  0x15, 0x00,  // logical min 0
  0x25, 0x01,  // logical max 1
  0x75, 0x01,  // report size 1
  0x95, 0x07,  // report count 7
  0x09, 0xB5,  // next, bit 0
  0x09, 0xB6,  // prev, bit 1
  0x09, 0xB7,  // stop, bit 2
  0x09, 0xCD,  // play/pause, bit 3
  0x09, 0xE2,  // mute, bit 4
  0x09, 0xE9,  // vol up, bit 5
  0x09, 0xEA,  // vol down, bit 6
  0x81, 0x02,  // input (data, var, abs)
  0x95, 0x01,  // report count 1
  0x81, 0x03,  // padding to 8 bits
  0xC0,  // end collection

  0x05, 0x01,  // usage page (generic desktop)
  0x09, 0x02,  // mouse
  0xA1, 0x01,  // collection (application)
  0x85, MOUSE_ID,  // report id 2
  0x09, 0x01,  // pointer
  0xA1, 0x00,  // collection (physical)
  0x05, 0x09,  // usage page (button)
  0x19, 0x01,  // usage min 1
  0x29, 0x03,  // usage max 3
  0x15, 0x00,  // logical min 0
  0x25, 0x01,  // logical max 1
  0x75, 0x01,  // report size 1
  0x95, 0x03,  // report count 3
  0x81, 0x02,  // input, buttons
  0x95, 0x01,  // report count 1
  0x75, 0x05,  // report size 5
  0x81, 0x03,  // padding to 8 bits
  0x05, 0x01,  // usage page (generic desktop)
  0x09, 0x30,  // x
  0x09, 0x31,  // y
  0x09, 0x38,  // wheel
  0x15, 0x81,  // logical min -127
  0x25, 0x7F,  // logical max 127
  0x75, 0x08,  // report size 8
  0x95, 0x03,  // report count 3
  0x81, 0x06,  // input (data, var, relative)
  0xC0,  // end collection
  0xC0  // end collection
};

const uint8_t KEY_NEXT       = 1 << 0;
const uint8_t KEY_PREV       = 1 << 1;
const uint8_t KEY_PLAY_PAUSE = 1 << 3;
const uint8_t KEY_VOL_UP     = 1 << 5;
const uint8_t KEY_VOL_DOWN   = 1 << 6;

// some hosts ignore a 0ms press
const unsigned long KEY_HOLD_MS = 15;

// scroll mode: next/prev scroll reels/shorts instead of skipping songs, hold = tap
// (iOS only sends play/pause to the music app so it can't pause a reel)
// toggled by holding past SCROLL_HOLD_MS. sends a burst bc 1 wheel tick doesn't always flip the page
const int8_t SCROLL_NEXT_DIR = -1;  // flip if backwards
const int8_t SCROLL_STEP = 8;  // wheel units per report
const int SCROLL_REPORTS = 5;  // reports per skip
const unsigned long SCROLL_GAP_MS = 10;

// wheel doesn't always work on reels/shorts so fake a swipe instead: press, drag, release, move cursor back
// set false for plain wheel (android, drag selects there)
const bool USE_DRAG = true;
const int8_t DRAG_NEXT_DIR = -1;  // up the screen, flip if backwards
const int8_t DRAG_STEP = 25;  // per report
const int DRAG_REPORTS = 10;  // ~250 total
const unsigned long DRAG_GAP_MS = 12;
const unsigned long DRAG_PAUSE_MS = 30;  // after release, before moving back
const unsigned long SCROLL_HOLD_MS = 1500;
const unsigned long CLICK_HOLD_MS = 30;
bool scrollMode = false;

NimBLEHIDDevice *hid = nullptr;
NimBLECharacteristic *mediaReport = nullptr;
NimBLECharacteristic *mouseReport = nullptr;
NimBLEServer *pServer = nullptr;
volatile bool bleConnected = false;
volatile bool authDone = false;
volatile uint16_t connHandle = 0;
bool wasConnected = false;
char peerAddr[24] = "";

// apple media service, iphone sends now playing info (same thing apple watch uses)
// iOS only, other phones just get the gesture anims
static const char *AMS_SERVICE       = "89D3502B-0F36-433A-8EF4-C502AD55F8DC";
static const char *AMS_ENTITY_UPDATE = "2F7CABCE-808D-411F-9A0C-BB92BA96C102";

bool amsFound = false;
int amsTries = 0;
unsigned long amsNextTry = 0;

float amsElapsed = 0;  // secs into song at amsUpdated
float amsRate = 1.0;
float amsDuration = 0;
int amsState = 0;  // 0 paused, 1 playing, 2 rew, 3 ff
unsigned long amsUpdated = 0;

// zone in cm. anything sitting still within 1m for 5s = back wall, zone ends just before it
// otherwise 30cm
const float DETECT_MIN = 2.0;
const float DEFAULT_ZONE_MAX = 30.0;
float zoneMax = DEFAULT_ZONE_MAX;

// calibration
const float CALIB_RANGE = 100.0;  // 1m
const float CALIB_MIN = 10.0;  // closer is prob a hand
const unsigned long CALIB_HOLD_MS = 5000;  // how long it has to sit still
const float CALIB_WOBBLE = 3.0;  // cm, still counts as same object
const unsigned long CALIB_LOSS_MS = 1000;  // before going back to default
const float CALIB_MARGIN = 0.2;  // gap between zone and wall, % of wall dist

float wallDist = -1;
unsigned long stillSince = 0;
unsigned long nothingSince = 0;
bool calibrated = false;

// gesture timing
const unsigned long HOLD_TIME = 300;
const unsigned long PASS_WINDOW = 800;

// ms not samples, sensor read speed varies
// rides out dropouts mid wave but still splits 2 fast waves
const unsigned long GONE_MS = 100;

// led flash
int flashPin = -1;
unsigned long flashStart = 0;
const unsigned long FLASH_MS = 150;

bool handIn = false;
unsigned long enterTime = 0;
bool holdFired = false;
bool justPaused = false;  // can still turn into scroll toggle

int passCount = 0;
unsigned long passTime = 0;

// volume mode: pass then hold. where the hand stops = center
// above center ramps up, below ramps down, near center stops. leave zone to exit
bool volumeMode = false;
bool ramping = false;
bool rampUp = false;
unsigned long lastVolSend = 0;
const unsigned long VOL_INTERVAL = 80;  // was 200
float startDist = 0;  // volume mode center
float lastDist = 0;
const float VOL_DEADZONE = 2.0;  // cm from center before ramping

// strip shows gestures not volume, no way to read volume back over hid
enum Anim { ANIM_NONE, ANIM_NEXT, ANIM_PREV, ANIM_PULSE, ANIM_VOL_UP, ANIM_VOL_DN, ANIM_VOL_WAIT, ANIM_MODE };
Anim anim = ANIM_NONE;
unsigned long animStart = 0;
const unsigned long ANIM_STEP = 45;  // ms per led
const unsigned long PULSE_MS = 320;
const unsigned long MODE_MS = 500;  // 2 blinks
const unsigned long FRAME_MS = 20;  // limit redraws
unsigned long lastFrame = 0;

// pink -> purple, for volume mode
CRGB purple(float pos) {
  int r = map(pos * 100, 0, 100, 255, 148);
  int g = map(pos * 100, 0, 100,  20,   0);
  int b = map(pos * 100, 0, 100, 147, 211);
  return CRGB(r, g, b);
}

unsigned long goneSince = 0;

// serial debug print
const unsigned long PRINT_MS = 200;
unsigned long lastPrint = 0;

// false if sensor never came up, bt still runs
bool sensorReady = false;

float readDist() {
  if (!sensorReady) return -1;
  VL53L0X_RangingMeasurementData_t measure;
  lox.rangingTest(&measure, false);
  if (measure.RangeStatus != 0) return -1;  // anything but 0 is garbage
  return measure.RangeMilliMeter / 10.0;  // mm to cm
}

// finds a back wall. a moving hand keeps resetting the timer so only stuff that sits still counts
void calibrate(float dist) {
  bool seen = (dist >= DETECT_MIN && dist <= CALIB_RANGE);

  if (!seen) {
    // nothing in 1m, wait a sec then go back to 30cm
    if (nothingSince == 0) nothingSince = millis();
    if (calibrated && millis() - nothingSince >= CALIB_LOSS_MS) {
      zoneMax = DEFAULT_ZONE_MAX;
      calibrated = false;
      Serial.println("No object within 1m - zone reset to default 30cm");
    }
    wallDist = -1;
    stillSince = 0;
    return;
  }
  nothingSince = 0;

  float diff = dist - wallDist;
  if (diff < 0) diff = -diff;

  if (wallDist < 0 || diff > CALIB_WOBBLE) {
    // new or moved, restart timer
    wallDist = dist;
    stillSince = millis();
    return;
  }

  wallDist = (wallDist * 0.9f) + (dist * 0.1f);  // smoothing

  if (millis() - stillSince >= CALIB_HOLD_MS && wallDist >= CALIB_MIN) {
    // end zone short of the wall or sensor noise reads as fake gestures
    float margin = wallDist * CALIB_MARGIN;
    if (margin < CALIB_WOBBLE) margin = CALIB_WOBBLE;
    zoneMax = wallDist - margin;
    if (!calibrated) {
      calibrated = true;
      Serial.print("Zones calibrated to object at ");
      Serial.print(wallDist);
      Serial.println("cm");
    }
  }
}

void flashLed(int pin) {
  if (flashPin >= 0) digitalWrite(flashPin, LOW);
  digitalWrite(pin, HIGH);
  flashPin = pin;
  flashStart = millis();
}

void handleFlash() {
  if (flashPin >= 0 && millis() - flashStart >= FLASH_MS) {
    digitalWrite(flashPin, LOW);
    flashPin = -1;
  }
}

// light blue -> dark blue
CRGB blue(float pos) {
  int r = map(pos * 100, 0, 100, 120,   0);
  int g = map(pos * 100, 0, 100, 200,   0);
  int b = map(pos * 100, 0, 100, 255, 120);
  return CRGB(r, g, b);
}

void stripOff() {
  FastLED.clear();
  FastLED.show();
}

// ams only updates on change so estimate in between
void drawProgress() {
  if (amsDuration < 1.0) return;  // no song yet

  float pos = amsElapsed;
  if (amsState == 1) pos += (millis() - amsUpdated) / 1000.0f * amsRate;
  float frac = constrain(pos / amsDuration, 0.0f, 1.0f);

  float lit = frac * NUMPIXELS;
  int full = (int)lit;
  uint8_t partial = (uint8_t)((lit - full) * 255);

  for (int i = 0; i < NUMPIXELS; i++) {
    leds[i] = blue((float)i / (NUMPIXELS - 1));
    if (i > full)       leds[i] = CRGB::Black;
    else if (i == full) leds[i].nscale8(partial);  // dim last led so it's smoother
  }
  FastLED.show();
}

void startAnim(Anim a) {
  anim = a;
  animStart = millis();
}

// one frame per call, turns itself off when done
void drawAnim() {
  if (anim == ANIM_NONE) return;
  unsigned long t = millis() - animStart;

  if (anim == ANIM_VOL_WAIT) {
    // odd/even leds fade back and forth, 1 swap per sec
    const unsigned long BREATHE_MS = 1000;
    float phase = (t % BREATHE_MS) / (float)BREATHE_MS;
    float even = (sin(2 * PI * phase) + 1.0f) / 2.0f;
    float odd  = 1.0f - even;

    for (int i = 0; i < NUMPIXELS; i++) {
      leds[i] = purple((float)i / (NUMPIXELS - 1));
      float level = (i % 2 == 0) ? even : odd;
      leds[i].nscale8((uint8_t)(level * 255));
    }
    FastLED.show();
    return;  // loops until volume mode changes
  }

  if (anim == ANIM_MODE) {
    // green = scroll on, orange = off
    if (t >= MODE_MS) { anim = ANIM_NONE; stripOff(); return; }
    bool lit = ((t / (MODE_MS / 4)) % 2) == 0;
    CRGB c = CRGB::Black;
    if (lit) c = scrollMode ? CRGB(0, 255, 0) : CRGB(255, 100, 0);
    fill_solid(leds, NUMPIXELS, c);
    FastLED.show();
    return;
  }

  if (anim == ANIM_PULSE) {
    if (t >= PULSE_MS) { anim = ANIM_NONE; stripOff(); return; }
    uint8_t fade = 255 - (t * 255 / PULSE_MS);
    for (int i = 0; i < NUMPIXELS; i++) {
      leds[i] = blue((float)i / (NUMPIXELS - 1));
      leds[i].nscale8(fade);
    }
    FastLED.show();
    return;
  }

  unsigned long frame = t / ANIM_STEP;
  bool looping = (anim == ANIM_VOL_UP || anim == ANIM_VOL_DN);
  if (!looping && frame >= NUMPIXELS) { anim = ANIM_NONE; stripOff(); return; }

  int head = frame % NUMPIXELS;
  if (anim == ANIM_PREV || anim == ANIM_VOL_DN) head = NUMPIXELS - 1 - head;

  for (int i = 0; i < NUMPIXELS; i++) {
    int behind = (anim == ANIM_PREV || anim == ANIM_VOL_DN) ? i - head : head - i;
    if (behind >= 0 && behind < 3) {  // head + tail
      leds[i] = looping ? purple((float)i / (NUMPIXELS - 1))
                         : blue((float)i / (NUMPIXELS - 1));
      leds[i].nscale8(255 >> (behind * 2));
    } else {
      leds[i] = CRGB::Black;
    }
  }
  FastLED.show();
}

// press + release, otherwise it's a stuck key and volume repeats forever
void sendKey(uint8_t mask, const char *label) {
  if (!bleConnected || mediaReport == nullptr) return;

  uint8_t v = mask;
  mediaReport->setValue(&v, 1);
  mediaReport->notify();
  delay(KEY_HOLD_MS);
  v = 0;
  mediaReport->setValue(&v, 1);
  mediaReport->notify();

  Serial.print("SENT: ");
  Serial.println(label);
}

// mouse report: [buttons][x][y][wheel]
void sendScroll(int8_t dir, const char *label) {
  if (!bleConnected || mouseReport == nullptr) return;

  uint8_t r[4] = {0, 0, 0, (uint8_t)(int8_t)(dir * SCROLL_STEP)};
  for (int i = 0; i < SCROLL_REPORTS; i++) {
    mouseReport->setValue(r, sizeof(r));
    mouseReport->notify();
    delay(SCROLL_GAP_MS);
  }

  Serial.print("SENT: ");
  Serial.println(label);
}

void mouseSend(uint8_t buttons, int8_t dy) {
  uint8_t r[4] = {buttons, 0, (uint8_t)dy, 0};
  mouseReport->setValue(r, sizeof(r));
  mouseReport->notify();
}

void sendDrag(int8_t dir, const char *label) {
  if (!bleConnected || mouseReport == nullptr) return;

  int8_t dy = dir * DRAG_STEP;
  mouseSend(1, 0);  // press
  delay(DRAG_GAP_MS);
  for (int i = 0; i < DRAG_REPORTS; i++) {
    mouseSend(1, dy);
    delay(DRAG_GAP_MS);
  }
  mouseSend(0, 0);  // release
  delay(DRAG_PAUSE_MS);
  for (int i = 0; i < DRAG_REPORTS; i++) {  // move cursor back
    mouseSend(0, -dy);
    delay(DRAG_GAP_MS);
  }

  Serial.print("SENT: ");
  Serial.println(label);
}

// media key normally, swipe/scroll in scroll mode
void doNext() {
  if (!scrollMode) sendKey(KEY_NEXT, "NEXT");
  else if (USE_DRAG) sendDrag(DRAG_NEXT_DIR, "SWIPE NEXT");
  else sendScroll(SCROLL_NEXT_DIR, "SCROLL NEXT");
  startAnim(ANIM_NEXT);
}

void doPrev() {
  if (!scrollMode) sendKey(KEY_PREV, "PREV");
  else if (USE_DRAG) sendDrag(-DRAG_NEXT_DIR, "SWIPE PREV");
  else sendScroll(-SCROLL_NEXT_DIR, "SCROLL PREV");
  startAnim(ANIM_PREV);
}

// left click = tap wherever the cursor is (usually middle of screen)
void sendClick(const char *label) {
  if (!bleConnected || mouseReport == nullptr) return;

  uint8_t r[4] = {1, 0, 0, 0};
  mouseReport->setValue(r, sizeof(r));
  mouseReport->notify();
  delay(CLICK_HOLD_MS);
  r[0] = 0;
  mouseReport->setValue(r, sizeof(r));
  mouseReport->notify();

  Serial.print("SENT: ");
  Serial.println(label);
}

// tap in scroll mode
void doPlayPause() {
  if (scrollMode) sendClick("CLICK");
  else sendKey(KEY_PLAY_PAUSE, "PLAY/PAUSE");
}

// data: [entity][attribute][flags][value]
void onAms(NimBLERemoteCharacteristic *chr, uint8_t *data, size_t len, bool isNotify) {
  if (len < 3) return;

  char buf[48];
  size_t n = len - 3;
  if (n >= sizeof(buf)) n = sizeof(buf) - 1;
  memcpy(buf, data + 3, n);
  buf[n] = '\0';

  if (data[0] == 0 && data[1] == 1) {  // player info
    // "state,rate,elapsed", fields can be empty so keep old value
    char *f[3] = {buf, nullptr, nullptr};
    int nf = 1;
    for (char *c = buf; *c && nf < 3; c++) {
      if (*c == ',') { *c = '\0'; f[nf++] = c + 1; }
    }
    if (f[0] && *f[0]) amsState   = atoi(f[0]);
    if (f[1] && *f[1]) amsRate    = atof(f[1]);
    if (f[2] && *f[2]) amsElapsed = atof(f[2]);
    amsUpdated = millis();
  } else if (data[0] == 2 && data[1] == 3) {  // song length
    amsDuration = atof(buf);
  }
}

// we're the peripheral but can still read the phone's services through getClient()
void setupAMS() {
  NimBLEClient *client = pServer->getClient(connHandle);
  if (!client) return;

  NimBLERemoteService *svc = client->getService(AMS_SERVICE);
  if (!svc) {
    Serial.println("AMS not offered - gesture animations only");
    return;
  }

  NimBLERemoteCharacteristic *eu = svc->getCharacteristic(AMS_ENTITY_UPDATE);
  if (!eu || !eu->subscribe(true, onAms)) {
    Serial.println("AMS entity update subscribe failed");
    return;
  }

  const uint8_t wantPlayer[] = {0, 1};  // state, rate, elapsed
  const uint8_t wantTrack[]  = {2, 3};  // length
  eu->writeValue(wantPlayer, sizeof(wantPlayer), true);
  eu->writeValue(wantTrack, sizeof(wantTrack), true);

  amsFound = true;
  Serial.println("AMS connected - progress bar active");
}

// just sets flags, leds get turned off in loop() not the bt task
class Callbacks : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer *server, NimBLEConnInfo &info) override {
    // id address bc apple devices change their normal one every few mins
    strncpy(peerAddr, info.getIdAddress().toString().c_str(), sizeof(peerAddr) - 1);
    peerAddr[sizeof(peerAddr) - 1] = '\0';
    connHandle = info.getConnHandle();
    bleConnected = true;
  }
  void onDisconnect(NimBLEServer *server, NimBLEConnInfo &info, int reason) override {
    bleConnected = false;
    authDone = false;
    amsFound = false;
    amsTries = 0;
    amsDuration = 0;
    NimBLEDevice::startAdvertising();  // doesn't come back without this
  }
  // iOS hides ams until encrypted
  void onAuthenticationComplete(NimBLEConnInfo &info) override {
    authDone = true;
    amsNextTry = 0;
  }
};

void resetGestures() {
  passCount = 0;
  ramping = false;
  volumeMode = false;
}

// divider ratio, 2 100k resistors = 2.0
const float DIVIDER = 2.0;

const unsigned long BATT_CHECK_MS = 60000;  // 1 min
unsigned long lastBattCheck = 0;
uint8_t battPct = 100;

// lipo voltage isn't linear so use a curve
struct BattPt { float voltage; uint8_t percent; };
const BattPt battCurve[] = {
  {4.20, 100}, {4.15, 95}, {4.11, 90}, {4.08, 85}, {4.02, 80},
  {3.98, 75},  {3.95, 70}, {3.91, 65}, {3.87, 60}, {3.85, 55},
  {3.84, 50},  {3.82, 45}, {3.80, 40}, {3.79, 35}, {3.77, 30},
  {3.75, 25},  {3.73, 20}, {3.71, 15}, {3.69, 10}, {3.61, 5},
  {3.27, 0}
};
const int CURVE_LEN = sizeof(battCurve) / sizeof(battCurve[0]);

uint8_t voltsToPct(float v) {
  if (v >= battCurve[0].voltage) return 100;
  if (v <= battCurve[CURVE_LEN - 1].voltage) return 0;
  for (int i = 0; i < CURVE_LEN - 1; i++) {
    if (v <= battCurve[i].voltage && v >= battCurve[i + 1].voltage) {
      float span = battCurve[i].voltage - battCurve[i + 1].voltage;
      float frac = (v - battCurve[i + 1].voltage) / span;
      return battCurve[i + 1].percent +
             (uint8_t)(frac * (battCurve[i].percent - battCurve[i + 1].percent));
    }
  }
  return 0;
}

// analogReadMilliVolts is calibrated, avg of 8 reads
uint8_t readBattery() {
  const int SAMPLES = 8;
  uint32_t total = 0;
  for (int i = 0; i < SAMPLES; i++) total += analogReadMilliVolts(BATT_PIN);
  float pinV = (total / (float)SAMPLES) / 1000.0f;
  float battV = pinV * DIVIDER;
  return voltsToPct(battV);
}

void setup() {
  // serial first so we can see if the sensor fails
  Serial.begin(9600);
  Serial.println("SPARC booting (BLE HID)");

  NimBLEDevice::init("SPARC");
  NimBLEDevice::setSecurityAuth(true, false, true);  // bonding, no mitm, secure conn
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);

  pServer = NimBLEDevice::createServer();
  NimBLEServer *server = pServer;
  server->setCallbacks(new Callbacks());

  hid = new NimBLEHIDDevice(server);
  mediaReport = hid->getInputReport(MEDIA_ID);
  mouseReport = hid->getInputReport(MOUSE_ID);
  hid->setManufacturer("SPARC");
  hid->setPnp(0x02, 0x303A, 0x0001, 0x0100);
  hid->setHidInfo(0x00, 0x01);
  hid->setReportMap(reportMap, sizeof(reportMap));
  battPct = readBattery();
  hid->setBatteryLevel(battPct);
  Serial.printf("Battery: %d%%\n", battPct);
  server->start();

  // GENERIC_HID not keyboard (see report map)
  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  adv->setAppearance(GENERIC_HID);
  adv->addServiceUUID(hid->getHidService()->getUUID());
  adv->enableScanResponse(true);
  adv->start();

  Wire.begin(I2C_SDA, I2C_SCL);

  FastLED.addLeds<WS2812B, LED_PIN, GRB>(leds, NUMPIXELS);
  FastLED.setBrightness(10);
  FastLED.clear();
  FastLED.show();


  // sensor is still booting on cold power up, retry a few times. bt starts either way
  delay(200);
  for (int i = 0; i < 5 && !sensorReady; i++) {
    sensorReady = lox.begin();
    if (!sensorReady) delay(200);
  }
  // long range mode so calibration can see 1m
  // then set budget back to 20ms, otherwise fast waves get missed
  if (sensorReady) {
    lox.configSensor(Adafruit_VL53L0X::VL53L0X_SENSE_LONG_RANGE);
    lox.setMeasurementTimingBudgetMicroSeconds(20000);
  }

  if (sensorReady) Serial.println("VL53L0X ready");
  else Serial.printf("VL53L0X NOT FOUND - check wiring (SDA=%d, SCL=%d, 3V3, GND)\n",
                     I2C_SDA, I2C_SCL);

  pinMode(ledPause, OUTPUT);
  digitalWrite(ledPause, HIGH);

  Serial.println("setup done - advertising as SPARC");
}

void loop() {
  if (bleConnected && !wasConnected) {
    wasConnected = true;
    Serial.print("BLE connected: ");
    Serial.println(peerAddr);
  } else if (!bleConnected && wasConnected) {
    //digitalWrite(ledPause, LOW);
    anim = ANIM_NONE;
    stripOff();
    flashPin = -1;
    resetGestures();
    scrollMode = false;
    handIn = false;
    goneSince = 0;
    zoneMax = DEFAULT_ZONE_MAX;
    wallDist = -1;
    stillSince = 0;
    nothingSince = 0;
    calibrated = false;
    wasConnected = false;
    Serial.println("BLE disconnected");
  }

  float dist = readDist();
  calibrate(dist);

  if (millis() - lastPrint >= PRINT_MS) {
    lastPrint = millis();
    Serial.print("dist=");
    if (dist < 0) Serial.print("--");
    else Serial.print(dist);
    Serial.print("cm  zone=0-");
    Serial.print(zoneMax);
    Serial.print(calibrated ? "  [calibrated]" : "  [default]");
    Serial.print(bleConnected ? "" : "  (not connected)");
    Serial.println();
  }

  if (millis() - lastBattCheck >= BATT_CHECK_MS) {
    lastBattCheck = millis();
    uint8_t pct = readBattery();
    if (pct != battPct) {
      battPct = pct;
      hid->setBatteryLevel(pct);
      Serial.printf("Battery: %d%%\n", pct);
    }
  }

  if (!bleConnected) return;

  if (ramping && millis() - lastVolSend >= VOL_INTERVAL) {
    lastVolSend = millis();
    sendKey(rampUp ? KEY_VOL_UP : KEY_VOL_DOWN, rampUp ? "VOL+" : "VOL-");
  }

  // volume leds: purple when idle, comet when ramping, off after exit
  if (volumeMode) {
    if (!ramping && anim != ANIM_VOL_WAIT) startAnim(ANIM_VOL_WAIT);
  } else if (anim == ANIM_VOL_UP || anim == ANIM_VOL_DN || anim == ANIM_VOL_WAIT) {
    anim = ANIM_NONE;
    stripOff();
  }

  // gesture anim goes over the progress bar
  if (millis() - lastFrame >= FRAME_MS) {
    lastFrame = millis();
    if (anim != ANIM_NONE) drawAnim();
    else if (amsFound)     drawProgress();
  }

  if (authDone && !amsFound && amsTries < 5 && millis() >= amsNextTry) {
    amsTries++;
    amsNextTry = millis() + 2000;
    setupAMS();
  }

  handleFlash();

  bool inZone = (dist >= DETECT_MIN && dist <= zoneMax);

  if (inZone) goneSince = 0;
  else if (goneSince == 0) goneSince = millis();
  bool handGone = (!inZone && goneSince != 0 &&
                            millis() - goneSince >= GONE_MS);

  if (inZone && !handIn) {
    handIn = true;
    enterTime = millis();
    holdFired = false;
    justPaused = false;
    startDist = dist;
    lastDist = dist;
  }

  else if (handGone && handIn) {
    handIn = false;
    goneSince = 0;

    if (volumeMode) {
      // leaving the zone is the only way out of volume mode
      volumeMode = false;
      ramping = false;
    } else if (!holdFired) {
      // only counts as a pass if it left before HOLD_TIME
      if (passCount == 0) {
        passCount = 1;
        passTime = millis();
      } else if (passCount == 1 && millis() - passTime <= PASS_WINDOW) {
        doPrev();
        passCount = 0;
      } else {
        passCount = 1;
        passTime = millis();
      }
    }
  }

  else if (inZone && handIn) {
    lastDist = dist;

    // checked every loop. only restart the anim when direction changes or it freezes
    if (volumeMode) {
      float delta = lastDist - startDist;
      bool up   = delta >= VOL_DEADZONE;
      bool down = delta <= -VOL_DEADZONE;

      if (up || down) {
        bool flipped = !ramping || (rampUp != up);
        rampUp = up;
        ramping = true;
        if (flipped) {
          lastVolSend = 0;
          startAnim(rampUp ? ANIM_VOL_UP : ANIM_VOL_DN);
        }
      } else {
        ramping = false;
      }
    }

    if (!holdFired && millis() - enterTime >= HOLD_TIME) {
      holdFired = true;
      // pass right before = volume mode, otherwise play/pause
      bool passThenHold = (passCount == 1 &&
                            millis() - passTime <= PASS_WINDOW);
      resetGestures();
      if (passThenHold) {
        volumeMode = true;
        // center = where the hand is now
        startDist = dist;
        lastDist = dist;
      } else {
        doPlayPause();
        startAnim(ANIM_PULSE);
        //flashLed(ledPause);
        justPaused = true;
      }
    }

    // still holding = scroll toggle, undo the pause
    if (justPaused && millis() - enterTime >= SCROLL_HOLD_MS) {
      justPaused = false;
      doPlayPause();
      scrollMode = !scrollMode;
      startAnim(ANIM_MODE);
      Serial.println(scrollMode ? "Scroll mode ON" : "Scroll mode OFF");
    }
  }

  if (!handIn && passCount == 1 && millis() - passTime > PASS_WINDOW) {
    doNext();
    passCount = 0;
  }
}
