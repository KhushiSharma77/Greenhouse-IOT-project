/*
 * ================================================================
 *  GreenWatch — Mini Smart Greenhouse Monitor
 *  Hardware : ESP8266 (NodeMCU / Wemos D1 Mini)
 *  Sensors  : DHT11 (temp + humidity), Resistive Soil Moisture
 *  Display  : Optional 16×2 I2C LCD
 * ================================================================
 *
 *  WIRING:
 *  ─────────────────────────────────────────────
 *  DHT11        DATA → D4 (GPIO2)  | VCC → 3.3V | GND → GND
 *  Soil Sensor  AOUT → A0          | VCC → 3.3V | GND → GND
 *  LCD (I2C)    SDA  → D2 (GPIO4)  | SCL → D1 (GPIO5) | VCC → 5V | GND → GND
 *
 *  LIBRARIES TO INSTALL (Arduino IDE > Manage Libraries):
 *  ─────────────────────────────────────────────
 *  - DHT sensor library  (Adafruit)
 *  - Adafruit Unified Sensor
 *  - LiquidCrystal_I2C   (Frank de Brabander)
 *  - ArduinoJson          (Benoit Blanchon)  v6+
 *  - ESP8266WiFi          (built-in with ESP8266 board package)
 *
 *  SETUP:
 *  1. Fill in your WiFi credentials and server URL below.
 *  2. Copy your API key from the GreenWatch dashboard.
 *  3. Flash to your ESP8266 and open Serial Monitor at 115200.
 * ================================================================
 */

#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClientSecure.h>
#include <DHT.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>

// ── USER CONFIG ─────────────────────────────────────────
const char* WIFI_SSID     = "YOUR_WIFI_SSID";
const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";

// Your Render deployment URL (no trailing slash)
const char* SERVER_URL    = "https://YOUR-APP.onrender.com";
const char* API_KEY       = "YOUR_API_KEY_FROM_DASHBOARD";

// How often to read + send (milliseconds)
const unsigned long SEND_INTERVAL_MS = 30000;  // 30 seconds

// Alert thresholds
const float TEMP_ALERT_THRESHOLD  = 35.0;   // °C
const int   SOIL_DRY_THRESHOLD    = 700;    // raw ADC (0–1023); higher = drier
const int   SOIL_MOIST_THRESHOLD  = 400;    // below this = Wet

// ── PIN CONFIG ──────────────────────────────────────────
#define DHT_PIN     D4      // GPIO2
#define DHT_TYPE    DHT11
#define SOIL_PIN    A0

// ── LCD CONFIG ──────────────────────────────────────────
// Set USE_LCD false if you don't have an LCD wired up
#define USE_LCD         true
#define LCD_I2C_ADDR    0x27   // Try 0x3F if 0x27 doesn't work
#define LCD_COLS        16
#define LCD_ROWS        2

// ── GLOBALS ─────────────────────────────────────────────
DHT dht(DHT_PIN, DHT_TYPE);
#if USE_LCD
  LiquidCrystal_I2C lcd(LCD_I2C_ADDR, LCD_COLS, LCD_ROWS);
#endif

unsigned long lastSend = 0;
bool wifiOk = false;

// ── SETUP ────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println(F("\n\n=== GreenWatch Greenhouse Monitor ==="));

  dht.begin();

  #if USE_LCD
    Wire.begin(D2, D1);   // SDA, SCL
    lcd.init();
    lcd.backlight();
    lcd.setCursor(0, 0); lcd.print(F("GreenWatch v1.0 "));
    lcd.setCursor(0, 1); lcd.print(F("Connecting WiFi."));
  #endif

  connectWiFi();
}

// ── MAIN LOOP ────────────────────────────────────────────
void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println(F("[WiFi] Disconnected. Reconnecting..."));
    connectWiFi();
  }

  unsigned long now = millis();
  if (now - lastSend >= SEND_INTERVAL_MS || lastSend == 0) {
    lastSend = now;
    readAndSend();
  }
}

// ── CONNECT WIFI ─────────────────────────────────────────
void connectWiFi() {
  Serial.print(F("[WiFi] Connecting to "));
  Serial.println(WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 40) {
    delay(500);
    Serial.print('.');
    attempts++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    wifiOk = true;
    Serial.println();
    Serial.print(F("[WiFi] Connected! IP: "));
    Serial.println(WiFi.localIP());
    #if USE_LCD
      lcd.setCursor(0, 1); lcd.print(F("WiFi OK!        "));
    #endif
    delay(1000);
  } else {
    wifiOk = false;
    Serial.println(F("\n[WiFi] FAILED. Will retry."));
    #if USE_LCD
      lcd.setCursor(0, 1); lcd.print(F("WiFi FAILED!    "));
    #endif
  }
}

// ── READ SENSORS & SEND ──────────────────────────────────
void readAndSend() {
  // ── Read DHT11 ──
  float humidity    = dht.readHumidity();
  float temperature = dht.readTemperature();

  if (isnan(humidity) || isnan(temperature)) {
    Serial.println(F("[DHT11] Read failed! Check wiring."));
    #if USE_LCD
      lcd.setCursor(0, 0); lcd.print(F("DHT11 Error!    "));
    #endif
    return;
  }

  // ── Read Soil ──
  int soilRaw = analogRead(SOIL_PIN);

  // Determine status strings
  String soilStatus;
  bool   soilAlert = false;
  bool   tempAlert = temperature > TEMP_ALERT_THRESHOLD;

  if (soilRaw > SOIL_DRY_THRESHOLD) {
    soilStatus = "Dry";
    soilAlert  = true;
  } else if (soilRaw > SOIL_MOIST_THRESHOLD) {
    soilStatus = "Moist";
  } else {
    soilStatus = "Wet";
  }

  // ── Serial output ──
  Serial.println(F("─────────────────────────────"));
  Serial.printf("[Sensor] Temp: %.1f°C  Humidity: %.1f%%  Soil: %d (%s)\n",
                temperature, humidity, soilRaw, soilStatus.c_str());
  if (tempAlert) Serial.println(F("  ⚠ TEMPERATURE ALERT!"));
  if (soilAlert) Serial.println(F("  ⚠ SOIL DRY ALERT!"));

  // ── Update LCD ──
  #if USE_LCD
    updateLCD(temperature, humidity, soilRaw, soilStatus, tempAlert, soilAlert);
  #endif

  // ── Send to server ──
  if (WiFi.status() == WL_CONNECTED) {
    sendToServer(temperature, humidity, soilRaw);
  } else {
    Serial.println(F("[HTTP] Skipped — no WiFi"));
  }
}

// ── UPDATE LCD ───────────────────────────────────────────
#if USE_LCD
void updateLCD(float temp, float hum, int soil, String soilStatus,
               bool tempAlert, bool soilAlert) {
  lcd.clear();

  // Row 0: temperature and humidity
  lcd.setCursor(0, 0);
  char row0[17];
  snprintf(row0, sizeof(row0), "T:%.1fC H:%.0f%%  ", temp, hum);
  lcd.print(row0);

  // Row 1: soil status or alerts
  lcd.setCursor(0, 1);
  if (tempAlert && soilAlert) {
    lcd.print(F("!TEMP+SOIL ALERT"));
  } else if (tempAlert) {
    lcd.print(F("! HIGH TEMP !   "));
  } else if (soilAlert) {
    lcd.print(F("! WATER PLANT ! "));
  } else {
    char row1[17];
    snprintf(row1, sizeof(row1), "Soil:%d %s  ", soil, soilStatus.c_str());
    lcd.print(row1);
  }
}
#endif

// ── HTTP POST TO SERVER ──────────────────────────────────
void sendToServer(float temperature, float humidity, int soilMoisture) {
  String endpoint = String(SERVER_URL) + "/api/data";

  // Build JSON body
  StaticJsonDocument<200> doc;
  doc["temperature"]  = temperature;
  doc["humidity"]     = humidity;
  doc["soil_moisture"] = soilMoisture;

  String body;
  serializeJson(doc, body);

  Serial.print(F("[HTTP] POST → "));
  Serial.println(endpoint);
  Serial.print(F("[HTTP] Body: "));
  Serial.println(body);

  // Use WiFiClientSecure for HTTPS (Render uses HTTPS by default)
  WiFiClientSecure client;
  client.setInsecure();   // Skip certificate validation (fine for hobby projects)
                          // For production, load the server's CA cert instead.
  HTTPClient http;

  if (!http.begin(client, endpoint)) {
    Serial.println(F("[HTTP] begin() failed"));
    return;
  }

  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-API-Key", API_KEY);

  int httpCode = http.POST(body);

  if (httpCode > 0) {
    Serial.printf("[HTTP] Response code: %d\n", httpCode);
    String resp = http.getString();
    Serial.print(F("[HTTP] Response: "));
    Serial.println(resp);

    if (httpCode == 201) {
      Serial.println(F("[HTTP] Data saved successfully ✓"));
    }
  } else {
    Serial.printf("[HTTP] Error: %s\n", HTTPClient::errorToString(httpCode).c_str());
  }

  http.end();
}
