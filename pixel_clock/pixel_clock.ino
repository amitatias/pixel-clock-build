#include <WiFi.h>
#include <WebServer.h>
#include <ArduinoOTA.h>
#include <time.h>
#include <ESP32-HUB75-MatrixPanel-I2S-DMA.h>
#include "page.h"
#include <Preferences.h>
#include "icons.h"
#include "icons_v2.h"  // moon phases (A2) + moon_cloud, fog, snow, no_internet
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <WiFiClientSecure.h>
#include "secrets.h"
#include "settings.h"
#include "boot.h"
#include "calendar.h"
#include "hourglass.h"
#include "spotify_icon.h"

const char* TZ_ISRAEL = "IST-2IDT,M3.4.4/26,M10.5.0";

#define PANEL_WIDTH 64
#define PANEL_HEIGHT 64
HUB75_I2S_CFG::i2s_pins pins = { 25, 26, 27, 14, 12, 13, 23, 19, 5, 17, 18, 4, 15, 16 };
MatrixPanel_I2S_DMA* display;
WebServer server(80);

// ===== Colors (Septembit) =====
const uint8_t COLOR_MAIN[3] = { 255, 252, 243 };
const uint8_t COLOR_ACCENT[3] = { 251, 46, 134 };
const uint8_t COLOR_DIM[3] = { 46, 40, 63 };
const uint8_t COLOR_VOLT[3] = { 0x2B, 0xF0, 0x8A };  // MTCA signature = "act now" (calendar alert)


// ===== State =====
// Up here on purpose: Arduino writes function prototypes at the top of the file,
// so a type used as a return value must exist before them.
enum EventPhase { EV_NONE, EV_NOTICE, EV_URGENT };
enum BudgetState { B_IDLE, B_RUN, B_PAUSE, B_DONE };  // time budget (stopwatch / timer)

bool nightMode = false;     // the result: night colours + brightness right now
int brightness = 40;
const int NIGHT_BRIGHTNESS = 8;
// Night by the clock (spec: a fixed time of day, overrides everything). 22:00 → 07:00.
const int NIGHT_FROM_HOUR = 22, NIGHT_TO_HOUR = 7;
bool nightOverride = false;  // the web switch flipped it by hand → holds until the schedule's next change
bool lastScheduleNight = false;
bool netStarted = false;  // OTA / server / NTP / weather already started?

bool showingMessage = false;
String message = "";
int scrollX = PANEL_WIDTH;
int messageLoops = 0;
unsigned long lastStep = 0;
int lastSecond = -1;

Preferences prefs;

// ===== Icon animation =====
const int ICON_X = 2, ICON_Y = 44;       // where the icon sits on the panel
const unsigned long ANIM_EVERY = 30000;  // TESTING: every 5 s → change to 30000 when done
const unsigned long FRAME_MS = 500;      // same as in Piskel
bool animationsOn = true;
bool animating = false;
int iconFrame = 0;
unsigned long lastAnimStart = 0, lastFrame = 0;

struct Icon {
  const char* name;
  const uint32_t* frames;  // all frames as ONE long strip
  int count;
};

Icon icons[] = {
  { "sun", &sun_data[0][0], SUN_FRAME_COUNT },           // 0
  { "moon", &moon_wax_crescent_data[0][0], MOON_WAX_CRESCENT_FRAME_COUNT },  // 1 (phase unknown)
  { "partly", &partly_data[0][0], PARTLY_FRAME_COUNT },  // 2
  { "cloud", &cloud_data[0][0], CLOUD_FRAME_COUNT },     // 3
  { "rain", &rain_data[0][0], RAIN_FRAME_COUNT },        // 4
  { "storm", &storm_data[0][0], STORM_FRAME_COUNT },     // 5
  // moon phases (direction A2, icons_v2.h)
  { "moon_new", &moon_new_data[0][0], MOON_NEW_FRAME_COUNT },  // 6
  { "moon_wax_crescent", &moon_wax_crescent_data[0][0], MOON_WAX_CRESCENT_FRAME_COUNT },  // 7
  { "moon_first_q", &moon_first_q_data[0][0], MOON_FIRST_Q_FRAME_COUNT },  // 8
  { "moon_wax_gibbous", &moon_wax_gibbous_data[0][0], MOON_WAX_GIBBOUS_FRAME_COUNT },  // 9
  { "moon_full", &moon_full_data[0][0], MOON_FULL_FRAME_COUNT },  // 10
  { "moon_wan_gibbous", &moon_wan_gibbous_data[0][0], MOON_WAN_GIBBOUS_FRAME_COUNT },  // 11
  { "moon_last_q", &moon_last_q_data[0][0], MOON_LAST_Q_FRAME_COUNT },  // 12
  { "moon_wan_crescent", &moon_wan_crescent_data[0][0], MOON_WAN_CRESCENT_FRAME_COUNT },  // 13
  { "moon_cloud", &moon_cloud_data[0][0], MOON_CLOUD_FRAME_COUNT },  // 14 partly cloudy, night
  { "fog", &fog_data[0][0], FOG_FRAME_COUNT },                       // 15
  { "snow", &snow_data[0][0], SNOW_FRAME_COUNT },                    // 16
  { "no_internet", &no_internet_data[0][0], NO_INTERNET_FRAME_COUNT },  // 17 weather stale
};
const int ICON_COUNT = sizeof(icons) / sizeof(icons[0]);
const int MOON_FIRST = 6;  // index of moon_new in icons[]
const int ICON_MOON_CLOUD = 14, ICON_FOG = 15, ICON_SNOW = 16, ICON_NO_NET = 17;
int currentIcon = 0;

// ===== Weather =====
const char* WEATHER_URL =
  "https://api.open-meteo.com/v1/forecast?latitude=" WEATHER_LAT "&longitude=" WEATHER_LON
  "&current=temperature_2m,weather_code,is_day"
  "&daily=moon_phase&forecast_days=1&timezone=auto"
  "&minutely_15=precipitation&forecast_minutely_15=9&timeformat=unixtime";
float moonPhase = -1;                        // -1 = not known yet (0 is a real value: new moon)

// Rain in 15-minute slots: the current slot + 8 more = 2 hours ahead.
// rainT[i] = when slot i ENDS (UTC epoch), rainMm[i] = mm that fall in the 15 min before it.
const int RAIN_SLOTS = 9;
time_t rainT[RAIN_SLOTS];
float rainMm[RAIN_SLOTS];
int rainCount = 0;  // how many slots we really got (0 = no rain data)
// Up here (not next to the function) because Arduino auto-writes function prototypes
// near the top of the file, and they must already know this type.
const float RAIN_MM = 0.1;  // a slot with at least this much counts as "raining"
const int SLOT_SEC = 900;   // 15 minutes

struct RainChange {
  bool found;     // false = no change in the next 2 hours
  bool toRain;    // true = rain starts, false = rain stops (dry)
  time_t at;      // when the change begins (start of that slot)
};

const unsigned long WEATHER_EVERY = 900000;  // TESTING: 20 s → later 900000 (15 min)

float weatherTemp = 0;
int weatherCode = -1;
bool weatherIsDay = true;
bool haveWeather = false;
unsigned long lastWeatherTry = 0;  // when we last TRIED
unsigned long lastWeatherOk = 0;   // when we last SUCCEEDED
const unsigned long STALE_AFTER = 7200000;
int weatherFails = 0;              // failed fetches in a row (2 = ~30 min without internet)
unsigned long wifiLostAt = 0;      // 0 = WiFi is up
String weatherStatus = "not fetched yet";

const uint32_t* frameData(int k) {
  return icons[currentIcon].frames + k * 256;  // frame k starts after k full frames
}

// ===== Colors by role =====
uint16_t pick(const uint8_t c[3]) {
  return display->color565(c[0], c[1], c[2]);
}
uint16_t colorMain() {
  return nightMode ? display->color565(255, 0, 0) : pick(COLOR_MAIN);
}
uint16_t colorAccent() {
  return nightMode ? display->color565(200, 0, 0) : pick(COLOR_ACCENT);
}
uint16_t colorDim() {
  return nightMode ? display->color565(100, 0, 0) : pick(COLOR_DIM);
}
uint16_t colorAlert() {
  return nightMode ? display->color565(255, 0, 0) : pick(COLOR_VOLT);
}


void applyBrightness() {
  display->setBrightness8(nightMode ? NIGHT_BRIGHTNESS : brightness);
}
void redrawNow() {
  lastSecond = -1;
}

// ===== Drawing =====
void showText(const char* text, uint16_t color) {
  display->clearScreen();
  display->setTextSize(2);
  display->setTextColor(color);
  display->setCursor(2, 24);
  display->print(text);
}

void drawSmallClock() {
  struct tm now;
  if (!getLocalTime(&now, 0)) return;
  char clockText[6];
  strftime(clockText, sizeof(clockText), "%H:%M", &now);
  display->setTextSize(1);
  display->setTextColor(colorDim());
  display->setCursor(1, 1);
  display->print(clockText);
}

void drawBitmap(const uint32_t* px, int x0, int y0, int w, int h) {
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      uint32_t c = px[y * w + x];
      uint8_t a = (c >> 24) & 0xFF;
      if (a == 0) continue;  // transparent → skip
      uint8_t r = c & 0xFF;  // Piskel stores 0xAABBGGRR
      uint8_t g = (c >> 8) & 0xFF;
      uint8_t b = (c >> 16) & 0xFF;
      if (nightMode) {  // night: brightness → red
        uint8_t lum = (r * 30 + g * 59 + b * 11) / 100;
        r = lum;
        g = 0;
        b = 0;
      }
      display->drawPixel(x0 + x, y0 + y, display->color565(r, g, b));
    }
  }
}

void drawIcon(const uint32_t* frame, int x0, int y0) {
  drawBitmap(frame, x0, y0, 16, 16);
}

// ===== Boot animation (MTCA logo, 48x48 centered) =====
// Non-blocking: call bootTick() often from any waiting loop; it draws a new frame only every BOOT_FRAME_MS.
// The logo builds up once (A B C D), then "stands and jumps" in a loop until the clock is ready.
const uint8_t BOOT_BUILD[] = { 0, 1, 2, 3 };           // A B C D (frame numbers in boot.h), played once
const uint8_t BOOT_IDLE[] = { 4, 4, 4, 4, 4, 5, 4 };   // E E E E E F E: stand... jump, repeated
const int BOOT_FRAME_MS = 150;
const unsigned long BOOT_MAX_MS = 25000;  // give up waiting for WiFi + time after this → clock shows "--:--"

bool bootCycleDone = false;  // true after the logo has built up and jumped at least once
// Globals (not static inside bootTick) so bootRestart() can rewind them: the igniter replays the logo.
unsigned long bootLast = 0;
size_t bootStep = 0;  // 0..3 = build, then idle (wraps inside the idle part)

void bootRestart() {  // next bootTick() draws frame A right away and builds the logo again
  bootStep = 0;
  bootLast = millis() - BOOT_FRAME_MS;
}

void bootTick() {
  if (millis() - bootLast < BOOT_FRAME_MS) return;  // not time for a new frame yet
  bootLast = millis();

  const size_t nBuild = sizeof(BOOT_BUILD);
  uint8_t frame = bootStep < nBuild ? BOOT_BUILD[bootStep] : BOOT_IDLE[bootStep - nBuild];
  display->clearScreen();
  drawBitmap(boot[frame], 8, 8, 48, 48);

  bootStep++;
  if (bootStep >= nBuild + sizeof(BOOT_IDLE)) {  // one full "stand + jump" cycle is done
    bootStep = nBuild;  // loop the idle part only, never the build
    bootCycleDone = true;
  }
}

// Keep the logo moving while we wait for something (max until BOOT_MAX_MS since power-up)
bool bootWait(bool (*ready)()) {
  // wait until ready AND the logo jumped at least once (fast WiFi used to skip the jump)
  while ((!ready() || !bootCycleDone) && millis() < BOOT_MAX_MS) {
    bootTick();
    delay(10);  // also lets WiFi/NTP work in the background
  }
  return ready();
}

void updateIconAnimation() {
  if (!weatherFresh() || offline()) return;  // the cloud-X icon is static
  if (spotifyRowShown()) return;  // the Spotify icon sits there now
  if (!animating) {
    if (animationsOn && millis() - lastAnimStart > ANIM_EVERY) {
      animating = true;  // start a burst
      lastAnimStart = millis();
      lastFrame = millis();
    }
    return;
  }

  if (millis() - lastFrame >= FRAME_MS) {
    lastFrame = millis();
    iconFrame++;
    if (iconFrame >= icons[currentIcon].count) {  // burst over → back to calm frame 0
      iconFrame = 0;
      animating = false;
    }
    display->fillRect(ICON_X, ICON_Y, 16, 16, 0);  // erase old frame (drawIcon never erases)
    drawIcon(frameData(iconFrame), ICON_X, ICON_Y);
  }
}
void setIcon(int id) {
  if (id == currentIcon) return;  // ← question below
  currentIcon = id;
  iconFrame = 0;
  animating = false;
  redrawNow();
}
bool fetchWeather() {
  lastWeatherTry = millis();
  weatherFails++;  // set back to 0 only at the very end, when everything worked
  WiFiClientSecure client;
  client.setInsecure();  // encrypted, but no server identity check
  HTTPClient http;
  http.setTimeout(5000);  // TLS handshake is slower → a bit more time
  http.begin(client, WEATHER_URL);
  int code = http.GET();
  if (code != 200) {
    weatherStatus = "HTTP error " + String(code);
    http.end();
    return false;
  }
  String body = http.getString();
  http.end();

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, body);
  if (err) {
    weatherStatus = String("JSON error: ") + err.c_str();
    return false;
  }

  JsonObject cur = doc["current"];
  if (cur["temperature_2m"].isNull()) {  // never trust input
    weatherStatus = "Missing fields";
    return false;
  }
  weatherTemp = cur["temperature_2m"].as<float>();
  weatherCode = cur["weather_code"].as<int>();
  weatherIsDay = cur["is_day"].as<int>() == 1;

  JsonVariant mp = doc["daily"]["moon_phase"][0];  // array with one day → first item
  if (!mp.isNull()) moonPhase = mp.as<float>();    // missing moon is not fatal: keep temp

  JsonArray rt = doc["minutely_15"]["time"];           // missing rain is not fatal either
  JsonArray rp = doc["minutely_15"]["precipitation"];
  rainCount = 0;
  for (int i = 0; i < RAIN_SLOTS && i < (int)rt.size() && i < (int)rp.size(); i++) {
    if (rt[i].isNull() || rp[i].isNull()) break;  // a hole in the data → stop, keep what we have
    rainT[i] = rt[i].as<long>();
    rainMm[i] = rp[i].as<float>();
    rainCount++;
  }

  haveWeather = true;
  lastWeatherOk = millis();
  weatherFails = 0;
  weatherStatus = "OK";
  setIcon(iconForWeather(weatherCode, weatherIsDay));
  rainOnFetch();
  return true;
}
// phase 0..1 → drawer 0..7 (each phase sits in the middle of its 1/8 slice)
int moonPhaseIndex(float p) {
  return (int)(p * 8 + 0.5) % 8;  // % 8: 0.99 → 8 → back to 0 (new moon)
}

int iconForWeather(int code, bool isDay) {
  if (code == 0) {  // sun / moon
    if (isDay) return 0;
    if (moonPhase < 0) return 1;  // phase unknown → old moon
    return MOON_FIRST + moonPhaseIndex(moonPhase);
  }
  if (code <= 2) return isDay ? 2 : ICON_MOON_CLOUD;                       // partly / moon behind cloud
  if (code == 3) return 3;                                                 // cloud
  if (code == 45 || code == 48) return ICON_FOG;                           // fog
  if ((code >= 71 && code <= 77) || code == 85 || code == 86) return ICON_SNOW;  // snow
  if ((code >= 51 && code <= 67) || (code >= 80 && code <= 82)) return 4;  // rain
  if (code >= 95) return 5;                                                // storm
  return 3;                                                                // anything else
}

// ===== Rain: the next change =====
// Pure function: looks only at rainT/rainMm and "now". No drawing, no network.
RainChange nextRainChange(time_t now) {
  RainChange c = { false, false, 0 };
  int cur = -1;  // the slot we are inside right now
  for (int i = 0; i < rainCount; i++) {
    if (rainT[i] > now) { cur = i; break; }  // first slot that hasn't ended yet
  }
  if (cur < 0) return c;  // all slots are in the past (old data)
  bool rainingNow = rainMm[cur] >= RAIN_MM;
  for (int i = cur + 1; i < rainCount; i++) {
    bool r = rainMm[i] >= RAIN_MM;
    if (r != rainingNow) {
      c.found = true;
      c.toRain = r;
      c.at = rainT[i] - SLOT_SEC;  // the slot ENDS at rainT, so it begins 15 min earlier
      return c;
    }
  }
  return c;
}

// ===== Rain alert: when to pop =====
// A change counts only after 2 fetches in a row agree (hysteresis: one odd forecast won't pop).
// Then it pops twice, 5 min each: once when confirmed, once 20 min before (in Volt = "act now").
const long RAIN_POP_FOR = 300;    // each pop stays 5 minutes
const long RAIN_NEAR = 1200;      // the second pop: 20 min before the change
RainChange rainSeen = { false, false, 0 };   // what the LAST fetch said
RainChange rainSure = { false, false, 0 };   // confirmed by 2 fetches in a row
bool rainPop1Done = false, rainPop2Done = false;
time_t rainPopUntil = 0;   // 0 = no pop on screen
bool rainPopUrgent = false;

bool sameChange(RainChange a, RainChange b) {
  if (a.found != b.found) return false;
  if (!a.found) return true;                                // both "no change"
  return a.toRain == b.toRain && labs((long)(a.at - b.at)) <= SLOT_SEC;  // same kind, ±15 min
}

// Called after every successful fetch.
void rainOnFetch() {
  RainChange now = nextRainChange(time(nullptr));
  if (sameChange(now, rainSeen)) {
    bool isNew = now.found && !sameChange(now, rainSure);
    rainSure = now;
    if (isNew) rainPop1Done = rainPop2Done = false;  // a new change → both pops are owed again
  }
  rainSeen = now;
}

// Called every second: starts a pop when one is owed.
void updateRainPop() {
  time_t t = time(nullptr);
  if (rainPopUntil && t >= rainPopUntil) rainPopUntil = 0;  // 5 minutes are over
  if (!rainSure.found || !weatherFresh()) return;
  long left = (long)(rainSure.at - t);
  if (left <= 0) {                // the change happened → forget it, the next fetch finds the next one
    rainSure.found = false;
    rainPopUntil = 0;             // and take a pop that's still on screen off
    return;
  }
  if (!rainPop2Done && left <= RAIN_NEAR) {  // close → the urgent pop (also covers "found it late")
    rainPop1Done = rainPop2Done = true;
    rainPopUntil = t + RAIN_POP_FOR;
    rainPopUrgent = true;
  } else if (!rainPop1Done) {
    rainPop1Done = true;
    rainPopUntil = t + RAIN_POP_FOR;
    rainPopUrgent = false;
  }
}

bool weatherFresh() {
  return haveWeather && (millis() - lastWeatherOk < STALE_AFTER);
}

// "No internet" for the home screen: WiFi gone for 1 min, or 2 weather fetches in a row failed.
// Waiting a little on purpose: a 5-second WiFi blip shouldn't flash the cloud-X icon.
bool offline() {
  if (wifiLostAt && millis() - wifiLostAt > 60000) return true;
  return weatherFails >= 2;
}

// Called from loop(): remembers WHEN WiFi dropped (offline() needs "for how long").
void trackWifi() {
  bool up = WiFi.status() == WL_CONNECTED;
  if (up) wifiLostAt = 0;
  else if (!wifiLostAt) wifiLostAt = millis() | 1;  // | 1: never store 0, 0 means "up"
}
// ===== Calendar: next event from the brain (Mac mini) =====
const char* BRAIN_URL = BRAIN_HOST "/next";
const unsigned long EVENT_EVERY = 60000;    // ① ask once a minute (the clock counts minutes itself)
const unsigned long EVENT_STALE = 900000;   // 15 min of silence → hide the event
bool haveEvent = false;
bool eventFree = true;
String eventTitle = "";
time_t eventStart = 0;
unsigned long lastEventTry = 0, lastEventOk = 0;
String eventStatus = "never";

bool fetchEvent() {
  lastEventTry = millis();
  WiFiClient client;  // plain HTTP: the brain is on our own LAN
  HTTPClient http;
  http.setTimeout(2000);
  http.setConnectTimeout(2000);  // setTimeout = waiting for the answer; this = waiting to connect at all
  http.begin(client, BRAIN_URL);
  int code = http.GET();
  if (code != 200) {  // ② 200 = OK; the brain sends 502 when Google failed
    eventStatus = "HTTP error " + String(code);
    http.end();
    return false;
  }
  String body = http.getString();
  http.end();

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, body);
  if (err) {
    eventStatus = String("JSON error: ") + err.c_str();
    return false;
  }
  if (doc["free"].isNull()) {  // never trust input
    eventStatus = "Missing fields";
    return false;
  }
  eventFree = doc["free"].as<bool>();
  eventTitle = doc["title"] | "";
  eventStart = doc["start"] | 0;  // ③ 0 = "no time" (1970), easy to spot in /event
  haveEvent = true;
  lastEventOk = millis();
  eventStatus = "OK";
  return true;
}

bool eventFresh() {
  return haveEvent && (millis() - lastEventOk < EVENT_STALE);
}

void handleEvent() {  // debug, like /weather
  long mins = (long)(eventStart - time(nullptr)) / 60;
  String s = "status: " + eventStatus + "\nfree: " + String(eventFree) +
             "\ntitle: " + eventTitle + "\nin min: " + String(mins) +
             "\nfresh: " + String(eventFresh());
  server.send(200, "text/plain", s);
}

// ===== Time budget: one counter = stopwatch OR timer =====
// The time is MEASURED, not counted: accMs (time banked before the last pause) + time since runSince.
// So it never drifts, and it keeps going while another screen is drawn (loop() calls budgetUpdate() always).
const unsigned long STEP_MS = 5UL * 60000;  // ±5 min per key press
const unsigned long MAX_TARGET = 12 * STEP_MS;  // 60 min; one more +5 wraps to 00:00
const unsigned long GRAB_IDLE_MS = 5000;  // grabbed (editing) with no key for 5 s → let go, value kept

BudgetState budgetState = B_IDLE;
bool grabbed = false;            // Volt "grabbed" the value: left/right now change it instead of the screen
unsigned long lastEditAt = 0;
unsigned long targetMs = 0;      // 0 = stopwatch, >0 = timer
bool isTimer = false;            // fixed at start: was there a target?
unsigned long accMs = 0, runSince = 0;
unsigned long doneSince = 0;
bool budgetDirty = true;         // something changed → the budget screen redraws

unsigned long budgetElapsed() {
  return accMs + (budgetState == B_RUN ? millis() - runSince : 0);
}

// The number on the panel, in seconds.
long budgetShownSec() {
  if (budgetState == B_IDLE) return targetMs / 1000;
  if (budgetState == B_DONE) return isTimer ? 0 : MAX_TARGET / 1000;  // timer ends at 00:00, stopwatch at 60:00
  if (!isTimer) return min(budgetElapsed(), MAX_TARGET) / 1000;
  unsigned long e = budgetElapsed();
  if (e >= targetMs) return 0;
  return (targetMs - e + 999) / 1000;  // round UP, like the calendar: 0.3 s left shows 00:01, never an early 00:00
}

bool budgetActive() { return budgetState == B_RUN || budgetState == B_PAUSE; }  // the MTCA igniter skips while true

void budgetReset() {
  budgetState = B_IDLE;
  grabbed = false;
  targetMs = 0;
  accMs = 0;
  budgetDirty = true;
}

void budgetStart() {
  isTimer = targetMs > 0;
  accMs = 0;
  runSince = millis();
  budgetState = B_RUN;
  grabbed = false;
  budgetDirty = true;
}

void budgetPause() {
  accMs += millis() - runSince;  // bank what ran so far
  budgetState = B_PAUSE;
  budgetDirty = true;
}

void budgetResume() {
  runSince = millis();
  budgetState = B_RUN;
  budgetDirty = true;
}

void budgetStep(int dir) {  // dir = -1 or +1; circular: 00:00 -5 → 60:00, 60:00 +5 → 00:00
  long t = (long)targetMs + dir * (long)STEP_MS;
  if (t < 0) t = MAX_TARGET;
  if (t > (long)MAX_TARGET) t = 0;
  targetMs = t;
  lastEditAt = millis();
  budgetDirty = true;
}

void budgetVolt() {  // short Volt on the budget screen
  switch (budgetState) {
    case B_IDLE:
      if (!grabbed) { grabbed = true; lastEditAt = millis(); budgetDirty = true; }  // grab: edit mode
      else budgetStart();  // 00:00 → stopwatch, a target → timer
      break;
    case B_RUN: budgetPause(); break;
    case B_PAUSE: budgetResume(); break;
    default: break;
  }
}

// Called from loop() on every pass, whatever screen is shown.
void budgetUpdate() {
  if (grabbed && millis() - lastEditAt > GRAB_IDLE_MS) { grabbed = false; budgetDirty = true; }  // let go
  unsigned long limit = isTimer ? targetMs : MAX_TARGET;  // the stopwatch also stops at 60 min (same done animation)
  if (budgetState == B_RUN && budgetElapsed() >= limit) {
    budgetState = B_DONE;  // the done animation takes over the panel (see loop)
    doneSince = millis();
    grabbed = false;
  }
}

// ===== Time budget: drawing =====
// 7x7 "reset" arrow (1 bit per pixel, row by row) for the hint over the right key
const uint8_t RESET_ICON[7] = { 0x3A, 0x46, 0x8E, 0x80, 0x82, 0x44, 0x38 };

void drawPauseBars(int x, int y, uint16_t c) {  // "||"
  display->fillRect(x, y, 2, 7, c);
  display->fillRect(x + 4, y, 2, 7, c);
}

void drawPlay(int x, int y, uint16_t c) {  // "►", 7 px high
  display->fillTriangle(x, y, x, y + 6, x + 5, y + 3, c);
}

void drawMMSS(long sec, bool colon, uint16_t c) {
  char t[12];
  snprintf(t, sizeof(t), colon ? "%02ld:%02ld" : "%02ld %02ld", sec / 60, sec % 60);
  display->setTextSize(2);
  display->setTextColor(c);
  display->setCursor(2, 24);
  display->print(t);
}

// Bottom hint bar: what each key does NOW. Left key x≈1, Volt in the middle, right key x≈58.
const int HINT_Y = 56;
void drawHints() {
  uint16_t dim = colorDim(), volt = colorAlert();
  display->setTextSize(1);
  if (grabbed) {  // editing: -5  ►  +5
    display->setTextColor(colorMain());
    display->setCursor(1, HINT_Y);
    display->print("-5");
    display->setCursor(52, HINT_Y);
    display->print("+5");
    drawPlay(30, HINT_Y, volt);
    return;
  }
  display->setTextColor(dim);  // left/right = change screen (dim: always true, so quiet)
  display->setCursor(1, HINT_Y);
  display->print("<");
  if (budgetState == B_PAUSE) {
    display->drawBitmap(56, HINT_Y, RESET_ICON, 7, 7, colorMain());  // long right = reset
  } else {
    display->setCursor(58, HINT_Y);
    display->print(">");
  }
  if (budgetState == B_RUN) drawPauseBars(29, HINT_Y, volt);
  else if (budgetState == B_PAUSE) drawPlay(30, HINT_Y, volt);
  else {  // idle: Volt = grab
    display->setTextColor(volt);
    display->setCursor(24, HINT_Y);
    display->print("SET");
  }
}

void budgetDraw() {
  display->clearScreen();
  drawSmallClock();  // top status bar: the real time, dim
  bool colon = true;
  if (budgetState == B_RUN) colon = budgetElapsed() % 1000 < 500;  // running: blinks; paused: frozen
  uint16_t c = grabbed ? colorAlert() : colorMain();            // Volt while you hold the value
  drawMMSS(budgetShownSec(), colon, c);
  drawHints();
}

void budgetEnter() {
  budgetDirty = true;
}

// Redraw only when something you can see changed: the number, the colon, the state, or the clock minute.
void budgetTick() {
  static long lastKey = -1;
  struct tm now;
  int minute = getLocalTime(&now, 0) ? now.tm_min : -1;
  bool colon = budgetState == B_RUN ? budgetElapsed() % 1000 < 500 : true;
  long key = budgetShownSec() * 4 + colon * 2 + nightMode + minute * 1000000L;  // nightMode: switching night redraws in the new colours
  if (!budgetDirty && key == lastKey) return;
  budgetDirty = false;
  lastKey = key;
  budgetDraw();
}

// Timer hit 0 (or stopwatch hit 60:00): pops over ANY screen until a key is pressed. Volt "00:00" pulsing + a frame.
void drawBudgetDone() {
  static unsigned long last = 0;
  if (millis() - last < 250) return;
  last = millis();
  bool on = ((millis() - doneSince) / 500) % 2 == 0;
  display->clearScreen();
  drawSmallClock();
  if (on) {
    display->drawRect(0, 10, 64, 44, colorAlert());
    drawMMSS(budgetShownSec(), true, colorAlert());
  } else {
    drawMMSS(budgetShownSec(), true, colorDim());
  }
}

void handleBudget() {  // debug, like /weather
  const char* names[] = { "idle", "run", "pause", "done" };
  long s = budgetShownSec();
  char t[12];
  snprintf(t, sizeof(t), "%02ld:%02ld", s / 60, s % 60);
  String out = String("state: ") + names[budgetState] + "\ngrabbed: " + String(grabbed) +
               "\nmode: " + (budgetState == B_IDLE ? (targetMs ? "timer" : "stopwatch") : (isTimer ? "timer" : "stopwatch")) +
               "\nshown: " + t + "\nactive: " + String(budgetActive());
  server.send(200, "text/plain", out);
}

void drawDate(struct tm& now) {
  char dateText[11];
  strftime(dateText, sizeof(dateText), "%a %d %b", &now);                        // "Sat 05 Dec"
  for (int i = 0; dateText[i] != '\0'; i++) dateText[i] = toupper(dateText[i]);  // → "SAT 05 DEC"
  display->setTextSize(1);
  display->setTextColor(colorDim());
  display->setCursor(2, 4);
  display->print(dateText);
}

// ===== Calendar on the home screen: the top row =====
// Date most of the time. Every alert is momentary: 1 minute at T-2h, T-1h and T-10, then back to the date.
const long NOTICE_AT[] = { 7200, 3600, 600 };  // T-2h, T-1h, T-10 (seconds before start)
const long NOTICE_FOR = 60;                    // each notice stays 1 minute
const long URGENT_LAST = 600;                  // the T-10 pop is drawn in Volt ("time to move")
const int TITLE_MAX = 7;                  // chars that fit next to the icon: (64 - 22) / 6

EventPhase eventPhase() {
  if (!eventFresh() || eventFree) return EV_NONE;
  long left = (long)(eventStart - time(nullptr));  // seconds until start
  if (left <= 0) return EV_NONE;                   // started -> we only show the NEXT one
  for (long at : NOTICE_AT)
    if (left <= at && left > at - NOTICE_FOR)  // inside the 1-minute window
      return at == URGENT_LAST ? EV_URGENT : EV_NOTICE;
  return EV_NONE;
}

// ===== Title scroll: once, when an alert appears =====
const int TITLE_X = 22, TITLE_Y = 4, TITLE_W = 64 - TITLE_X;  // 42 px box next to the icon
const unsigned long TITLE_STEP_MS = 40;                        // a bit calmer than the message (30)
GFXcanvas1 titleCanvas(TITLE_W, 8);  // 1-bit board: text outside it is cut off (clipping)
bool titleScrolling = false;
int titleX = 0;
unsigned long lastTitleStep = 0;
EventPhase lastPhase = EV_NONE;

void startTitleScrollIfNew(EventPhase ph) {
  if (ph != EV_NONE && ph != lastPhase && eventTitle.length() > TITLE_MAX) {  // more than fits
    titleScrolling = true;
    titleX = TITLE_W;  // start just outside the right edge
  }
  lastPhase = ph;
}

void updateTitleScroll() {
  if (!titleScrolling || millis() - lastTitleStep < TITLE_STEP_MS) return;
  lastTitleStep = millis();
  titleCanvas.fillScreen(0);
  titleCanvas.setTextWrap(false);  // true would push the rest of a long title to the next line (outside the board)
  titleCanvas.setCursor(titleX, 0);
  titleCanvas.print(eventTitle);
  uint16_t c = eventPhase() == EV_URGENT ? colorAlert() : colorMain();
  display->drawBitmap(TITLE_X, TITLE_Y, titleCanvas.getBuffer(), TITLE_W, 8, c, 0);  // bg 0 erases the old frame
  titleX--;
  if (titleX < -(int)(eventTitle.length() * 6)) {  // 6 px per char (5 + 1 space)
    titleScrolling = false;
    redrawNow();  // next tick draws the static 7 chars
  }
}

// Home top row while the counter runs: hourglass + "12:34" + TIMER/FOCUS (or PAUSED).
void drawBudgetRow() {
  drawIcon(&hourglass_data[0][0], 2, 3);
  long sec = budgetShownSec();
  char t[12];
  snprintf(t, sizeof(t), "%02ld:%02ld", sec / 60, sec % 60);
  display->setTextSize(1);
  display->setTextColor(colorMain());
  display->setCursor(TITLE_X, TITLE_Y);
  display->print(t);
  display->setTextColor(colorDim());
  display->setCursor(TITLE_X, 13);
  display->print(budgetState == B_PAUSE ? "PAUSED" : (isTimer ? "TIMER" : "FOCUS"));
}

void drawTopRow(struct tm& now) {
  EventPhase ph = eventPhase();
  startTitleScrollIfNew(ph);
  if (ph == EV_NONE) {
    if (budgetActive()) drawBudgetRow();  // a running/paused counter replaces the date
    else drawDate(now);
    return;
  }
  drawIcon(&calendar_data[0][0], 2, 3);  // icon never changes colour
  long mins = (long)(eventStart - time(nullptr) + 59) / 60;  // round UP: 30 s left -> "1M", never "0M"
  display->setTextSize(1);
  display->setTextColor(ph == EV_URGENT ? colorAlert() : colorMain());
  if (!titleScrolling) {
    display->setCursor(TITLE_X, TITLE_Y);
    display->print(eventTitle.substring(0, TITLE_MAX));
  }
  display->setCursor(TITLE_X, 13);
  display->print("IN " + String(mins) + "M");
}

// During a pop the icon stays (and keeps animating); only the temperature is swapped for 2 lines,
// same layout as the calendar alert in the top row: "RAIN" / "IN 30M", or "RAIN AT" / "19:30".
void drawRainPop() {
  drawIcon(frameData(iconFrame), ICON_X, ICON_Y);
  long mins = (long)(rainSure.at - time(nullptr) + 59) / 60;  // round UP, like the calendar
  const char* kind = rainSure.toRain ? "RAIN" : "DRY";
  display->setTextSize(1);
  display->setTextColor(rainPopUrgent ? colorAlert() : colorMain());
  display->setCursor(22, 46);
  if (mins < 60) {
    display->print(kind);
    display->setCursor(22, 55);
    display->print("IN " + String(mins) + "M");
  } else {
    display->print(String(kind) + " AT");
    struct tm t;
    localtime_r(&rainSure.at, &t);
    char hhmm[6];
    snprintf(hhmm, sizeof(hhmm), "%02d:%02d", t.tm_hour, t.tm_min);
    display->setCursor(22, 55);
    display->print(hhmm);
  }
}

void drawWeather() {
  bool good = weatherFresh() && !offline();  // no internet = don't show calm weather we can't trust
  if (rainPopUntil && good) {
    drawRainPop();
    return;
  }
  if (spotifyOnHome()) {  // bottom zone: rain alert > Spotify > weather
    drawSpotifyRow();
    return;
  }
  display->setTextSize(2);
  display->setTextColor(colorMain());
  display->setCursor(22, 45);
  if (good) {
    drawIcon(frameData(iconFrame), ICON_X, ICON_Y);
    display->print((int)lround(weatherTemp));
  } else {
    drawIcon(icons[ICON_NO_NET].frames, ICON_X, ICON_Y);  // no internet / stale weather: dim cloud + amber X (static)
    display->print("--");
  }
  display->write(248);  // ° sign
}

// ===== Spotify: what's playing, from the brain (Mac mini) =====
// The brain talks to Spotify (tokens stay on the Mac); the clock only asks "what's playing?" every 5 s.
// Home, bottom zone: rain alert > Spotify > weather. Own screen: song, album, progress bar, Volt = pause/play.
const char* SPOTIFY_URL = BRAIN_HOST "/spotify";
const char* SPOTIFY_TOGGLE_URL = BRAIN_HOST "/spotify/toggle";
const unsigned long SPOTIFY_EVERY = 5000;   // a new song shows within 5 s
const unsigned long SPOTIFY_RETRY = 30000;  // brain down → ask less often: every failed try freezes the panel up to 2 s
const unsigned long SPOTIFY_STALE = 20000;  // no answer for 20 s → act as if nothing plays (weather comes back)
bool haveSpotify = false;
bool spPlaying = false;
String spId = "", spTitle = "", spAlbum = "";  // spTitle "" = nothing at all
unsigned long spProgress = 0, spDuration = 0;  // ms; spProgress was true at millis() == spProgressAt
unsigned long spProgressAt = 0;
unsigned long lastSpotifyTry = 0, lastSpotifyOk = 0;
bool spotifyFailed = false;
bool spotifyTogglePending = false;  // Volt was pressed; loop() sends it (never inside the key handler)
bool spotifyDirty = true;           // something you can see changed → the Spotify screen redraws
bool homeSongNew = false, screenSongNew = false;  // a new song → its title may scroll once
String spotifyStatus = "never";

bool fetchSpotify() {
  lastSpotifyTry = millis();
  WiFiClient client;  // plain HTTP: the brain is on our own LAN
  HTTPClient http;
  http.setTimeout(2000);
  http.setConnectTimeout(2000);
  http.begin(client, SPOTIFY_URL);
  int code = http.GET();
  if (code != 200) {  // the brain sends 502 when Spotify failed (or before spotify_auth.py ran)
    spotifyStatus = "HTTP error " + String(code);
    http.end();
    spotifyFailed = true;
    return false;
  }
  String body = http.getString();
  http.end();

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, body);
  if (err || doc["playing"].isNull()) {  // never trust input
    spotifyStatus = err ? String("JSON error: ") + err.c_str() : String("Missing fields");
    spotifyFailed = true;
    return false;
  }
  bool playing = doc["playing"].as<bool>();
  String id = doc["id"] | "";
  if (id != spId) {
    homeSongNew = screenSongNew = true;
    spotifyDirty = true;
  }
  if (playing != spPlaying || !spotifyFresh()) spotifyDirty = true;
  spPlaying = playing;
  spId = id;
  spTitle = doc["title"] | "";
  spAlbum = doc["album"] | "";
  spDuration = doc["duration_ms"] | 0;
  spProgress = (unsigned long)(doc["progress_ms"] | 0) + (unsigned long)(doc["age_ms"] | 0);  // age: how old the brain's answer was
  spProgressAt = millis();
  haveSpotify = true;
  lastSpotifyOk = millis();
  spotifyFailed = false;
  spotifyStatus = "OK";
  return true;
}

bool spotifyFresh() {
  return haveSpotify && (millis() - lastSpotifyOk < SPOTIFY_STALE);
}

// The clock counts between answers, so the bar moves every second without asking the brain every second.
unsigned long spotifyProgressMs() {
  unsigned long p = spProgress + (spPlaying ? millis() - spProgressAt : 0);
  return spDuration ? min(p, spDuration) : p;
}

bool spotifyOnHome() {  // a song is playing right now → it takes the bottom zone from the weather
  return spotifyFresh() && spPlaying && spTitle.length() > 0;
}

bool spotifyRowShown() {  // what the home bottom zone shows right now: Spotify (a rain pop wins over it)
  return spotifyOnHome() && !rainPopUntil;
}

// Short Volt on the Spotify screen. The screen flips right away (feels instant);
// the real answer from the brain ~1 s later corrects it if the phone was asleep ("no device").
void spotifyVolt() {
  if (!spotifyFresh() || spTitle.length() == 0) return;  // nothing to pause or play
  spProgress = spotifyProgressMs();  // freeze the bar where it is now
  spProgressAt = millis();
  spPlaying = !spPlaying;
  spotifyDirty = true;
  spotifyTogglePending = true;
}

void sendSpotifyToggle() {
  spotifyTogglePending = false;
  WiFiClient client;
  HTTPClient http;
  http.setTimeout(3000);  // the brain asks Spotify twice (state + command): a bit more time
  http.setConnectTimeout(2000);
  http.begin(client, SPOTIFY_TOGGLE_URL);
  int code = http.POST("");
  String body = code > 0 ? http.getString() : "";
  http.end();
  spotifyStatus = "toggle: HTTP " + String(code) + " " + body;
  lastSpotifyTry = millis() - SPOTIFY_EVERY + 1000;  // ask for the real state in ~1 s
}

// A one-time scroll of a long title inside a box (the calendar title does the same in the top row).
struct Scroller {
  GFXcanvas1 canvas;  // 1-bit board: text outside it is cut off
  int x, y, w;
  String text;
  bool on = false;
  int pos = 0;
  unsigned long last = 0;
  Scroller(int x_, int y_, int w_) : canvas(w_, 8), x(x_), y(y_), w(w_) { canvas.setTextWrap(false); }
  void start(const String& t) {
    text = t;
    on = true;
    pos = w;  // start just outside the right edge
    last = 0;
  }
  void step(uint16_t color) {
    if (!on || millis() - last < TITLE_STEP_MS) return;
    last = millis();
    canvas.fillScreen(0);
    canvas.setCursor(pos, 0);
    canvas.print(text);
    display->drawBitmap(x, y, canvas.getBuffer(), w, 8, color, 0);  // bg 0 erases the old frame
    pos--;
    if (pos < -(int)(text.length() * 6)) on = false;  // done → the next redraw prints it static (cut)
  }
};

// --- Home, bottom zone: Spotify icon + song (cut to 7 chars, scrolls once when the song changes) + "PLAYING"
const int SONG_X = 22, SONG_Y = 46, SONG_MAX = 7;
Scroller homeSong(SONG_X, SONG_Y, 64 - SONG_X);

void drawSpotifyRow() {
  drawIcon(&spotify_data[0][0], ICON_X, ICON_Y);
  if (homeSongNew) {
    homeSongNew = false;
    if (spTitle.length() > SONG_MAX) homeSong.start(spTitle);
  }
  display->setTextSize(1);
  display->setTextColor(colorMain());
  if (homeSong.on) {
    homeSong.last = 0;  // the clock just wiped the panel → draw the scroll frame again right away
  } else {
    display->setCursor(SONG_X, SONG_Y);
    display->print(spTitle.substring(0, SONG_MAX));
  }
  display->setTextColor(colorDim());
  display->setCursor(SONG_X, 55);
  display->print("PLAYING");
}

void updateHomeSongScroll() {  // called from clockTick
  if (!spotifyRowShown()) {  // the row isn't Spotify any more → stop scrolling over it
    homeSong.on = false;
    return;
  }
  homeSong.step(colorMain());
}

// --- The Spotify screen
// y:  1 clock | 11 icon | 30 song | 40 album | 50 progress bar | 56 hints
const int SP_TEXT_X = 2, SP_TEXT_W = 60, SP_MAX = 10;  // 10 chars × 6 px = 60
const int SP_BAR_Y = 50;
Scroller screenSong(SP_TEXT_X, 30, SP_TEXT_W);

void spotifyDraw() {
  display->clearScreen();
  drawSmallClock();
  drawIcon(&spotify_data[0][0], 24, 11);
  display->setTextSize(1);

  // hints: < and > = switch screens (dim, always true); Volt = pause / play
  display->setTextColor(colorDim());
  display->setCursor(1, HINT_Y);
  display->print("<");
  display->setCursor(58, HINT_Y);
  display->print(">");

  if (!spotifyFresh() || spTitle.length() == 0) {  // brain down, or nothing at all on Spotify
    display->setCursor(SP_TEXT_X, 30);
    display->print(spotifyFresh() ? "NOTHING" : "NO BRAIN");
    return;
  }

  if (screenSong.on) {
    screenSong.last = 0;  // redraw the scroll frame right away
  } else {
    display->setTextColor(colorMain());
    display->setCursor(SP_TEXT_X, 30);
    display->print(spTitle.substring(0, SP_MAX));
  }
  display->setTextColor(colorDim());
  display->setCursor(SP_TEXT_X, 40);
  display->print(spAlbum.substring(0, SP_MAX));

  display->fillRect(SP_TEXT_X, SP_BAR_Y, SP_TEXT_W, 2, colorDim());  // the whole song
  int done = spDuration ? (long)spotifyProgressMs() * SP_TEXT_W / (long)spDuration : 0;
  display->fillRect(SP_TEXT_X, SP_BAR_Y, done, 2, colorMain());      // the part already played

  uint16_t volt = colorAlert();
  if (spPlaying) drawPauseBars(29, HINT_Y, volt);  // Volt now = pause
  else drawPlay(30, HINT_Y, volt);                 // Volt now = play
}

void spotifyEnter() {
  spotifyDirty = true;
  screenSongNew = true;  // entering the screen: a long title scrolls once
}

// Redraw only when something you can see changed: bar pixel, play/pause, song, freshness, clock minute, night.
void spotifyTick() {
  static long lastKey = -1;
  if (screenSongNew && spotifyFresh()) {
    screenSongNew = false;
    if (spTitle.length() > SP_MAX) screenSong.start(spTitle);
    spotifyDirty = true;
  }
  struct tm now;
  int minute = getLocalTime(&now, 0) ? now.tm_min : -1;
  int px = spDuration ? (long)spotifyProgressMs() * SP_TEXT_W / (long)spDuration : 0;
  long key = px + spPlaying * 100 + spotifyFresh() * 200 + nightMode * 400 + minute * 1000L;
  if (spotifyDirty || key != lastKey) {
    spotifyDirty = false;
    lastKey = key;
    spotifyDraw();
  }
  if (spotifyFresh() && spTitle.length() > 0) screenSong.step(colorMain());
}

void handleSpotify() {  // debug, like /event
  long p = spotifyProgressMs() / 1000, d = spDuration / 1000;
  char t[24];
  snprintf(t, sizeof(t), "%ld:%02ld / %ld:%02ld", p / 60, p % 60, d / 60, d % 60);
  String s = "status: " + spotifyStatus + "\nplaying: " + String(spPlaying) + "\ntitle: " + spTitle +
             "\nalbum: " + spAlbum + "\nprogress: " + t + "\nfresh: " + String(spotifyFresh()) +
             "\non home: " + String(spotifyOnHome());
  server.send(200, "text/plain", s);
}

// ===== Web endpoints =====
void handleRoot() {
  server.send(200, "text/html", PAGE);
}

void handleState() {
  String json = "{";
  json += "\"brightness\":" + String(brightness) + ",";

  json += "\"night\":" + String(nightMode ? "true" : "false") + ",";
  json += "\"anim\":" + String(animationsOn ? "true" : "false");
  json += "}";
  server.send(200, "application/json", json);
}

void handleNotify() {
  if (!server.hasArg("text") || server.arg("text") == "") {
    server.send(400, "text/plain", "Missing text");
    return;
  }
  message = server.arg("text");
  showingMessage = true;
  scrollX = PANEL_WIDTH;
  messageLoops = 0;
  server.send(200, "text/plain", "Message sent");
}

void handleBrightness() {
  if (!server.hasArg("value")) {
    server.send(400, "text/plain", "Missing value");
    return;
  }
  int value = server.arg("value").toInt();
  brightness = constrain(value, 1, 255);
  applyBrightness();
  saveSettings();
  server.send(200, "text/plain", "Brightness: " + String(brightness));
}


void handleAnimations() {
  animationsOn = (server.arg("on") == "1");
  if (!animationsOn) {  // turned off → stop right now
    animating = false;
    iconFrame = 0;  // back to the calm frame
    redrawNow();    // draw it immediately
  }
  saveSettings();
  server.send(200, "text/plain", animationsOn ? "Animations ON" : "Animations OFF");
}

// Web switch = a manual override: it holds until the schedule changes by itself (22:00 or 07:00).
void handleNight() {
  bool want = (server.arg("on") == "1");
  nightOverride = (want != lastScheduleNight);  // same as the schedule → no override needed
  setNight(want);
  server.send(200, "text/plain", nightMode ? "Night ON" : "Night OFF");
}

void setNight(bool on) {
  if (on == nightMode) return;
  nightMode = on;
  applyBrightness();
  redrawNow();          // home redraws in the new colours
  budgetDirty = true;   // ...and so does the time budget screen
}

bool scheduleNight(struct tm& now) {  // the window crosses midnight: 22..23 OR 0..6
  return now.tm_hour >= NIGHT_FROM_HOUR || now.tm_hour < NIGHT_TO_HOUR;
}

// Called from loop() once a second. No real time → keep whatever we have (never guess).
void updateNight() {
  static unsigned long lastCheck = 0;
  static bool first = true;
  if (millis() - lastCheck < 1000) return;
  lastCheck = millis();
  struct tm now;
  if (!getLocalTime(&now, 0)) return;
  bool sched = scheduleNight(now);
  if (first || sched != lastScheduleNight) nightOverride = false;  // 22:00 / 07:00 → the schedule takes back over
  first = false;
  lastScheduleNight = sched;
  setNight(nightOverride ? !sched : sched);
}

void handleIcon() {
  if (!server.hasArg("id")) {
    server.send(400, "text/plain", "Missing id");
    return;
  }
  int id = server.arg("id").toInt();
  if (id < 0 || id >= ICON_COUNT) {
    server.send(400, "text/plain", "No such icon");
    return;
  }
  setIcon(id);
  server.send(200, "text/plain", String("Icon: ") + icons[id].name);
}

void handleWeather() {
  String s = "status: " + weatherStatus + "\n";
  s += "temp: " + String(weatherTemp, 1) + "\n";
  s += "code: " + String(weatherCode) + "\n";
  s += "is_day: " + String(weatherIsDay ? 1 : 0) + "\n";
  s += "moon: " + String(moonPhase, 3);
  if (moonPhase >= 0) s += " -> " + String(icons[MOON_FIRST + moonPhaseIndex(moonPhase)].name);
  s += "\n";
  s += "last ok: " + (haveWeather ? String((millis() - lastWeatherOk) / 1000) + " s ago" : String("never")) + "\n";
  s += "rain slots: " + String(rainCount) + "\n";
  for (int i = 0; i < rainCount; i++) {
    struct tm t;
    localtime_r(&rainT[i], &t);  // epoch → Israel clock time
    char line[24];
    snprintf(line, sizeof(line), "  %02d:%02d  %.1fmm\n", t.tm_hour, t.tm_min, rainMm[i]);
    s += line;
  }
  time_t now = time(nullptr);
  RainChange c = nextRainChange(now);
  if (!c.found) {
    s += "next: no change in 2h\n";
  } else {
    struct tm t;
    localtime_r(&c.at, &t);
    long mins = (c.at - now) / 60;
    if (mins < 0) mins = 0;
    char line[48];
    snprintf(line, sizeof(line), "next: %s at %02d:%02d (in %ld')\n",
             c.toRain ? "RAIN" : "DRY", t.tm_hour, t.tm_min, mins);
    s += line;
  }
  s += "sure: " + String(rainSure.found ? (rainSure.toRain ? "RAIN" : "DRY") : "none");
  s += "  pops: " + String(rainPop1Done ? "1" : "-") + String(rainPop2Done ? "2" : "-");
  s += rainPopUntil ? "  ON SCREEN\n" : "\n";
  server.send(200, "text/plain", s);
}

// TEST ONLY: /rainfake?i=3&mm=0.5 → pretend slot 3 has rain. The next real fetch overwrites it.
void handleRainFake() {
  int i = server.arg("i").toInt();
  if (i < 0 || i >= rainCount) {
    server.send(400, "text/plain", "No such slot");
    return;
  }
  rainMm[i] = server.arg("mm").toFloat();
  rainOnFetch();  // pretend 2 fetches in a row saw it (skips the 30 min wait of the hysteresis)
  rainOnFetch();
  server.send(200, "text/plain", "slot " + String(i) + " = " + String(rainMm[i], 1) + "mm");
}

// ===== OTA =====
void setupOTA() {
  ArduinoOTA.setHostname("pixelclock");
  ArduinoOTA.setPassword(OTA_PASS);
  ArduinoOTA.onStart([]() {
    showText("UPD", display->color565(255, 160, 0));
  });
  ArduinoOTA.onProgress([](unsigned int done, unsigned int total) {
    int width = (done * 60) / total;
    display->fillRect(2, 50, width, 4, display->color565(255, 160, 0));
  });
  ArduinoOTA.onError([](ota_error_t error) {
    showText("ERR", display->color565(255, 0, 0));
  });
  ArduinoOTA.begin();
}

// ===== Settings (NVS) =====
void loadSettings() {
  prefs.begin("clock", true);  // open the "clock" drawer, read-only // if nothing saved yet → 3
  brightness = prefs.getInt("bright", 40);
  animationsOn = prefs.getBool("anim", true);
  prefs.end();

  // Never trust stored data blindly
  brightness = constrain(brightness, 1, 255);
}

void saveSettings() {
  prefs.begin("clock", false);  // open for writing
  prefs.putInt("bright", brightness);
  prefs.putBool("anim", animationsOn);
  prefs.end();
}

// ===== Setup =====
bool wifiReady() { return WiFi.status() == WL_CONNECTED; }
bool timeReady() {
  struct tm now;
  return getLocalTime(&now, 0);  // 0 = don't wait, just check
}

void startNetwork() {
  setupOTA();
  configTzTime(TZ_ISRAEL, "pool.ntp.org");
  server.begin();
  fetchWeather();
  fetchEvent();  // first event right at boot, not after a minute
  fetchSpotify();
  netStarted = true;
}
void setup() {
  loadSettings();
  Serial.begin(115200);

  HUB75_I2S_CFG config(PANEL_WIDTH, PANEL_HEIGHT, 1, pins);
  display = new MatrixPanel_I2S_DMA(config);
  display->begin();
  applyBrightness();
  display->setTextWrap(false);
  display->cp437(true);

  bootTick();  // first frame right away

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  bootWait(wifiReady);  // logo keeps moving while we connect

  server.on("/", handleRoot);
  server.on("/state", handleState);
  server.on("/notify", handleNotify);
  server.on("/brightness", handleBrightness);
  server.on("/night", handleNight);
  server.on("/anim", handleAnimations);
  server.on("/icon", handleIcon);
  server.on("/weather", handleWeather);
  server.on("/rainfake", handleRainFake);
  server.on("/event", handleEvent);
  server.on("/spotify", handleSpotify);
  server.on("/key", handleKey);
  server.on("/budget", handleBudget);
  server.on("/ignite", handleIgnite);
  server.on("/restart", HTTP_POST, handleRestart);  // POST only: a link/preview can't restart it by accident

  setupKeys();

  if (WiFi.status() == WL_CONNECTED) {
    startNetwork();
    bootWait(timeReady);  // NTP answers in the background; keep the logo until we have real time
  }
  // otherwise: loop() will connect later; the clock shows "--:--" meanwhile
  redrawNow();  // clear the logo, the first clock tick draws everything
}

// ===== Screens =====
void clockTick() {
  struct tm now;
  bool haveTime = getLocalTime(&now, 0);  // ← 0 = never wait
  int sec = haveTime ? now.tm_sec : (millis() / 1000) % 60;
  if (sec != lastSecond) {
    lastSecond = sec;
    if (haveTime) {
      char clockText[6];
      if (now.tm_sec % 2 == 0) strftime(clockText, sizeof(clockText), "%H:%M", &now);
      else strftime(clockText, sizeof(clockText), "%H %M", &now);
      showText(clockText, colorMain());
      drawTopRow(now);
    } else {
      showText("--:--", colorDim());  // no time yet (option A)
    }
    updateRainPop();
    drawWeather();  // shows "--°" by itself when stale
  }
  updateIconAnimation();
  updateTitleScroll();
  updateHomeSongScroll();
}

void clockEnter() {
  redrawNow();  // on entering the screen: full redraw on the next tick
}

struct Screen {
  const char* name;
  void (*enter)();   // pointer to a function: takes nothing, returns nothing
  void (*tick)();
  unsigned long ms;  // idle time until we return home (clock); 0 = stay until the user switches
};

Screen screens[] = {
  { "clock", clockEnter, clockTick, 0 },     // home: never times out
  { "budget", budgetEnter, budgetTick, 0 },  // time budget: stays until you leave (ms = 0)
  { "spotify", spotifyEnter, spotifyTick, 0 },  // stays until you leave (ring: home → budget → Spotify → home)
};
const int SCREEN_COUNT = sizeof(screens) / sizeof(screens[0]);
int currentScreen = 0;
unsigned long screenStart = 0;

const int HOME_SCREEN = 0;    // the clock
const int BUDGET_SCREEN = 1;  // time budget
const int SPOTIFY_SCREEN = 2;

// the ONE place that changes screen (like setIcon for icons)
void showScreen(int i) {
  currentScreen = i;
  screenStart = millis();  // fresh idle time
  screens[currentScreen].enter();
}

void nextScreen() {
  showScreen((currentScreen + 1) % SCREEN_COUNT);  // after the last screen → back to 0
}

void endMessage() {
  showingMessage = false;
  showScreen(currentScreen);  // redraw the screen we were on, with fresh idle time
}

// ===== MTCA passion igniter =====
// Once a day, at the start of the afternoon work slot, the MTCA logo takes the whole panel
// for ~10 s: a nudge to get up and build instead of scrolling. The ONE time the clock
// grabs attention on its own (principle 4's single exception). Any key closes it early.
const int IGNITE_HOUR = 14, IGNITE_MIN = 30;
int igniteHour = IGNITE_HOUR, igniteMin = IGNITE_MIN;  // /ignite?in=N moves these for a test (back to 14:30 on restart)
const bool IGNITE_DAYS[7] = { true, true, false, true, true, false, false };  // tm_wday: Sun Mon Tue Wed Thu Fri Sat
const unsigned long IGNITE_MS = 10000;    // build + ~8 jumps, then back to the screen you were on
const long IGNITE_BUSY_WITHIN = 30 * 60;  // a calendar event this soon = not the moment to start → skip
bool igniting = false;
unsigned long igniteStart = 0;
int ignitedDay = -1;  // tm_yday we already decided for (fired or skipped) → at most once a day

void startIgnite() {
  igniting = true;
  igniteStart = millis();
  bootRestart();  // same logo + jump as the boot, from the first frame
}

void endIgnite() {
  igniting = false;
  showScreen(currentScreen);  // redraw the screen under it (a waiting message comes back by itself)
}

bool eventSoon() {  // the next calendar event starts within IGNITE_BUSY_WITHIN
  if (!eventFresh() || eventFree) return false;
  long left = (long)(eventStart - time(nullptr));
  return left > 0 && left <= IGNITE_BUSY_WITHIN;
}

// Called from loop(); checks the clock once a second.
void checkIgnite() {
  static unsigned long lastCheck = 0;
  if (millis() - lastCheck < 1000) return;
  lastCheck = millis();

  struct tm now;
  if (!getLocalTime(&now, 0)) return;  // no real time → never guess
  if (now.tm_hour != igniteHour || now.tm_min != igniteMin) return;
  if (now.tm_yday == ignitedDay) return;  // today is already decided
  ignitedDay = now.tm_yday;

  if (!IGNITE_DAYS[now.tm_wday]) return;                // not home at this hour that day
  if (nightMode) return;                                // night overrides everything
  if (budgetActive() || budgetState == B_DONE) return;  // already working / timer just ended
  if (eventSoon()) return;                              // about to leave anyway
  startIgnite();
}

// Tests:  /ignite       → show it now (skips all the rules above)
//         /ignite?in=2  → the real daily check, scheduled 2 minutes from now (all rules apply)
void handleIgnite() {
  if (!server.hasArg("in")) {
    startIgnite();
    server.send(200, "text/plain", "Igniting");
    return;
  }
  time_t t = time(nullptr) + server.arg("in").toInt() * 60;
  struct tm at;
  localtime_r(&t, &at);
  igniteHour = at.tm_hour;
  igniteMin = at.tm_min;
  ignitedDay = -1;  // allow one more run today
  char msg[48];
  snprintf(msg, sizeof(msg), "Igniter set for %02d:%02d (until restart)", igniteHour, igniteMin);
  server.send(200, "text/plain", msg);
}

// ===== User actions (same for the physical button and the web page) =====
void userHome() {
  showingMessage = false;  // home always wins, even over a message
  igniting = false;        // ...and over the igniter
  showScreen(HOME_SCREEN);
}

void prevScreen() {
  showScreen((currentScreen + SCREEN_COUNT - 1) % SCREEN_COUNT);  // before screen 0 → the last one
}

// ===== Key events =====
// The physical keys and the web page call ONLY these 5.
// Short left/right = previous/next screen everywhere; long Volt = home.
// Screens that need the keys (time budget, Spotify) take them here first.
// Order inside each: 1 an overlay (timer done / igniter / message) → the key only closes it, 2 the budget screen, 3 the default.
bool onBudget() { return currentScreen == BUDGET_SCREEN; }
bool onSpotify() { return currentScreen == SPOTIFY_SCREEN; }

// A key pressed while something covers the panel only closes it. true = the key is used up.
// Order = what's on top: timer done > igniter > message.
bool dismissOverlay() {
  if (budgetState == B_DONE) { budgetStopDone(); return true; }
  if (igniting) { endIgnite(); return true; }
  if (showingMessage) { endMessage(); return true; }  // "got it"
  return false;
}

void budgetStopDone() {  // any key during the done animation
  budgetReset();
  showScreen(currentScreen);  // redraw whatever screen was under it
}

void keyLeft() {
  if (dismissOverlay()) return;
  if (onBudget() && grabbed) { budgetStep(-1); return; }
  prevScreen();
}

void keyVolt() {  // short Volt = "act on this screen"
  if (dismissOverlay()) return;
  if (onBudget()) { budgetVolt(); return; }
  if (onSpotify()) { spotifyVolt(); return; }
  // Home: nothing.
}

void keyRight() {
  if (dismissOverlay()) return;
  if (onBudget() && grabbed) { budgetStep(+1); return; }
  nextScreen();
}

void holdVolt() {  // long Volt = home, everywhere
  if (budgetState == B_DONE) budgetReset();
  grabbed = false;  // leaving mid-edit: let go, value kept
  userHome();
}

void holdRight() {  // long right: reset, only on the budget screen while paused
  if (dismissOverlay()) return;
  if (onBudget() && budgetState == B_PAUSE) budgetReset();
}

void handleKey() {  // /key?k=left|volt|right|hold|holdright
  String k = server.arg("k");
  if (k == "left") keyLeft();
  else if (k == "volt") keyVolt();
  else if (k == "right") keyRight();
  else if (k == "hold") holdVolt();
  else if (k == "holdright") holdRight();
  else { server.send(400, "text/plain", "k = left | volt | right | hold | holdright"); return; }
  server.send(200, "text/plain", String("Screen: ") + screens[currentScreen].name);
}

// ===== Restart from the web page =====
// We don't restart inside the handler: the reply must reach the phone first.
// The handler only schedules it, and loop() restarts ~0.5s later.
unsigned long restartAt = 0;  // 0 = no restart pending

void handleRestart() {
  server.send(200, "text/plain", "Restarting...");
  restartAt = millis() + 500;
}

// ===== Physical keys =====
// 3 keyboard switches: one leg to the GPIO, the other to GND.
// Pull-up: the pin reads HIGH when free, LOW when pressed.
const unsigned long DEBOUNCE_MS = 30;    // ignore contact bounce shorter than this
const unsigned long LONG_PRESS_MS = 800; // hold this long = long press

struct Key {
  int pin;
  void (*onShort)();
  void (*onLong)();         // nullptr = no long press → fire as soon as it is pressed
  bool down;                // debounced (trusted) state
  bool lastRaw;             // last raw reading
  unsigned long changed;    // when the raw reading last changed
  unsigned long pressedAt;
  bool longFired;           // long press already handled for this hold?
};

Key keys[] = {
  { 33, keyLeft, nullptr },    // left
  { 32, keyVolt, holdVolt },   // middle, Volt
  { 21, keyRight, holdRight }, // right (long = reset, time budget only)
  { 0, keyVolt, holdVolt },    // BOOT button on the board = a spare Volt, handy for testing
};
const int KEY_COUNT = sizeof(keys) / sizeof(keys[0]);

void setupKeys() {
  for (int i = 0; i < KEY_COUNT; i++) pinMode(keys[i].pin, INPUT_PULLUP);
}

void updateKey(int i) {  // takes the index, not the Key: Arduino's auto-prototypes break on custom types
  Key& k = keys[i];  // & = work on the real key in the array, not a copy
  bool raw = digitalRead(k.pin) == LOW;
  if (raw != k.lastRaw) {  // still moving → restart the quiet timer
    k.lastRaw = raw;
    k.changed = millis();
  }
  if (millis() - k.changed < DEBOUNCE_MS) return;  // not stable yet

  if (raw && !k.down) {  // pressed
    k.down = true;
    k.pressedAt = millis();
    k.longFired = false;
    if (!k.onLong) k.onShort();  // no long press → no reason to wait for release
  } else if (!raw && k.down) {  // released
    k.down = false;
    if (k.onLong && !k.longFired) k.onShort();  // short press of a key that has a long press
  } else if (k.down && k.onLong && !k.longFired && millis() - k.pressedAt >= LONG_PRESS_MS) {
    k.longFired = true;  // fire once while still held
    k.onLong();
  }
}

void updateKeys() {
  for (int i = 0; i < KEY_COUNT; i++) updateKey(i);
}

// ===== Loop =====
void loop() {
  static unsigned long lastWifiRetry = 0;
  if (WiFi.status() != WL_CONNECTED && millis() - lastWifiRetry > 30000) {
    lastWifiRetry = millis();
    WiFi.reconnect();  // don't rely only on auto-reconnect
  }
  if (!netStarted && WiFi.status() == WL_CONNECTED) startNetwork();  // network appeared!
  trackWifi();

  if (netStarted) ArduinoOTA.handle();
  server.handleClient();
  if (restartAt && (long)(millis() - restartAt) >= 0) ESP.restart();
  updateKeys();
  if (netStarted && millis() - lastWeatherTry > WEATHER_EVERY) fetchWeather();
  if (netStarted && millis() - lastEventTry > EVENT_EVERY) fetchEvent();
  if (netStarted && spotifyTogglePending) sendSpotifyToggle();
  if (netStarted && millis() - lastSpotifyTry > (spotifyFailed ? SPOTIFY_RETRY : SPOTIFY_EVERY)) fetchSpotify();
  budgetUpdate();
  updateNight();   // before the igniter: night overrides it
  checkIgnite();
  if (budgetState == B_DONE) {
    drawBudgetDone();  // timer done beats everything (also a message) until a key is pressed
  } else if (igniting) {
    if (millis() - igniteStart >= IGNITE_MS) endIgnite();
    else bootTick();  // the MTCA logo, full screen
  } else if (showingMessage) {
    if (millis() - lastStep > 30) {
      lastStep = millis();
      display->clearScreen();
      drawSmallClock();
      display->setTextSize(2);
      display->setTextColor(colorAccent());
      display->setCursor(scrollX, 28);
      display->print(message);

      scrollX--;
      if (scrollX < -(int)(message.length() * 12)) {
        scrollX = PANEL_WIDTH;
        messageLoops++;
        if (messageLoops >= 2) endMessage();
      }
    }
  } else {
    unsigned long ms = screens[currentScreen].ms;
    if (ms > 0 && millis() - screenStart > ms) showScreen(HOME_SCREEN);  // idle → home
    screens[currentScreen].tick();
  }
}
