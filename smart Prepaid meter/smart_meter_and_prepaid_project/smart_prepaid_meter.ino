// Smart prepaid meter, revision 2
// ESP32, PZEM-004T v3, relay module (active low), 16x2 I2C LCD, SD card
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <PZEM004Tv30.h>
#include <LiquidCrystal_I2C.h>
#include <Wire.h>
#include <SPI.h>
#include <SD.h>
#include <time.h>
#include "config.h"

const int RELAY_LOAD = 27, RELAY_SPARE = 33;    // GPIO 28 does not exist on this chip
const int SD_CS = 5;
PZEM004Tv30 pzem(Serial2, 25, 26);
LiquidCrystal_I2C lcd(0x27, 16, 2);
Preferences store;

float volts, amps, watts, kwh;       // PZEM energy is already in kWh
bool  sensorOk = false, sdOk = false;
bool  allowed = true;                // last on/off command from the server
bool  relayOn = false;
double credit = 0;                   // kWh left
float lastKwh = 0, savedCredit = 0;
unsigned long tRead, tScreen, tLog, tPoll;
bool page = false;

void setRelay(bool on) {
  relayOn = on;
  digitalWrite(RELAY_LOAD, on ? LOW : HIGH);
}

void saveState() {
  store.putFloat("credit", (float)credit);
  store.putFloat("kwh", lastKwh);
  savedCredit = credit;
}

void readMeter() {
  volts = pzem.voltage(); amps = pzem.current(); watts = pzem.power(); kwh = pzem.energy();
  sensorOk = !(isnan(volts) || isnan(amps) || isnan(watts) || isnan(kwh));
  if (!sensorOk) return;
  float used = kwh - lastKwh;
  if (used < 0) used = kwh;                     // the PZEM counter was reset
  lastKwh = kwh;
  credit -= used;
  if (credit < 0) credit = 0;
  // Flash wears out, so save every 0.05 kWh and once when credit runs out
  if (savedCredit - credit >= 0.05 || (credit == 0 && savedCredit > 0)) saveState();
}

void topUp(float amount) {
  if (!(amount > 0 && amount <= 1000)) return;
  credit += amount;
  saveState();
}

// Supply is on only when there is credit, the server allows it and the meter can be read
void decide() {
  bool want = allowed && sensorOk && credit > 0;
  if (want != relayOn) setRelay(want);
}

String stamp() {
  time_t now = time(nullptr);
  if (now < 1700000000) return "";              // clock not set yet
  struct tm t; gmtime_r(&now, &t);
  char s[24]; strftime(s, sizeof(s), "%Y-%m-%dT%H:%M:%SZ", &t);
  return String(s);
}

void screen() {
  char a[17], b[17];
  if (!sensorOk)      { snprintf(a, 17, "%-16s", "Meter not read"); snprintf(b, 17, "%-16s", "Supply off"); }
  else if (page)      { snprintf(a, 17, "%5.1fV %6.2fA  ", volts, amps); snprintf(b, 17, "%7.1fW %5s", watts, relayOn ? "ON" : "OFF"); }
  else                { snprintf(a, 17, "Left %8.2fkWh", credit); snprintf(b, 17, "Used %8.2fkWh", kwh); }
  page = !page;
  lcd.setCursor(0, 0); lcd.print(a);
  lcd.setCursor(0, 1); lcd.print(b);
}

void logRow() {
  if (!sdOk || !sensorOk) return;
  File f = SD.open("/powerlog.csv", FILE_APPEND);
  if (!f) return;
  f.printf("%s,%.1f,%.3f,%.1f,%.3f,%.3f,%d\n", stamp().c_str(), volts, amps, watts, kwh, credit, relayOn);
  f.close();
}

void post() {
  if (!sensorOk || WiFi.status() != WL_CONNECTED) return;
  WiFiClientSecure net; net.setCACert(ROOT_CA);
  HTTPClient http; http.setTimeout(4000);
  if (!http.begin(net, API_SEND)) return;
  http.addHeader("Content-Type", "application/json");
  JsonDocument d;
  d["voltage"] = volts; d["current"] = amps; d["power"] = watts; d["energy"] = kwh;
  d["credit"] = credit; d["time_stamp"] = stamp(); d["relay_state"] = relayOn ? "on" : "off";
  String body; serializeJson(d, body);
  http.POST(body);
  http.end();
}

void poll() {
  if (WiFi.status() != WL_CONNECTED) return;    // keep the last command while offline
  WiFiClientSecure net; net.setCACert(ROOT_CA);
  HTTPClient http; http.setTimeout(4000);
  if (!http.begin(net, API_MODE)) return;
  if (http.GET() == HTTP_CODE_OK) {
    String s = http.getString(); s.trim();
    if (s == "true") allowed = true;
    else if (s == "false") allowed = false;
    else {
      JsonDocument d;
      if (!deserializeJson(d, s) && d["status"].is<const char *>()) {
        String v = d["status"].as<const char *>();
        if (v == "on" || v == "true") allowed = true;
        if (v == "off" || v == "false") allowed = false;
      }
    }
  }
  http.end();
}

void setup() {
  digitalWrite(RELAY_LOAD, HIGH); digitalWrite(RELAY_SPARE, HIGH);   // set the level first so the relay never clicks on at boot
  pinMode(RELAY_LOAD, OUTPUT); pinMode(RELAY_SPARE, OUTPUT);
  Serial.begin(115200);
  Wire.begin(21, 22); lcd.init(); lcd.backlight();
  store.begin("meter", false);
  credit = store.getFloat("credit", 0);
  lastKwh = store.getFloat("kwh", 0);
  savedCredit = credit;
  sdOk = SD.begin(SD_CS);
  if (sdOk && !SD.exists("/powerlog.csv")) {
    File f = SD.open("/powerlog.csv", FILE_WRITE);
    if (f) { f.println("time_utc,voltage_V,current_A,power_W,energy_kWh,credit_kWh,relay"); f.close(); }
  }
  WiFi.begin(WIFI_SSID, WIFI_PASS);             // connects in the background, metering does not wait
  configTime(0, 0, "pool.ntp.org");
}

void loop() {
  unsigned long now = millis();
  if (now - tRead >= 1000)    { tRead = now; readMeter(); decide(); }
  if (now - tScreen >= 3000)  { tScreen = now; screen(); }
  if (now - tLog >= 10000)    { tLog = now; logRow(); post(); }
  if (now - tPoll >= 5000)    { tPoll = now; poll(); decide(); }
  // Bench top-up over USB: type TOPUP 5. A real meter must check a signed token here.
  if (Serial.available()) {
    String s = Serial.readStringUntil('\n');
    if (s.startsWith("TOPUP ")) { topUp(s.substring(6).toFloat()); decide(); }
  }
}
