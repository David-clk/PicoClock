#include <SPI.h>
#include <TFT_eSPI.h>
#include <DFRobotDFPlayerMini.h>
#include "backgrounds.h" // 16 массивов фонов 160x128

// ================= Debug settings =================
#define DEBUG_SERIAL 1

#if DEBUG_SERIAL
  #define DBG_PRINT(x)    Serial.print(x)
  #define DBG_PRINTLN(x)  Serial.println(x)
#else
  #define DBG_PRINT(x)
  #define DBG_PRINTLN(x)
#endif

// ================= GPIO =================
const uint8_t tftBlPin = 9;           // Display Bl pin (GP9)
const uint8_t vibroPin = 16;          // Vibro
const uint8_t btnPin   = 10;          // Button on the top (TTP223)
const uint8_t ledPin   = LED_BUILTIN; // LED

// ESP-01S (PIO UART0)
const uint8_t tx_esp = 0;    // GP0 -> RX ESP-01S
const uint8_t rx_esp = 3;    // GP3 -> TX ESP-01S

// DFPlayer Mini (PIO UART1)
const uint8_t tx_df  = 12;   // GP12 -> RX DFPlayer
const uint8_t rx_df  = 11;   // GP11 -> TX DFPlayer

// ================= Sizes of display and bufers =================
#define SCREEN_W 160
#define SCREEN_H 128
#define ICON_BUF_LEN 20

// ================= Colours (RGB565) =================
#define BG_CAL_HEAD   0xE324
#define BG_CAL_BODY   0xFFFF

// ================= Tables of BG in FLASH =================
const uint16_t* const bgTable[4][4] = {
  {winNig, winRise, winDay, winSet}, // 0: winter
  {sprNig, sprRise, sprDay, sprSet}, // 1: spring
  {sumNig, sumRise, sumDay, sumSet}, // 2: summer
  {autNig, autRise, autDay, autSet}  // 3: autumn
};

const uint16_t* currentBgPtr = winDay;

inline uint16_t getCardBgColor() {
  uint16_t raw = currentBgPtr[15 * SCREEN_W + 70];
  return (raw >> 8) | (raw << 8);
}

// ================= Objects =================
TFT_eSPI tft = TFT_eSPI();
DFRobotDFPlayerMini music;

SerialPIO SerialESP(tx_esp, rx_esp, 128);
SerialPIO SerialDF(tx_df, rx_df, 64);

// ================= State and variables =================
enum EspState {
  ESP_IDLE = 0,
  ESP_SEND_START,
  ESP_WAIT_START,
  ESP_SEND_COUNT,
  ESP_GET_DATA,
  ESP_WAIT_DATA,
  ESP_AP_ON,
  ESP_AP_OFF,
  ESP_ERROR
};

volatile uint8_t espState        = ESP_IDLE;
volatile uint8_t k_music         = 0;
volatile bool toggleApFlag       = false;
volatile bool requestEspDebug    = false;
volatile bool sendMusicCountFlag = false;
volatile bool newDataReady       = false;
volatile bool espErrorFlag       = false;
volatile uint8_t alarmTrack      = 0;

int syncHour = 12, syncMin = 0, syncSec = 0;
int syncDay = 1, syncMonth = 1, syncWday = 1;
int syncTemp = 0;
char syncIcon[ICON_BUF_LEN] = "Clear";

int curHour = 12, curMin = 0, curSec = 0;
int curDay = 1, curMonth = 1, curWday = 1;
int curTemp = 0;
String curIcon = "Clear";

bool isApEnabled      = false;
bool isAlarmActive    = false;
bool dfPlayerOk       = false;
uint32_t alarmStartMs = 0;

int lastSeason  = -1;
int lastDayPart = -1;
bool needFullWidgetRedraw = true;

// ================= Weather animation =================
#define SCENE_X 3
#define SCENE_Y 3
#define SCENE_W 54
#define SCENE_H 122
#define MAX_PARTICLES 22

uint16_t sceneBuf[SCENE_W * SCENE_H]; // Кадровый буфер в RAM (13 КБ)

struct WeatherParticle {
  int16_t x;
  int16_t y;
  int8_t  vx;
  int8_t  vy;
};

WeatherParticle particles[MAX_PARTICLES];
String lastAnimIcon = "";

// Перевод обычного RGB565 в формат массива backgrounds.h
inline uint16_t toBuf565(uint16_t col) {
  return (col >> 8) | (col << 8);
}

inline void putScenePixel(int x, int y, uint16_t bufColor) {
  if (x >= 0 && x < SCENE_W && y >= 0 && y < SCENE_H) {
    sceneBuf[y * SCENE_W + x] = bufColor;
  }
}

void copyBaseSceneToBuffer() {
  for (int y = 0; y < SCENE_H; y++) {
    memcpy(&sceneBuf[y * SCENE_W],
           &currentBgPtr[(SCENE_Y + y) * SCREEN_W + SCENE_X],
           SCENE_W * sizeof(uint16_t));
  }
}

void initWeatherParticles(const String& icon) {
  for (int i = 0; i < MAX_PARTICLES; i++) {
    particles[i].x = random(0, SCENE_W);
    particles[i].y = random(0, SCENE_H);

    if (icon == "Rain" || icon == "Freezing" || icon == "Storm") {
      particles[i].vx = -1;
      particles[i].vy = random(4, 8);
    } else if (icon == "Snow") {
      particles[i].vx = random(-1, 2);
      particles[i].vy = random(1, 3);
    } else if (icon == "PartlyCloudy" || icon == "Cloudy" || icon == "Overcast") {
      particles[i].x  = (i * 14) % SCENE_W;
      particles[i].y  = random(3, 22);
      particles[i].vx = 1;
      particles[i].vy = 0;
    } else if (icon == "Fog") {
      particles[i].x  = random(0, SCENE_W);
      particles[i].y  = random(42, SCENE_H - 6);
      particles[i].vx = (i % 2 == 0) ? 1 : -1;
      particles[i].vy = 0;
    }
  }
}

void updateWeatherAnimation() {
  static uint32_t animTimer = 0;
  static uint32_t lightningTimer = 0;
  static bool lightningFlash = false;

  if (espState == ESP_ERROR) return;

  if (curIcon != lastAnimIcon) {
    lastAnimIcon = curIcon;
    initWeatherParticles(curIcon);
    if (curIcon == "Clear") {
      copyBaseSceneToBuffer();
      tft.setSwapBytes(false);
      tft.pushImage(SCENE_X, SCENE_Y, SCENE_W, SCENE_H, sceneBuf);
      return;
    }
  }

  if (curIcon == "Clear") return;

  if (millis() - animTimer < 80) return;
  animTimer = millis();

  copyBaseSceneToBuffer();

  if (curIcon == "Storm") {
    if (!lightningFlash && (millis() - lightningTimer > 4500)) {
      lightningFlash = true;
      lightningTimer = millis();
    } else if (lightningFlash && (millis() - lightningTimer > 90)) {
      lightningFlash = false;
    }
    if (lightningFlash) {
      uint16_t flashCol = toBuf565(TFT_WHITE);
      for (int y = 0; y < 26; y++) {
        for (int x = 0; x < SCENE_W; x++) {
          sceneBuf[y * SCENE_W + x] = flashCol;
        }
      }
    }
  }

  int activeCount = MAX_PARTICLES;
  if (curIcon == "PartlyCloudy") activeCount = 3;
  else if (curIcon == "Cloudy" || curIcon == "Overcast") activeCount = 5;
  else if (curIcon == "Fog") activeCount = 8;

  for (int i = 0; i < activeCount; i++) {
    int x = particles[i].x + particles[i].vx;
    int y = particles[i].y + particles[i].vy;

    if (curIcon == "Snow" && random(0, 4) == 0) {
      x += random(-1, 2);
    }

    if (x < 0) x += SCENE_W;
    if (x >= SCENE_W) x -= SCENE_W;
    if (y >= SCENE_H) {
      y = 0;
      x = random(0, SCENE_W);
    }

    particles[i].x = x;
    particles[i].y = y;

    if (curIcon == "Rain" || curIcon == "Freezing" || curIcon == "Storm") {
      uint16_t dropCol = toBuf565((curIcon == "Freezing") ? TFT_CYAN : TFT_SKYBLUE);
      putScenePixel(x, y, dropCol);
      putScenePixel(x - 1, y + 2, dropCol);
    } else if (curIcon == "Snow") {
      putScenePixel(x, y, toBuf565(TFT_WHITE));
      putScenePixel(x + 1, y, toBuf565(TFT_LIGHTGREY));
    } else if (curIcon == "PartlyCloudy" || curIcon == "Cloudy" || curIcon == "Overcast") {
      uint16_t cloudCol = toBuf565((curIcon == "Overcast") ? TFT_LIGHTGREY : TFT_WHITE);
      for (int dx = -3; dx <= 4; dx++) {
        putScenePixel((x + dx + SCENE_W) % SCENE_W, y + 1, cloudCol);
        putScenePixel((x + dx + SCENE_W) % SCENE_W, y + 2, cloudCol);
      }
      for (int dx = -2; dx <= 3; dx++) {
        putScenePixel((x + dx + SCENE_W) % SCENE_W, y, cloudCol);
      }
    } else if (curIcon == "Fog") {
      uint16_t fogCol = toBuf565(TFT_LIGHTGREY);
      for (int dx = -5; dx <= 5; dx++) {
        putScenePixel((x + dx + SCENE_W) % SCENE_W, y, fogCol);
      }
    }
  }

  tft.setSwapBytes(false);
  tft.pushImage(SCENE_X, SCENE_Y, SCENE_W, SCENE_H, sceneBuf);
}

// ================= Music, vibro and indication of DFPlayer Mini =================
void startAlarm(uint8_t trackNum) {
  if (trackNum == 0) return;

  isAlarmActive = true;
  alarmStartMs = millis();
  digitalWrite(vibroPin, HIGH);
  digitalWrite(ledPin, HIGH);

  DBG_PRINT(F("[ALARM] START! Track: "));
  DBG_PRINT(trackNum);
  DBG_PRINTLN(F(" | Vibro (GP16): PULSING"));

  if (dfPlayerOk) {
    while (music.available()) {
      music.read();
    }
    music.play(trackNum);
    DBG_PRINTLN(F("[DFPlayer] Command play() sent"));
  } else {
    DBG_PRINTLN(F("[DFPlayer] Offline - alarm running with vibro only"));
  }
}

void stopAlarm() {
  isAlarmActive = false;
  digitalWrite(vibroPin, LOW);

  DBG_PRINTLN(F("[ALARM] STOPPED | Vibro (GP16): LOW"));

  if (dfPlayerOk) {
    music.stop();
    DBG_PRINTLN(F("[DFPlayer] Command stop() sent"));
  }
}

void handleVibroAndPlayer() {
  static uint32_t dfReconnectTimer = 0;

  if (isAlarmActive) {
    bool vibroPulse = ((millis() - alarmStartMs) % 800) < 300;
    digitalWrite(vibroPin, vibroPulse ? HIGH : LOW);
    digitalWrite(ledPin, vibroPulse ? HIGH : LOW);
  } else {
    digitalWrite(vibroPin, LOW);
  }

  if (music.available()) {
    uint8_t type = music.readType();
    int value = music.read();

    DBG_PRINT(F("[DFPlayer] Event type: "));
    DBG_PRINT(type);
    DBG_PRINT(F(", value: "));
    DBG_PRINTLN(value);

    if (type == DFPlayerPlayFinished) {
      if (isAlarmActive && (millis() - alarmStartMs > 1000)) {
        DBG_PRINTLN(F("[DFPlayer] Track finished -> stopping alarm & vibro"));
        isAlarmActive = false;
        digitalWrite(vibroPin, LOW);
      }
    } else if (type == DFPlayerCardOnline) {
      dfPlayerOk = true;
      int files = music.readFileCounts();
      if (files > 0 && files <= 255 && k_music != files) {
        k_music = files;
        sendMusicCountFlag = true;
      }
      DBG_PRINT(F("[DFPlayer] Card online! Tracks: "));
      DBG_PRINTLN(k_music);
    } else if (type == DFPlayerFeedBack) {
      if (value > 0 && value <= 255 && k_music != value) {
        k_music = value;
        sendMusicCountFlag = true;
        DBG_PRINT(F("[DFPlayer] Tracks updated from feedback: "));
        DBG_PRINTLN(k_music);
      }
    } else if (type == DFPlayerCardRemoved || type == WrongStack) {
if (dfPlayerOk) {
DBG_PRINTLN(F("[DFPlayer] ERROR or Card Removed!"));
}
dfPlayerOk = false;
}
}
if (!isAlarmActive && !dfPlayerOk && (millis() - dfReconnectTimer >= 5000)) {
dfReconnectTimer = millis();
DBG_PRINTLN(F("[DFPlayer] Reconnecting..."));
if (music.begin(SerialDF, true, false)) {
dfPlayerOk = true;
delay(500);
music.volume(30);
int files = music.readFileCounts();
if (files > 0 && files <= 255 && k_music != files) {
k_music = files;
sendMusicCountFlag = true;
}
DBG_PRINT(F("[DFPlayer] Reconnected! Tracks: "));
DBG_PRINTLN(k_music);
}
}
}
void handleStatusLed() {
static uint32_t blinkTimer = 0;
static bool ledState = false;
if (isAlarmActive) return;
if (dfPlayerOk) {
digitalWrite(ledPin, HIGH);
} else {
if (millis() - blinkTimer >= 250) {
blinkTimer = millis();
ledState = !ledState;
digitalWrite(ledPin, ledState ? HIGH : LOW);
}
}
}
// ================= Commands from PC =================
void handleUsbSerialCommands() {
#if DEBUG_SERIAL
if (Serial.available() > 0) {
String cmd = Serial.readStringUntil('\n');
cmd.trim();
cmd.toUpperCase();
if (cmd == "TEST") {
DBG_PRINTLN(F("[USB-CMD] Manual alarm test triggered"));
startAlarm(1);
} else if (cmd == "STOP") {
DBG_PRINTLN(F("[USB-CMD] Manual alarm stop triggered"));
stopAlarm();
} else if (cmd == "ESP") {
DBG_PRINTLN(F("[USB-CMD] Requesting ESP/DEBUG..."));
requestEspDebug = true;
} else if (cmd.length() > 0) {
DBG_PRINT(F("[USB-CMD] Unknown command: "));
DBG_PRINTLN(cmd);
DBG_PRINTLN(F("Available commands: TEST, STOP, ESP"));
}
}
#endif
}
// ================= BG from FLASH (160x128) =================
uint8_t getSeason(int month) {
if (month == 12 || month <= 2) return 0; // winter
if (month >= 3 && month <= 5)  return 1; // spring
if (month >= 6 && month <= 8)  return 2; // summer
return 3;                                // autumn
}
uint8_t getDayPart(int hour) {
if (hour >= 0 && hour < 6)   return 0; // Nig
if (hour >= 6 && hour < 12)  return 1; // Rise
if (hour >= 12 && hour < 18) return 2; // Day
return 3;                              // Set
}
void drawBgFromFlash(uint8_t season, uint8_t dayPart) {
if (season > 3) season = 0;
if (dayPart > 3) dayPart = 2;
currentBgPtr = bgTable[season][dayPart];
tft.setSwapBytes(false); // Оставляем false — фон и карточки отображаются правильно
tft.pushImage(0, 0, SCREEN_W, SCREEN_H, currentBgPtr);
lastAnimIcon = "";
}
// ================= Widget of weather (X: 64..103, Y: 43..121) =================
void drawWeatherIconSmall(int cx, int cy, String icon) {
if (icon == "Clear") {
tft.fillCircle(cx, cy, 6, TFT_ORANGE);
tft.fillCircle(cx, cy, 4, TFT_YELLOW);
for (int a = 0; a < 360; a += 45) {
float rad = a * 0.0174533f;
tft.drawLine(cx + cos(rad) * 8, cy + sin(rad) * 8,
cx + cos(rad) * 10, cy + sin(rad) * 10, TFT_ORANGE);
}
}
else if (icon == "PartlyCloudy") {
tft.fillCircle(cx - 4, cy - 3, 5, TFT_ORANGE);
tft.fillCircle(cx + 2, cy + 1, 5, TFT_LIGHTGREY);
tft.fillRoundRect(cx - 7, cy + 1, 15, 6, 3, TFT_DARKGREY);
}
else if (icon == "Cloudy" || icon == "Overcast") {
tft.fillCircle(cx - 3, cy, 5, TFT_DARKGREY);
tft.fillCircle(cx + 3, cy - 1, 6, TFT_LIGHTGREY);
tft.fillRoundRect(cx - 8, cy, 17, 6, 3, TFT_DARKGREY);
}
else if (icon == "Rain" || icon == "Freezing") {
uint16_t dropCol = (icon == "Freezing") ? TFT_CYAN : TFT_BLUE;
tft.fillCircle(cx - 3, cy - 2, 4, TFT_DARKGREY);
tft.fillCircle(cx + 3, cy - 3, 5, TFT_DARKGREY);
tft.fillRoundRect(cx - 8, cy - 2, 16, 6, 3, TFT_DARKGREY);
tft.drawLine(cx - 4, cy + 5, cx - 6, cy + 9, dropCol);
tft.drawLine(cx,     cy + 5, cx - 2, cy + 9, dropCol);
tft.drawLine(cx + 4, cy + 5, cx + 2, cy + 9, dropCol);
}
else if (icon == "Snow") {
tft.fillCircle(cx - 3, cy - 2, 4, TFT_DARKGREY);
tft.fillCircle(cx + 3, cy - 3, 5, TFT_LIGHTGREY);
tft.fillRoundRect(cx - 8, cy - 2, 16, 6, 3, TFT_DARKGREY);
tft.fillCircle(cx - 4, cy + 7, 1, TFT_BLUE);
tft.fillCircle(cx,     cy + 9, 1, TFT_BLUE);
tft.fillCircle(cx + 4, cy + 7, 1, TFT_BLUE);
}
else if (icon == "Storm") {
tft.fillCircle(cx - 3, cy - 2, 4, TFT_BLACK);
tft.fillCircle(cx + 3, cy - 3, 5, TFT_DARKGREY);
tft.fillRoundRect(cx - 8, cy - 2, 16, 6, 3, TFT_BLACK);
tft.drawLine(cx + 1, cy + 4, cx - 2, cy + 8, TFT_ORANGE);
tft.drawLine(cx - 2, cy + 8, cx + 2, cy + 8, TFT_ORANGE);
tft.drawLine(cx + 2, cy + 8, cx - 1, cy + 12, TFT_ORANGE);
}
else { // Fog
tft.drawFastHLine(cx - 7, cy - 3, 14, TFT_DARKGREY);
tft.drawFastHLine(cx - 9, cy,     18, TFT_BLACK);
tft.drawFastHLine(cx - 7, cy + 3, 14, TFT_DARKGREY);
}
}
String getShortWeatherTag(String icon) {
if (icon == "Clear")        return "CLR";
if (icon == "PartlyCloudy") return "P.CLD";
if (icon == "Cloudy")       return "CLD";
if (icon == "Overcast")     return "OVC";
if (icon == "Rain")         return "RAIN";
if (icon == "Freezing")     return "FRZ";
if (icon == "Snow")         return "SNOW";
if (icon == "Storm")        return "STRM";
if (icon == "Fog")          return "FOG";
return icon.substring(0, 4);
}
void drawWeatherAndSeasonWidget(uint8_t season) {
static const char* seasonShort[] = {"WIN", "SPR", "SUM", "AUT"};
uint16_t boxBg = getCardBgColor();
tft.fillRect(64, 43, 39, 78, boxBg);
drawWeatherIconSmall(83, 57, curIcon);
tft.setTextDatum(TC_DATUM);
tft.setTextColor(TFT_BLACK, boxBg);
tft.setTextSize(1);
tft.drawString(String(curTemp) + " C", 83, 75);
tft.setTextColor(TFT_BLUE, boxBg);
tft.drawString(getShortWeatherTag(curIcon), 83, 89);
tft.drawFastHLine(68, 102, 30, TFT_SILVER);
tft.setTextColor(0xC300, boxBg);
tft.drawString(seasonShort[season], 83, 108);
tft.setTextDatum(TL_DATUM);
}
// ================= КАЛЕНДАРЬ В НИЖНЕЙ ПРАВОЙ КАРТОЧКЕ (X: 105..151, Y: 43..121) =================
void drawCalendarWidget() {
static const char* monthNames[] = {
"JAN", "FEB", "MAR", "APR", "MAY", "JUN",
"JUL", "AUG", "SEP", "OCT", "NOV", "DEC"
};
static const char* wdayNames[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
int mIdx = constrain(curMonth - 1, 0, 11);
int wIdx = constrain(curWday, 0, 6);
bool isWeekend = (wIdx == 0 || wIdx == 6);
tft.fillRect(105, 43, 46, 15, BG_CAL_HEAD);
tft.setTextDatum(MC_DATUM);
tft.setTextColor(TFT_WHITE, BG_CAL_HEAD);
tft.setTextSize(2);
tft.drawString(monthNames[mIdx], 128, 51);
tft.fillRect(105, 58, 46, 63, BG_CAL_BODY);
tft.setTextColor(TFT_BLACK, BG_CAL_BODY);
tft.setTextSize(3);
tft.drawString(String(curDay), 128, 79);
tft.drawFastHLine(111, 99, 34, TFT_LIGHTGREY);
tft.setTextSize(2);
tft.setTextColor(isWeekend ? TFT_RED : TFT_DARKGREY, BG_CAL_BODY);
tft.drawString(wdayNames[wIdx], 128, 110);
tft.setTextDatum(TL_DATUM);
}
// ================= Update display =================
void updateDisp(uint8_t stDisp) {
switch (stDisp) {
case 0: // Ошибка связи с ESP-01S
tft.fillScreen(TFT_RED);
tft.setTextColor(TFT_WHITE, TFT_RED);
tft.setTextSize(1);
tft.setCursor(38, 60);
tft.println("ESP-01S ERROR!");
break;
case 1: { // Основной экран часов (160x128)
uint8_t season  = getSeason(curMonth);
uint8_t dayPart = getDayPart(curHour);
if (season != lastSeason || dayPart != lastDayPart) {
drawBgFromFlash(season, dayPart);
lastSeason = season;
lastDayPart = dayPart;
needFullWidgetRedraw = true;
}
uint16_t boxBg = getCardBgColor();
char timeBuf[8];
snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d", curHour, curMin);
tft.setTextColor(TFT_BLACK, boxBg);
tft.setTextSize(2);
tft.setCursor(69, 13);
tft.print(timeBuf);
char secBuf[6];
snprintf(secBuf, sizeof(secBuf), ":%02d", curSec);
tft.setTextColor(TFT_DARKGREY, boxBg);
tft.setTextSize(1);
tft.setCursor(131, 20);
tft.print(secBuf);
if (needFullWidgetRedraw) {
drawWeatherAndSeasonWidget(season);
drawCalendarWidget();
needFullWidgetRedraw = false;
}
if (isApEnabled) {
tft.fillRoundRect(118, 4, 35, 9, 2, TFT_BLUE);
tft.setTextColor(TFT_WHITE, TFT_BLUE);
tft.setTextSize(1);
tft.setCursor(121, 5);
tft.print("AP ON");
}
break;
}
}
}
// ================= State of ESP8266 (Core 1) =================
bool parseEspData(String raw) {
if (!raw.startsWith("DATA/")) return false;
int p1 = raw.indexOf('/');
int p2 = raw.indexOf('/', p1 + 1);
int p3 = raw.indexOf('/', p2 + 1);
int p4 = raw.indexOf('/', p3 + 1);
int p5 = raw.indexOf('/', p4 + 1);
if (p1 == -1 || p2 == -1 || p3 == -1 || p4 == -1 || p5 == -1) return false;
String tStr = raw.substring(p1 + 1, p2);
if (tStr.length() >= 8) {
syncHour = tStr.substring(0, 2).toInt();
syncMin  = tStr.substring(3, 5).toInt();
syncSec  = tStr.substring(6, 8).toInt();
}
String dStr = raw.substring(p2 + 1, p3);
int dotIdx = dStr.indexOf('.');
if (dotIdx != -1) {
syncDay   = dStr.substring(0, dotIdx).toInt();
syncMonth = dStr.substring(dotIdx + 1).toInt();
}
syncWday = raw.substring(p3 + 1, p4).toInt();
syncTemp = raw.substring(p4 + 1, p5).toInt();
String iconStr = raw.substring(p5 + 1);
iconStr.toCharArray(syncIcon, sizeof(syncIcon));
newDataReady = true;
return true;
}
uint8_t ESP01S(uint8_t state) {
static uint32_t timer = 0;
static uint8_t startRetries = 0;
if (state == ESP_IDLE && SerialESP.available() > 0) {
String incoming = SerialESP.readStringUntil('\n');
incoming.trim();
DBG_PRINT(F("[ESP-RX] "));
DBG_PRINTLN(incoming);
if (incoming.startsWith("ALARM/")) {
uint8_t trk = incoming.substring(6).toInt();
if (trk > 0) alarmTrack = trk;
}
}
switch (state) {
case ESP_SEND_START:
DBG_PRINTLN(F("[ESP-TX] ESP/START"));
SerialESP.println("ESP/START");
timer = millis();
return ESP_WAIT_START;
case ESP_WAIT_START:
if (SerialESP.available() > 0) {
String textESP = SerialESP.readStringUntil('\n');
textESP.trim();
DBG_PRINT(F("[ESP-RX] "));
DBG_PRINTLN(textESP);
if (textESP == "ESP/OK") {
startRetries = 0;
return ESP_SEND_COUNT;
}
}
if (millis() - timer >= 1000) {
startRetries++;
DBG_PRINT(F("[ESP] Start timeout, retry #"));
DBG_PRINTLN(startRetries);
if (startRetries >= 3) {
espErrorFlag = true;
DBG_PRINTLN(F("[ESP] CRITICAL: ESP-01S not responding!"));
return ESP_ERROR;
}
return ESP_SEND_START;
}
break;
case ESP_SEND_COUNT:
DBG_PRINT(F("[ESP-TX] ESP/MusicCount/"));
DBG_PRINTLN(k_music);
SerialESP.print("ESP/MusicCount/");
SerialESP.println(k_music);
return ESP_GET_DATA;
case ESP_GET_DATA:
DBG_PRINTLN(F("[ESP-TX] ESP/GET_DATA"));
SerialESP.println("ESP/GET_DATA");
timer = millis();
return ESP_WAIT_DATA;
case ESP_WAIT_DATA:
if (SerialESP.available() > 0) {
String data = SerialESP.readStringUntil('\n');
data.trim();
DBG_PRINT(F("[ESP-RX] "));
DBG_PRINTLN(data);
if (data.startsWith("ALARM/")) {
uint8_t trk = data.substring(6).toInt();
if (trk > 0) alarmTrack = trk;
} else if (parseEspData(data)) {
return ESP_IDLE;
}
}
if (millis() - timer >= 3500) {
DBG_PRINTLN(F("[ESP] GET_DATA timeout"));
return ESP_IDLE;
}
break;
case ESP_AP_ON:
DBG_PRINTLN(F("[ESP-TX] ESP/AP_ON"));
SerialESP.println("ESP/AP_ON");
return ESP_IDLE;
case ESP_AP_OFF:
DBG_PRINTLN(F("[ESP-TX] ESP/AP_OFF"));
SerialESP.println("ESP/AP_OFF");
return ESP_IDLE;
}
return state;
}
// ================= Core 0: Display, button, nusic, vibro, LED =================
void setup() {
#if DEBUG_SERIAL
Serial.begin(115200);
delay(1500);
DBG_PRINTLN(F("\n=== RP2350 Smart Clock Boot (160x128 Landscape) ==="));
#endif
pinMode(tftBlPin, OUTPUT);
digitalWrite(tftBlPin, HIGH);
pinMode(vibroPin, OUTPUT);
digitalWrite(vibroPin, LOW);
pinMode(ledPin, OUTPUT);
digitalWrite(ledPin, LOW);
pinMode(btnPin, INPUT);
tft.init();
tft.setRotation(1);
tft.setSwapBytes(false);
tft.fillScreen(TFT_BLACK);
DBG_PRINTLN(F("[TFT] Initialized (160x128 Landscape)"));
delay(800);
SerialDF.begin(9600);
music.setTimeOut(1000);
if (music.begin(SerialDF, true, false)) {
dfPlayerOk = true;
delay(500);
music.volume(30);
int files = music.readFileCounts();
if (files > 0 && files <= 255) {
k_music = files;
sendMusicCountFlag = true;
}
DBG_PRINT(F("[DFPlayer] Init OK! Tracks found: "));
DBG_PRINTLN(k_music);
} else {
dfPlayerOk = false;
DBG_PRINTLN(F("[DFPlayer] Init FAILED (LED will blink)"));
}
espState = ESP_SEND_START;
}
void loop() {
static uint32_t secTimer = 0;
static uint32_t debounceTimer = 0;
static bool lastBtnState = LOW;
handleUsbSerialCommands();
bool currentBtnState = digitalRead(btnPin);
if (currentBtnState == HIGH && lastBtnState == LOW && (millis() - debounceTimer > 50)) {
debounceTimer = millis();
DBG_PRINTLN(F("[BTN] Top button pressed (GP10)"));
if (isAlarmActive) {
stopAlarm();
} else {
isApEnabled = !isApEnabled;
toggleApFlag = true;
DBG_PRINT(F("[AP] Mode toggled -> "));
DBG_PRINTLN(isApEnabled ? F("ON") : F("OFF"));
if (!isApEnabled) {
lastSeason = -1;
}
updateDisp(1);
}
}
lastBtnState = currentBtnState;
if (alarmTrack > 0) {
uint8_t trk = alarmTrack;
alarmTrack = 0;
startAlarm(trk);
}
handleVibroAndPlayer();
handleStatusLed();
if (espErrorFlag) {
espErrorFlag = false;
updateDisp(0);
}
if (newDataReady) {
curHour  = syncHour;
curMin   = syncMin;
curSec   = syncSec;
curDay   = syncDay;
curMonth = syncMonth;
curWday  = syncWday;
curTemp  = syncTemp;
curIcon  = String(syncIcon);
newDataReady = false;
needFullWidgetRedraw = true;
secTimer = millis();
updateDisp(1);
}
if (millis() - secTimer >= 1000) {
secTimer += 1000;
curSec++;
if (curSec >= 60) {
curSec = 0;
curMin++;
if (curMin >= 60) {
curMin = 0;
curHour++;
if (curHour >= 24) {
curHour = 0;
curWday = (curWday + 1) % 7;
curDay++;
needFullWidgetRedraw = true;
}
}
}
if (espState != ESP_ERROR) {
updateDisp(1);
}
}
updateWeatherAnimation();
}
// ================= Core 1: Connection to ESP-01S =================
void setup1() {
SerialESP.setTimeout(50);
SerialESP.begin(115200);
}
void loop1() {
static uint32_t syncIntervalTimer = 0;
static bool initialSyncDone = false;
if (espState == ESP_IDLE && requestEspDebug) {
requestEspDebug = false;
DBG_PRINTLN(F("[ESP-TX] ESP/DEBUG"));
SerialESP.println("ESP/DEBUG");
}
if (espState == ESP_IDLE && sendMusicCountFlag) {
sendMusicCountFlag = false;
espState = ESP_SEND_COUNT;
}
if (espState == ESP_IDLE && toggleApFlag) {
toggleApFlag = false;
espState = isApEnabled ? ESP_AP_ON : ESP_AP_OFF;
}
uint32_t syncInterval = initialSyncDone ? 600000UL : 6000UL;
if (espState == ESP_IDLE && (millis() - syncIntervalTimer >= syncInterval)) {
syncIntervalTimer = millis();
initialSyncDone = true;
espState = ESP_GET_DATA;
}
espState = ESP01S(espState);
}
