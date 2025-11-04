
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <time.h>
#include <sys/time.h>
#include <Wire.h>

#include "SSD1306Wire.h"
#include "OLEDDisplayUi.h"

#include <HardwareSerial.h>
#include <WiFiManager.h>
#include <WebServer.h>
#include <SPIFFS.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

#include "OpenWeatherMapCurrent.h"
#include "OpenWeatherMapForecast.h"

#include "WeatherStationFonts.h"
#include "WeatherStationImages.h"

#include <ArduinoIoTCloud.h>
#include <Arduino_ConnectionHandler.h>

//Arduino IoT Cloud credentials
const char DEVICE_LOGIN_NAME[] = "1e93d63c-adbd-4e7d-b6c1-bfb92a4240b6";
const char DEVICE_KEY[]        = "Ih9r1qs@5pozL1Xq!KdfH4Rp?";

//Wi-Fi buffers ------------------
char SSID[32] = {0};
char PASS[64] = {0};

// Cloud variables (bool đơn giản cho 4 relay)
bool livingRoom = false;
bool kitchen    = false;
bool fan        = false;
bool bedroom    = false;

// Khai báo trước handler
void onLivingRoomChange();
void onKitchenChange();
void onFanChange();
void onBedroomChange();

void initProperties() {
  ArduinoCloud.setBoardId(DEVICE_LOGIN_NAME);
  ArduinoCloud.setSecretDeviceKey(DEVICE_KEY);
  ArduinoCloud.addProperty(livingRoom, READWRITE, ON_CHANGE, onLivingRoomChange);
  ArduinoCloud.addProperty(kitchen,    READWRITE, ON_CHANGE, onKitchenChange);
  ArduinoCloud.addProperty(fan,        READWRITE, ON_CHANGE, onFanChange);
  ArduinoCloud.addProperty(bedroom,    READWRITE, ON_CHANGE, onBedroomChange);
}

// Kết nối Cloud sẽ tạo SAU khi đã có SSID/PASS
WiFiConnectionHandler* cloudConn = nullptr;

//khai báo Màn hình OLED / UI
#define SCREEN_WIDTH   128
#define SCREEN_HEIGHT   64
const int I2C_DISPLAY_ADDRESS = 0x3C;
const int SDA_PIN = 21;
const int SCL_PIN = 22;

SSD1306Wire display(I2C_DISPLAY_ADDRESS, SDA_PIN, SCL_PIN);
OLEDDisplayUi ui(&display);

// ------------------ OpenWeatherMap ------------------
OpenWeatherMapCurrentData currentWeather;
OpenWeatherMapCurrent currentClient;

const uint8_t MAX_FORECASTS = 3;
OpenWeatherMapForecastData forecasts[MAX_FORECASTS];
OpenWeatherMapForecast forecastClient;

//key openweathermap + City ID
String OPEN_WEATHER_MAP_APP_ID     = "4f5d1146e4ec48f0f1bf34107e7f53d3";
String OPEN_WEATHER_MAP_LOCATION_ID = "1566319";
String OPEN_WEATHER_MAP_LANGUAGE    = "vi";
const bool IS_METRIC = true;

uint32_t lastWeatherMs = 0;
const uint32_t WEATHER_INTERVAL_MS = 20UL * 60UL * 1000UL; //20 phút
String lastUpdateStr = "--:--";

// khởi tạo WebServer
WebServer server(80);
String htmlHeader = "<!doctype html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
                    "<title>ESP32 HomeAuto</title></head><body style='font-family:Arial,Helvetica,sans-serif;line-height:1.4'>"
                    "<h2>ESP32 HomeAuto</h2>";
String htmlFooter = "<hr><small>ESP32 HomeAuto</small></body></html>";

// khai báo các Nút nhấn của Relay
#define BUTTON_LIVING_ROOM 26 
#define BUTTON_KITCHEN     33 
#define BUTTON_FAN         32
#define BUTTON_BEDROOM      4

volatile bool buttonLivingRoomPressed = false;
volatile bool buttonKitchenPressed    = false;
volatile bool buttonFanPressed        = false;
volatile bool buttonBedroomPressed    = false;
unsigned long lastButtonTime[4] = {0,0,0,0};
const unsigned long DEBOUNCE_MS = 200UL;

IRAM_ATTR void IRAM_handleButtonLivingRoom(){ buttonLivingRoomPressed = true; }
IRAM_ATTR void IRAM_handleButtonKitchen()   { buttonKitchenPressed    = true; }
IRAM_ATTR void IRAM_handleButtonFan()       { buttonFanPressed        = true; }
IRAM_ATTR void IRAM_handleButtonBedroom()   { buttonBedroomPressed    = true; }

const int relayLivingRoom = 12;
const int relayKitchen    = 13;
const int relayFan        = 14;
const int relayBedroom    = 27;

// VC-02
HardwareSerial VC02(2);
const int VC02_RX_PIN = 16;
const int VC02_TX_PIN = 17;
uint16_t lastCommand = 0xFFFF;

//Thời gian (VN)
#define TZ_HOURS 7
#define DST_MIN  0
#define TZ_SEC   (TZ_HOURS*3600)
#define DST_SEC  (DST_MIN*60)

// WiFiManager và SoftAP
WiFiManager wifiManager;
const char* WM_AP_NAME = "ESP32-CONFIG";
const char* WM_AP_PASS = "12345678";

// AP phụ
const char* UI_AP_NAME = "ESP32-HomeAuto";
const char* UI_AP_PASS = "87654321";
bool keepAPAlways = true;  // muốn luôn bật AP cho web UI

// Helpers
static String pad2(int v) { char b[3]; snprintf(b, sizeof(b), "%02d", v); return String(b); }

void drawProgress(OLEDDisplay* d, int pct, const String& label){
  d->clear();
  d->setTextAlignment(TEXT_ALIGN_CENTER);
  d->setFont(ArialMT_Plain_10);
  d->drawString(64, 10, label);
  d->drawProgressBar(2, 28, 124, 10, pct);
  d->display();
}

void updateRelayPin(int pin, bool st, int vpin){
  digitalWrite(pin, st ? HIGH : LOW); 
  switch(vpin) {
    case 0: livingRoom = st; break;
    case 1: kitchen    = st; break;
    case 2: fan        = st; break;
    case 3: bedroom    = st; break;
    default: break;
  }
  Serial.printf("Relay GPIO %d -> %s\n", pin, st?"ON":"OFF");
}

// Cloud change handlers
void onLivingRoomChange() { updateRelayPin(relayLivingRoom, livingRoom, -1); }
void onKitchenChange()    { updateRelayPin(relayKitchen,    kitchen,    -1); }
void onFanChange()        { updateRelayPin(relayFan,        fan,        -1); }
void onBedroomChange()    { updateRelayPin(relayBedroom,    bedroom,    -1); }

// WebServer handlers
void handleRoot(){
  String html = htmlHeader;
  html += "<p>STA IP: " + WiFi.localIP().toString() + "</p>";
  if (WiFi.getMode() & WIFI_MODE_AP) html += "<p>AP  IP: " + WiFi.softAPIP().toString() + " (SSID: " + UI_AP_NAME + ")</p>";
  html += "<p>Relays:</p><ul>";
  html += "<li>Living: "  + String(livingRoom ? "ON"  : "OFF") + " - <a href='/toggle?which=0'>Toggle</a></li>";
  html += "<li>Kitchen: " + String(kitchen    ? "ON"  : "OFF") + " - <a href='/toggle?which=1'>Toggle</a></li>";
  html += "<li>Fan: "     + String(fan        ? "ON"  : "OFF") + " - <a href='/toggle?which=2'>Toggle</a></li>";
  html += "<li>Bedroom: " + String(bedroom    ? "ON"  : "OFF") + " - <a href='/toggle?which=3'>Toggle</a></li>";
  html += "</ul><p><a href='/status'>JSON Status</a></p>";
  html += htmlFooter;
  server.send(200, "text/html", html);
}
void handleToggle(){
  if(!server.hasArg("which")) { server.send(400,"text/plain","Missing param which"); return; }
  int w = server.arg("which").toInt();
  switch (w){
    case 0: livingRoom = !livingRoom; updateRelayPin(relayLivingRoom, livingRoom, 0); break;
    case 1: kitchen    = !kitchen;    updateRelayPin(relayKitchen,    kitchen,    1); break;
    case 2: fan        = !fan;        updateRelayPin(relayFan,        fan,        2); break;
    case 3: bedroom    = !bedroom;    updateRelayPin(relayBedroom,    bedroom,    3); break;
    default: server.send(400,"text/plain","Invalid"); return;
  }
  server.sendHeader("Location","/"); 
  server.send(302,"text/plain","");
}
void handleRelay(){
  if(!server.hasArg("which") || !server.hasArg("action")) {
    server.send(400,"text/plain","Missing which/action");
    return;
  }
  int w = server.arg("which").toInt();
  bool on = (server.arg("action") == "on");
  switch (w){
    case 0: livingRoom = on; updateRelayPin(relayLivingRoom, livingRoom, 0); break;
    case 1: kitchen    = on; updateRelayPin(relayKitchen,    kitchen,    1); break;
    case 2: fan        = on; updateRelayPin(relayFan,        fan,        2); break;
    case 3: bedroom    = on; updateRelayPin(relayBedroom,    bedroom,    3); break;
    default: server.send(400,"text/plain","Invalid"); return;
  }
  server.send(200,"application/json", "{\"ok\":true}");
}
void handleStatus(){
  StaticJsonDocument<256> doc;
  doc["sta_ip"] = WiFi.localIP().toString();
  if (WiFi.getMode() & WIFI_MODE_AP) doc["ap_ip"] = WiFi.softAPIP().toString();
  doc["wifi"] = (WiFi.status() == WL_CONNECTED ? "OK" : "Fail");
  JsonObject r = doc.createNestedObject("relays");
  r["living"]  = livingRoom;
  r["kitchen"] = kitchen;
  r["fan"]     = fan;
  r["bedroom"] = bedroom;
  String out; 
  serializeJson(doc, out);
  server.send(200, "application/json", out);
}

// UI frames
void drawDateTime(OLEDDisplay *d, OLEDDisplayUiState* s, int16_t x, int16_t y){
  time_t t = time(nullptr);
  struct tm ti;
  localtime_r(&t, &ti);

  d->setTextAlignment(TEXT_ALIGN_CENTER);
  d->setFont(ArialMT_Plain_10);
  String dateStr = String("T") + String((ti.tm_wday == 0 ? 8 : ti.tm_wday + 1 - 1)) + ", " +
                   pad2(ti.tm_mday) + "/" + pad2(ti.tm_mon + 1) + "/" + String(ti.tm_year + 1900);
  d->drawString(64 + x, 5 + y, dateStr);

  d->setFont(ArialMT_Plain_24);
  String timeStr = pad2(ti.tm_hour) + ":" + pad2(ti.tm_min) + ":" + pad2(ti.tm_sec);
  d->drawString(64 + x, 20 + y, timeStr);
}
void drawCurrentWeather(OLEDDisplay *d, OLEDDisplayUiState* s, int16_t x, int16_t y){
  d->setTextAlignment(TEXT_ALIGN_CENTER);
  d->setFont(ArialMT_Plain_10);
  d->drawString(64 + x, 40 + y, currentWeather.description);

  d->setTextAlignment(TEXT_ALIGN_LEFT);
  d->setFont(ArialMT_Plain_24);
  String temp = String(currentWeather.temp, 1) + (IS_METRIC ? "°C" : "°F");
  d->drawString(60 + x, 8 + y, temp);

  d->setTextAlignment(TEXT_ALIGN_CENTER);
  d->setFont(Meteocons_Plain_36);
  d->drawString(32 + x, 0 + y, currentWeather.iconMeteoCon);
}
void drawForecastDetails(OLEDDisplay *d, int x, int y, int idx){
  time_t ts = forecasts[idx].observationTime;
  struct tm ti;
  localtime_r(&ts, &ti);
  d->setTextAlignment(TEXT_ALIGN_CENTER);
  d->setFont(ArialMT_Plain_10);
  d->drawString(x + 20, y, String("T") + String((ti.tm_wday == 0 ? 8 : ti.tm_wday + 1 - 1)));
  d->setFont(Meteocons_Plain_21);
  d->drawString(x + 20, y + 12, forecasts[idx].iconMeteoCon);
  d->setFont(ArialMT_Plain_10);
  String t = String(forecasts[idx].temp, 0) + (IS_METRIC ? "°C" : "°F");
  d->drawString(x + 20, y + 34, t);
  d->setTextAlignment(TEXT_ALIGN_LEFT);
}
void drawForecast(OLEDDisplay *d, OLEDDisplayUiState* s, int16_t x, int16_t y){
  drawForecastDetails(d, x + 0,  y, 0);
  drawForecastDetails(d, x + 44, y, 1);
  drawForecastDetails(d, x + 88, y, 2);
}
void drawHeaderOverlay(OLEDDisplay *d, OLEDDisplayUiState* s){
  d->drawHorizontalLine(0, 52, 128);
  time_t t = time(nullptr);
  struct tm ti;
  localtime_r(&t, &ti);
  String hhmm = pad2(ti.tm_hour) + ":" + pad2(ti.tm_min);
  d->setColor(WHITE);
  d->setFont(ArialMT_Plain_10);
  d->setTextAlignment(TEXT_ALIGN_LEFT);
  d->drawString(0, 54, hhmm);
  d->setTextAlignment(TEXT_ALIGN_RIGHT);
  String temp = String(currentWeather.temp, 1) + (IS_METRIC ? "°C" : "°F");
  d->drawString(128, 54, temp);
}
//vẽ tile ON/OFF 2x2 trên OLED
static void drawRelayTile(OLEDDisplay* d, int16_t x, int16_t y, const char* label, bool on){
  const int w = 62, h = 24;
  d->drawRect(x, y, w, h);
  if (on) {
    d->fillRect(x + 1, y + 1, w - 2, h - 2);
    d->setColor(BLACK);
  } else {
    d->setColor(WHITE);
  }
  d->setTextAlignment(TEXT_ALIGN_CENTER);
  d->setFont(ArialMT_Plain_10);
  d->drawString(x + w/2, y + 4, label);
  d->setFont(ArialMT_Plain_16);
  d->drawString(x + w/2, y + 10, on ? "ON" : "OFF");
  d->setColor(WHITE);
}
void drawRelaysStatus(OLEDDisplay *d, OLEDDisplayUiState* s, int16_t x, int16_t y){
  drawRelayTile(d, x +   0, y +  0, "Living",  livingRoom);
  drawRelayTile(d, x +  64, y +  0, "Kitchen", kitchen);
  drawRelayTile(d, x +   0, y + 26, "Fan",     fan);
  drawRelayTile(d, x +  64, y + 26, "Bedroom", bedroom);
}

FrameCallback frames[] = {
  drawDateTime,
  drawCurrentWeather,
  drawForecast,
  drawRelaysStatus
};
int numberOfFrames = 4;
OverlayCallback overlays[] = { drawHeaderOverlay };
int numberOfOverlays = 1;

// Weather update
void updateWeatherNow(OLEDDisplay* d){
  drawProgress(d, 10, "Sync time...");
  // thời gian đã config ở setup

  drawProgress(d, 35, "Get weather...");
  currentClient.setMetric(IS_METRIC);
  currentClient.setLanguage(OPEN_WEATHER_MAP_LANGUAGE);
  currentClient.updateCurrentById(&currentWeather, OPEN_WEATHER_MAP_APP_ID, OPEN_WEATHER_MAP_LOCATION_ID);

  drawProgress(d, 70, "Get forecast...");
  forecastClient.setMetric(IS_METRIC);
  forecastClient.setLanguage(OPEN_WEATHER_MAP_LANGUAGE);
  uint8_t allowedHours[] = {12};
  forecastClient.setAllowedHours(allowedHours, sizeof(allowedHours));
  forecastClient.updateForecastsById(forecasts, OPEN_WEATHER_MAP_APP_ID, OPEN_WEATHER_MAP_LOCATION_ID, MAX_FORECASTS);

  drawProgress(d, 100, "Done");
  delay(350);

  time_t t = time(nullptr);
  struct tm ti;
  localtime_r(&t, &ti);
  lastUpdateStr = pad2(ti.tm_hour) + ":" + pad2(ti.tm_min);
  lastWeatherMs = millis();
}

// VC-02 helpers
void turnOnAll() {
  livingRoom = kitchen = fan = bedroom = true;
  updateRelayPin(relayLivingRoom, true, 0);
  updateRelayPin(relayKitchen,    true, 1);
  updateRelayPin(relayFan,        true, 2);
  updateRelayPin(relayBedroom,    true, 3);
}
void turnOffAll() {
  livingRoom = kitchen = fan = bedroom = false;
  updateRelayPin(relayLivingRoom, false, 0);
  updateRelayPin(relayKitchen,    false, 1);
  updateRelayPin(relayFan,        false, 2);
  updateRelayPin(relayBedroom,    false, 3);
}
void turnOnAllLights() {
  livingRoom = kitchen = bedroom = true;
  updateRelayPin(relayLivingRoom, true, 0);
  updateRelayPin(relayKitchen,    true, 1);
  updateRelayPin(relayBedroom,    true, 3);
}
void turnOffAllLights() {
  livingRoom = kitchen = bedroom = false;
  updateRelayPin(relayLivingRoom, false, 0);
  updateRelayPin(relayKitchen,    false, 1);
  updateRelayPin(relayBedroom,    false, 3);
}

void handleCommand(byte highByte, byte lowByte){
  // Bỏ khung rác (0xFF) và 0x0000
  if ((highByte == 0xFF) || (lowByte == 0xFF)) return;
  uint16_t cmd = (uint16_t(highByte) << 8) | lowByte;
  if (cmd == 0x0000) return;
  if (cmd == lastCommand) return;
  lastCommand = cmd;

  Serial.printf("VC02 cmd: 0x%04X\n", cmd);
  switch (cmd) {
    // Living room
    case 0x10A0: livingRoom = true;  updateRelayPin(relayLivingRoom, true,  0); break;
    case 0x10A1: livingRoom = false; updateRelayPin(relayLivingRoom, false, 0); break;

    // Fan
    case 0x20C0: fan = true;         updateRelayPin(relayFan,        true,  2); break;
    case 0x20C1: fan = false;        updateRelayPin(relayFan,        false, 2); break;

    // Bedroom
    case 0x30B0: bedroom = true;     updateRelayPin(relayBedroom,    true,  3); break;
    case 0x30B1: bedroom = false;    updateRelayPin(relayBedroom,    false, 3); break;

    // Kitchen
    case 0x40B0: kitchen = true;     updateRelayPin(relayKitchen,    true,  1); break;
    case 0x40B1: kitchen = false;    updateRelayPin(relayKitchen,    false, 1); break;

    // All on/off
    case 0x25D0: turnOnAll();  break;
    case 0x70E1: turnOffAll(); break;

    // Only lights
    case 0x50A0: turnOnAllLights();  break;
    case 0x50A1: turnOffAllLights(); break;

    // Optional: tắt quạt
    case 0x60A0: fan = false; updateRelayPin(relayFan, false, 2); break;

    default: Serial.println("Unknown VC02 command"); break;
  }
}

//Time
static void ensureTimeIsValid() {
  struct tm ti;
  if (!getLocalTime(&ti)) {
    configTime(TZ_SEC, DST_SEC, "pool.ntp.org", "time.google.com", "time.windows.com");
    uint32_t t0 = millis();
    while (!getLocalTime(&ti) && millis() - t0 < 12000) { delay(200); }
  }
}

void startWebServer(){
  server.on("/", handleRoot);
  server.on("/toggle", handleToggle);
  server.on("/relay", HTTP_POST, handleRelay);
  server.on("/status", handleStatus);
  server.begin();
}

void startSoftAPForUI(){
  // AP riêng cho web UI (không captive portal, không DNS chặn gì cả)
  if (!keepAPAlways) return;
  WiFi.softAP(UI_AP_NAME, UI_AP_PASS);
  Serial.print("AP for UI started. AP IP: "); Serial.println(WiFi.softAPIP());
}

// SETUP / LOOP
void setup(){
  Serial.begin(115200);
  delay(50);
  Serial.println("\n=== ESP32 HomeAuto + ThingPulse UI (Arduino IoT Cloud) ===");

  // SPIFFS
  SPIFFS.begin(true);

  // OLED
  display.init();
  display.clear();
  display.display();
  display.setFont(ArialMT_Plain_10);
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  display.setContrast(255);
  display.flipScreenVertically();

  // Relay mặc định OFF
  pinMode(relayLivingRoom, OUTPUT); digitalWrite(relayLivingRoom, LOW);
  pinMode(relayKitchen,    OUTPUT); digitalWrite(relayKitchen,    LOW);
  pinMode(relayFan,        OUTPUT); digitalWrite(relayFan,        LOW);
  pinMode(relayBedroom,    OUTPUT); digitalWrite(relayBedroom,    LOW);

  // Buttons
  pinMode(BUTTON_LIVING_ROOM, INPUT_PULLUP);
  pinMode(BUTTON_KITCHEN,     INPUT_PULLUP);
  pinMode(BUTTON_FAN,         INPUT_PULLUP);
  pinMode(BUTTON_BEDROOM,     INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(BUTTON_LIVING_ROOM), IRAM_handleButtonLivingRoom, FALLING);
  attachInterrupt(digitalPinToInterrupt(BUTTON_KITCHEN),     IRAM_handleButtonKitchen,    FALLING);
  attachInterrupt(digitalPinToInterrupt(BUTTON_FAN),         IRAM_handleButtonFan,        FALLING);
  attachInterrupt(digitalPinToInterrupt(BUTTON_BEDROOM),     IRAM_handleButtonBedroom,    FALLING);

  // VC-02 serial: set buffer TRƯỚC khi begin()
  VC02.setRxBufferSize(256);
  VC02.begin(9600, SERIAL_8N1, VC02_RX_PIN, VC02_TX_PIN);
  Serial.println("VC-02 serial initialized");

  // Wi-Fi base config
  WiFi.persistent(false);
  WiFi.setSleep(false); // giữ kết nối ổn định

  // WiFiManager: chỉ dùng để cấu hình lần đầu / khi mất cấu hình
  wifiManager.setDebugOutput(true);
  if (!wifiManager.autoConnect(WM_AP_NAME, WM_AP_PASS)) {
    Serial.println("WiFi config failed.");
  }

  Serial.print("SSID: "); Serial.println(WiFi.SSID());
  Serial.print("IP: ");   Serial.println(WiFi.localIP());
  // KHÔNG giữ captive portal của WiFiManager sau khi đã kết nối

  // NTP trước khi vào Cloud
  configTime(TZ_SEC, DST_SEC, "pool.ntp.org", "time.google.com", "time.windows.com");
  struct tm ti;
  uint32_t t0 = millis();
  while (!getLocalTime(&ti) && millis() - t0 < 15000) { delay(200); }
  if (getLocalTime(&ti)) Serial.println("Time synced ✓");
  else                   Serial.println("Time sync failed, will retry later.");

  // Lấy SSID/PASS từ WiFiManager để truyền Cloud
  String wifiSSID = wifiManager.getWiFiSSID();
  String wifiPass = wifiManager.getWiFiPass();
  if (wifiSSID.length() > 0) {
    wifiSSID.toCharArray(SSID, sizeof(SSID));
    wifiPass.toCharArray(PASS, sizeof(PASS));
  }

  // Arduino IoT Cloud
  initProperties();
  cloudConn = new WiFiConnectionHandler(SSID, PASS);
  ArduinoCloud.begin(*cloudConn);
  setDebugMessageLevel(2);
  ArduinoCloud.printDebugInfo();

  // WebServer
  startWebServer();

  // UI ThingPulse
  ui.setTargetFPS(30);
  ui.setActiveSymbol(activeSymbole);
  ui.setInactiveSymbol(inactiveSymbole);
  ui.setIndicatorPosition(BOTTOM);
  ui.setIndicatorDirection(LEFT_RIGHT);
  ui.setFrameAnimation(SLIDE_LEFT);
  ui.setFrames(frames, numberOfFrames);
  ui.setOverlays(overlays, numberOfOverlays);
  ui.enableAutoTransition();
  ui.setTimePerFrame(7000);
  ui.setTimePerTransition(450);
  ui.init();

  // Thời tiết lần đầu
  updateWeatherNow(&display);

  // BẬT AP riêng cho web UI (sau khi đã sync time/Cloud)
  startSoftAPForUI();
}

void loop(){
  ArduinoCloud.update();
  server.handleClient();

  unsigned long now = millis();

  // Debounce buttons
  if (buttonLivingRoomPressed){
    buttonLivingRoomPressed = false;
    if (now - lastButtonTime[0] > DEBOUNCE_MS){
      lastButtonTime[0] = now;
      livingRoom = !livingRoom;
      updateRelayPin(relayLivingRoom, livingRoom, 0);
    }
  }
  if (buttonKitchenPressed){
    buttonKitchenPressed = false;
    if (now - lastButtonTime[1] > DEBOUNCE_MS){
      lastButtonTime[1] = now;
      kitchen = !kitchen;
      updateRelayPin(relayKitchen, kitchen, 1);
    }
  }
  if (buttonFanPressed){
    buttonFanPressed = false;
    if (now - lastButtonTime[2] > DEBOUNCE_MS){
      lastButtonTime[2] = now;
      fan = !fan;
      updateRelayPin(relayFan, fan, 2);
    }
  }
  if (buttonBedroomPressed){
    buttonBedroomPressed = false;
    if (now - lastButtonTime[3] > DEBOUNCE_MS){
      lastButtonTime[3] = now;
      bedroom = !bedroom;
      updateRelayPin(relayBedroom, bedroom, 3);
    }
  }

  // VC-02: đọc khung 2 byte an toàn
  while (VC02.available() >= 2){
    byte hb = VC02.read();
    byte lb = VC02.read();
    handleCommand(hb, lb);
  }

  // Cập nhật thời tiết theo chu kỳ
  if (now - lastWeatherMs >= WEATHER_INTERVAL_MS && ui.getUiState()->frameState == FIXED){
    updateWeatherNow(&display);
  }

  // Reconnect Wi-Fi & Cloud
  if (WiFi.status() != WL_CONNECTED) {
    static uint32_t lastWiFiTry = 0;
    if (now - lastWiFiTry > 5000) {
      lastWiFiTry = now;
      Serial.printf("WiFi lost, trying reconnect... RSSI last=%d\n", WiFi.RSSI());
      // Thử kết nối lại nhanh: WiFiManager sẽ mở portal nếu cần
      wifiManager.autoConnect(WM_AP_NAME, WM_AP_PASS);
      ensureTimeIsValid(); // giữ time hợp lệ cho TLS
    }
  }

  if (!ArduinoCloud.connected()) {
    static uint32_t lastCloudTry = 0;
    if (now - lastCloudTry > 5000) {
      lastCloudTry = now;
      Serial.printf("Cloud not connected, WiFi: %d, RSSI: %d\n", WiFi.status(), WiFi.RSSI());
      ensureTimeIsValid();
      // ArduinoCloud.update() sẽ tự lo reconnect nếu vẫn rớt dai dẳng có thể gọi lại begin()
      // ArduinoCloud.begin(*cloudConn);
    }
  }

  // Cập nhật UI mượt
  int remain = ui.update();
  if (remain > 0) delay(remain);
}
