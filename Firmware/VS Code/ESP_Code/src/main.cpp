#include <Arduino.h>
#include <WiFiClientSecure.h>
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClient.h>
#include <ESP8266mDNS.h>
#include <EEPROM.h>
#include <time.h>

// ================= Settings WI-FI =================
const char* WIFI_SSID = "НАЗВАНИЕ Wi-Fi";
const char* WIFI_PASS = "ПАРОЛЬ Wi-Fi";

// ================= Sizes of bufers =================
#define EEPROM_MAGIC  0x434C4B43
#define CITY_LEN      32
#define MAX_ALARMS    10
#define DATA_BUF_LEN  72
#define TIME_BUF_LEN  8

struct AlarmItem {
  bool enabled;
  uint8_t hour;
  uint8_t minute;
  uint8_t track;
  uint8_t days;
};

struct ClockSettings {
  uint32_t magic;
  int8_t tzOffset;
  char city[CITY_LEN];
  AlarmItem alarms[MAX_ALARMS];
};

ClockSettings cfg;
ESP8266WebServer server(80);

uint8_t k_music = 10;
int cachedTemp = 0;
String cachedIcon = "Clear";
String lastWeatherStatus = "Waiting";

int lastTriggeredMinute = -1;
int lastTriggeredHour   = -1;
bool mdnsStarted        = false;
bool needWeatherUpdate  = true;
uint32_t weatherTimer   = 0;

// ================= EEPROM =================
void saveSettings() {
  EEPROM.put(0, cfg);
  EEPROM.commit();
}

void loadSettings() {
  EEPROM.begin(512);
  EEPROM.get(0, cfg);

  if (cfg.magic != EEPROM_MAGIC) {
    cfg.magic = EEPROM_MAGIC;
    cfg.tzOffset = 5; // GMT+5 (Тюмень)
    strcpy(cfg.city, "Tyumen");
    for (int i = 0; i < MAX_ALARMS; i++) {
      cfg.alarms[i] = {false, 7, 0, 1, 0x7F};
    }
    saveSettings();
  }
}


// ================= Weather (wttr.in) and time (NTP) =================
// Аккуратное сокращение длинных фраз wttr.in без обрыва слов посередине
String shortenWeather(String raw) {
  raw.trim();
  raw.replace("/", "-");
  String low = raw;
  low.toLowerCase();

  if (low.indexOf("thunder") != -1)  return "Storm";
  if (low.indexOf("freezing") != -1) return "Freezing";
  if (low.indexOf("snow") != -1 || low.indexOf("blizzard") != -1) return "Snow";
  if (low.indexOf("rain") != -1 || low.indexOf("drizzle") != -1 || low.indexOf("shower") != -1) return "Rain";
  if (low.indexOf("fog") != -1 || low.indexOf("mist") != -1) return "Fog";
  if (low.indexOf("overcast") != -1) return "Overcast";
  if (low.indexOf("partly") != -1)   return "PartlyCloudy";
  if (low.indexOf("cloud") != -1)    return "Cloudy";
  if (low.indexOf("clear") != -1 || low.indexOf("sunny") != -1) return "Clear";

  if (raw.length() > 12) raw = raw.substring(0, 12);
  return raw;
}

void updateWeather() {
  if (WiFi.status() != WL_CONNECTED) {
    lastWeatherStatus = "No WiFi";
    return;
  }

  const char* urls[2] = {
    "http://wttr.in/",
    "http://5.9.243"
  };

  for (int attempt = 1; attempt <= 3; attempt++) {
    WiFiClient client;
    HTTPClient http;
    http.setTimeout(8000);
    http.useHTTP10(true);
    http.setUserAgent("curl/7.68.0");

    String url = String(urls[(attempt - 1) % 2]) + String(cfg.city) + "?format=%t|%C";
    url.replace(" ", "%20");

    if (http.begin(client, url)) {
      http.addHeader("Host", "wttr.in");
      int httpCode = http.GET();
      if (httpCode == HTTP_CODE_OK) {
        String payload = http.getString();
        payload.trim();
        int sepIdx = payload.indexOf('|');
        if (sepIdx != -1) {
          cachedTemp = payload.substring(0, sepIdx).toInt();
          cachedIcon = shortenWeather(payload.substring(sepIdx + 1));
          lastWeatherStatus = "OK (HTTP try " + String(attempt) + "): " + String(cachedTemp) + "C " + cachedIcon;
          http.end();
          return;
        } else {
          lastWeatherStatus = "Bad format: " + payload.substring(0, 20);
        }
      } else {
        lastWeatherStatus = "HTTP err " + String(httpCode);
      }
      http.end();
    }
    server.handleClient();
    delay(800);
  }
}


void sendDataToPico() {
  time_t now = time(nullptr);
  struct tm* t = localtime(&now);

  bool validTime = (t->tm_year + 1900 >= 2024);
  int hour  = validTime ? t->tm_hour : 12;
  int min   = validTime ? t->tm_min  : 0;
  int sec   = validTime ? t->tm_sec  : 0;
  int day   = validTime ? t->tm_mday : 1;
  int month = validTime ? (t->tm_mon + 1) : 1;
  int wday  = validTime ? t->tm_wday : 1; // 0 = Вс, 1 = Пн ... 6 = Сб

  // Новый расширенный формат: DATA/ЧЧ:ММ:СС/ДД.ММ/ДеньНедели/Темп/Погода
  char buf[DATA_BUF_LEN];
  snprintf(buf, sizeof(buf), "DATA/%02d:%02d:%02d/%02d.%02d/%d/%d/%s",
           hour, min, sec, day, month, wday, cachedTemp, cachedIcon.c_str());
  Serial.println(buf);
}

// ================= Web interface =================
void handleRoot() {
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/html", "");

  server.sendContent_P(PSTR(
    "<!DOCTYPE html><html lang='ru'><head><meta charset='UTF-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>Настройка часов</title><style>"
    "body{font-family:sans-serif;background:#121212;color:#eee;max-width:480px;margin:auto;padding:15px}"
    "h2{text-align:center;color:#4fc3f7}"
    ".card{background:#1e1e1e;padding:15px;border-radius:10px;margin-bottom:15px}"
    ".row{display:flex;align-items:center;justify-content:space-between;padding:8px 0;border-bottom:1px solid #333}"
    ".row:last-child{border:none}"
    ".alarm{padding:10px 0;border-bottom:1px solid #333}"
    ".alarm:last-child{border:none}"
    ".atop{display:flex;align-items:center;justify-content:space-between;margin-bottom:8px}"
    ".days{display:flex;gap:4px;justify-content:space-between}"
    ".days label{flex:1;text-align:center;cursor:pointer}"
    ".days input{display:none}"
    ".days span{display:block;padding:5px 0;background:#2c2c2c;border:1px solid #444;border-radius:5px;font-size:12px;color:#aaa}"
    ".days input:checked+span{background:#0288d1;border-color:#4fc3f7;color:#fff;font-weight:bold}"
    ".days label.we input:checked+span{background:#d84315;border-color:#ff8a65}"
    "input[type=text],input[type=number],input[type=time]{background:#2c2c2c;color:#fff;border:1px solid #444;padding:6px;border-radius:5px}"
    "input[type=checkbox]{width:20px;height:20px}"
    "button{width:100%;padding:12px;background:#0288d1;color:#fff;border:none;border-radius:8px;font-size:16px;cursor:pointer}"
    "</style></head><body><h2>Настройка часов</h2><form action='/save' method='POST'>"
  ));

  String topCard = F("<div class='card'><div class='row'><label>Город (англ.):</label>"
                     "<input type='text' name='city' value='");
  topCard += String(cfg.city);
  topCard += F("' maxlength='30'></div><div class='row'><label>Часовой пояс (UTC):</label>"
               "<input type='number' name='tz' min='-12' max='14' value='");
  topCard += String(cfg.tzOffset);
  topCard += F("'></div></div><div class='card'><h3>Будильники (треков на SD: ");
  topCard += String(k_music);
  topCard += F(")</h3>");
  server.sendContent(topCard);

  // Порядок отображения: Пн(1), Вт(2), Ср(3), Чт(4), Пт(5), Сб(6), Вс(0)
  static const uint8_t dayMap[7]  = {1, 2, 3, 4, 5, 6, 0};
  static const char* dayLabels[7] = {"Пн", "Вт", "Ср", "Чт", "Пт", "Сб", "Вс"};

  for (int i = 0; i < MAX_ALARMS; i++) {
    char timeVal[TIME_BUF_LEN];
    snprintf(timeVal, sizeof(timeVal), "%02d:%02d", cfg.alarms[i].hour, cfg.alarms[i].minute);

    String item = "<div class='alarm'><div class='atop'>";
    item += "<input type='checkbox' name='en" + String(i) + "'" + (cfg.alarms[i].enabled ? " checked" : "") + ">";
    item += "<span>#" + String(i + 1) + "</span>";
    item += "<input type='time' name='tm" + String(i) + "' value='" + String(timeVal) + "'>";
    item += "<label>Трек: <input type='number' name='tr" + String(i) + "' min='1' max='" + String(k_music > 0 ? k_music : 255) + "' value='" + String(cfg.alarms[i].track) + "' style='width:55px'></label>";
    item += "</div><div class='days'>";

    for (int d = 0; d < 7; d++) {
      uint8_t wbit = dayMap[d];
      bool checked = (cfg.alarms[i].days & (1 << wbit)) != 0;
      bool isWeekend = (wbit == 0 || wbit == 6);
      item += "<label" + String(isWeekend ? " class='we'" : "") + ">";
      item += "<input type='checkbox' name='d" + String(i) + "_" + String(wbit) + "'" + (checked ? " checked" : "") + ">";
      item += "<span>" + String(dayLabels[d]) + "</span></label>";
    }

    item += "</div></div>";
    server.sendContent(item);
  }

  server.sendContent_P(PSTR("</div><button type='submit'>Сохранить настройки</button></form></body></html>"));
  server.sendContent("");
}


void handleSave() {
  if (server.hasArg("city")) {
    String c = server.arg("city");
    c.trim();
    if (c.length() > 0) c.toCharArray(cfg.city, sizeof(cfg.city));
  }
  if (server.hasArg("tz")) {
    cfg.tzOffset = constrain(server.arg("tz").toInt(), -12, 14);
    configTime(cfg.tzOffset * 3600, 0, "ru.pool.ntp.org", "pool.ntp.org");
  }

  uint8_t maxTr = (k_music > 0) ? k_music : 255;
  for (int i = 0; i < MAX_ALARMS; i++) {
    cfg.alarms[i].enabled = server.hasArg("en" + String(i));
    String tmArg = "tm" + String(i);
    if (server.hasArg(tmArg)) {
      String tStr = server.arg(tmArg);
      if (tStr.length() >= 5) {
        cfg.alarms[i].hour   = constrain(tStr.substring(0, 2).toInt(), 0, 23);
        cfg.alarms[i].minute = constrain(tStr.substring(3, 5).toInt(), 0, 59);
      }
    }
    String trArg = "tr" + String(i);
    if (server.hasArg(trArg)) {
      int tr = server.arg(trArg).toInt();
      cfg.alarms[i].track = constrain(tr, 1, maxTr);
    }

    uint8_t dMask = 0;
    for (uint8_t wbit = 0; wbit < 7; wbit++) {
      if (server.hasArg("d" + String(i) + "_" + String(wbit))) {
        dMask |= (1 << wbit);
      }
    }
    cfg.alarms[i].days = dMask;
  }

  saveSettings();
  needWeatherUpdate = true;

  server.sendHeader("Location", "/");
  server.send(303);
}


// ================= RP2350 Commands =================
void handleSerialFromPico() {
  if (Serial.available() > 0) {
    String cmd = Serial.readStringUntil('\n');
    cmd.trim();

    if (cmd == "ESP/START") {
      Serial.println("ESP/OK");
    } 
    else if (cmd.startsWith("ESP/MusicCount/")) {
      int cnt = cmd.substring(15).toInt();
      if (cnt > 0 && cnt <= 255) k_music = cnt;
    } 
    else if (cmd == "ESP/GET_DATA") {
      sendDataToPico();
    } 
    else if (cmd == "ESP/DEBUG") {
      Serial.print("IP: "); Serial.print(WiFi.localIP());
      Serial.print(" | Weather: "); Serial.println(lastWeatherStatus);
    }
    else if (cmd == "ESP/AP_ON") {
      WiFi.mode(WIFI_AP_STA);
      WiFi.softAP("Clock-Setup", "12345678");
    } 
    else if (cmd == "ESP/AP_OFF") {
      WiFi.softAPdisconnect(true);
      WiFi.mode(WIFI_STA);
    }
  }
}

// ================= Alarms =================
void checkAlarms() {
  time_t now = time(nullptr);
  struct tm* t = localtime(&now);
  if (t->tm_year + 1900 < 2024) return;

  // Сбрасываем блокировку только когда сменился час ИЛИ минута
  if (t->tm_min != lastTriggeredMinute || t->tm_hour != lastTriggeredHour) {
    lastTriggeredMinute = -1;
    lastTriggeredHour   = -1;
  }

  if (lastTriggeredMinute == -1) {
    for (int i = 0; i < MAX_ALARMS; i++) {
      if (cfg.alarms[i].enabled &&
          (cfg.alarms[i].days & (1 << t->tm_wday)) &&
          cfg.alarms[i].hour == t->tm_hour &&
          cfg.alarms[i].minute == t->tm_min) {
        lastTriggeredMinute = t->tm_min;
        lastTriggeredHour   = t->tm_hour;
        Serial.print("ALARM/");
        Serial.println(cfg.alarms[i].track);
        break;
      }
    }
  }
}


// ================= SETUP & LOOP =================
void setup() {
Serial.setTimeout(50);
Serial.begin(115200);
loadSettings();
WiFi.mode(WIFI_STA);
WiFi.setSleepMode(WIFI_NONE_SLEEP);
WiFi.hostname("clock");
WiFi.begin(WIFI_SSID, WIFI_PASS);
configTime(cfg.tzOffset * 3600, 0, "ru.pool.ntp.org", "pool.ntp.org");
server.on("/", HTTP_GET, handleRoot);
server.on("/save", HTTP_POST, handleSave);
server.begin();
}
void loop() {
if (WiFi.status() == WL_CONNECTED) {
if (!mdnsStarted && MDNS.begin("clock")) {
mdnsStarted = true;
}
if (needWeatherUpdate || (millis() - weatherTimer >= 900000UL)) {
needWeatherUpdate = false;
weatherTimer = millis();
updateWeather();
}
}
if (mdnsStarted) {
MDNS.update();
}
server.handleClient();
handleSerialFromPico();
checkAlarms();
}