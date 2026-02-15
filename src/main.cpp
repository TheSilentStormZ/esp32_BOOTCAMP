/*
 * ESP32 Sensor MQTT Publisher
 *
 * Reads a Hall-effect water flow sensor (interrupt-based),
 * a DS18B20 temperature sensor, generates mock pressure data,
 * and publishes JSON telemetry to an MQTT broker every second.
 *
 * Hardware:
 *   - Hall-effect flow sensor on FLOW_SENSOR_PIN (GPIO 27)
 *   - DS18B20 temperature sensor on TEMP_SENSOR_PIN (GPIO 25)
 *     with 4.7kΩ pull-up resistor on data line
 *
 * Libraries:
 *   WiFi, PubSubClient, OneWire, DallasTemperature, ArduinoJson
 */

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <ArduinoJson.h>

// ─── Enable/Disable MQTT ────────────────────────────────────────────────────
#define ENABLE_MQTT 1   // Set to 1 to enable WiFi/MQTT, 0 for serial monitor only

// ─── Credentials & broker config ────────────────────────────────────────────
#define CREDENTIALS_CONFIGURED 1

static const char* WIFI_SSID     = "Fesfes";
static const char* WIFI_PASSWORD = "tpsappas1";
static const char* MQTT_BROKER   = "7ebd6f06ccae49478ac407523133bf18.s1.eu.hivemq.cloud";
static const uint16_t MQTT_PORT  = 8883;  // TLS port
static const char* MQTT_USER     = "ESP32_BOOTCAMP";
static const char* MQTT_PASS     = "0192837465nN";
static const char* MQTT_CLIENT   = "esp32-reactor1";
static const char* MQTT_TOPIC    = "factory/reactor1/sensors";

#if ENABLE_MQTT && !CREDENTIALS_CONFIGURED
  #error "Set your WiFi/MQTT credentials above, then change CREDENTIALS_CONFIGURED to 1"
#endif

// ─── Pin definitions ────────────────────────────────────────────────────────
static const uint8_t FLOW_SENSOR_PIN = 27;   // Hall-effect flow sensor
static const uint8_t TEMP_SENSOR_PIN = 25;    // DS18B20 data (4.7kΩ pull-up)

// ─── Timing ─────────────────────────────────────────────────────────────────
static const unsigned long PUBLISH_INTERVAL_MS  = 1000;   // 1 second
static const unsigned long WIFI_RETRY_COOLDOWN  = 15000;  // ms between reconnect attempts
static const unsigned long MQTT_RETRY_COOLDOWN  = 5000;   // ms between reconnect attempts

// ─── Flow sensor calibration ────────────────────────────────────────────────
static const float FLOW_CALIBRATION_FACTOR = 7.5f;  // pulses/sec per L/min

// ─── Forward declarations ───────────────────────────────────────────────────
void  connectWiFi();
void  connectMQTT();
float readFlow(unsigned long elapsedMs);
float readTemperature();
float generateMockPressure(float flowRate, float temperature);
float computePH(float flowRate, float temperature);
bool  detectAnomaly(float flow, float temp, float pressure, float ph);
void  publishData();
float round2(float value);
void  IRAM_ATTR flowPulseISR();

// ─── Global objects ─────────────────────────────────────────────────────────
WiFiClientSecure wifiClient;  // Secure client for TLS
PubSubClient mqttClient(wifiClient);
OneWire      oneWireBus(TEMP_SENSOR_PIN);
DallasTemperature tempSensors(&oneWireBus);

// ─── Flow sensor ISR variable ───────────────────────────────────────────────
volatile unsigned long pulseCount = 0;

// ─── Timing state ───────────────────────────────────────────────────────────
unsigned long lastPublishTime    = 0;
unsigned long lastWiFiAttempt    = 0;
unsigned long lastMQTTAttempt    = 0;
bool          initialConnect     = true;   // allow blocking on first boot

// ─── Latest readings ────────────────────────────────────────────────────────
float currentFlowRate    = 0.0f;  // L/min
float currentTemperature = 0.0f;  // °C
float currentPressure    = 0.0f;  // bar
float currentPH          = 7.0f;  // pH
bool  currentAnomaly     = false; // anomaly flag

// ═════════════════════════════════════════════════════════════════════════════
//  ISR – called on every rising edge from the flow sensor
// ═════════════════════════════════════════════════════════════════════════════
void IRAM_ATTR flowPulseISR() {
    pulseCount++;
}

// ═════════════════════════════════════════════════════════════════════════════
//  WiFi  (blocking only on first boot; non-blocking reconnect in loop)
// ═════════════════════════════════════════════════════════════════════════════
void connectWiFi() {
#if !ENABLE_MQTT
    return;  // Skip WiFi when MQTT is disabled
#endif
    if (WiFi.status() == WL_CONNECTED) return;

    unsigned long now = millis();

    // ── First boot: blocking connect with timeout ───────────────────────────
    if (initialConnect) {
        Serial.printf("[WiFi] Connecting to %s ", WIFI_SSID);
        WiFi.mode(WIFI_STA);
        WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

        unsigned long start = millis();
        while (WiFi.status() != WL_CONNECTED) {
            if (millis() - start > WIFI_RETRY_COOLDOWN) {
                Serial.println("\n[WiFi] Initial connection timeout");
                initialConnect = false;
                lastWiFiAttempt = millis();
                return;
            }
            Serial.print(".");
            delay(500);
        }
        initialConnect = false;
        Serial.printf("\n[WiFi] Connected  IP: %s\n", WiFi.localIP().toString().c_str());
        return;
    }

    // ── Non-blocking reconnect: respect cooldown ────────────────────────────
    if (now - lastWiFiAttempt < WIFI_RETRY_COOLDOWN) return;
    lastWiFiAttempt = now;

    Serial.println("[WiFi] Attempting reconnect…");
    WiFi.disconnect();
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    // Result checked on next loop iteration (non-blocking)
}

// ═════════════════════════════════════════════════════════════════════════════
//  MQTT  (non-blocking, respects cooldown)
// ═════════════════════════════════════════════════════════════════════════════
void connectMQTT() {
#if !ENABLE_MQTT
    return;  // Skip MQTT when disabled
#endif
    if (mqttClient.connected()) return;
    if (WiFi.status() != WL_CONNECTED) return;

    unsigned long now = millis();
    if (now - lastMQTTAttempt < MQTT_RETRY_COOLDOWN) return;
    lastMQTTAttempt = now;

    Serial.print("[MQTT] Connecting to broker… ");
    if (mqttClient.connect(MQTT_CLIENT, MQTT_USER, MQTT_PASS)) {
        Serial.println("connected");
    } else {
        Serial.printf("failed (rc=%d) – will retry in %lu s\n",
                       mqttClient.state(), MQTT_RETRY_COOLDOWN / 1000UL);
    }
}

// ═════════════════════════════════════════════════════════════════════════════
//  Sensor reading: Flow
// ═════════════════════════════════════════════════════════════════════════════
float readFlow(unsigned long elapsedMs) {
    // Atomically snapshot and reset the pulse counter
    noInterrupts();
    unsigned long counts = pulseCount;
    pulseCount = 0;
    interrupts();

    if (elapsedMs == 0) return 0.0f;

    // Convert pulse count over elapsed window to pulses/second
    float frequency = static_cast<float>(counts) * 1000.0f / static_cast<float>(elapsedMs);
    float flowRate  = frequency / FLOW_CALIBRATION_FACTOR;   // L/min
    return flowRate;
}

// ═════════════════════════════════════════════════════════════════════════════
//  Sensor reading: Temperature (DS18B20)
// ═════════════════════════════════════════════════════════════════════════════
float readTemperature() {
    // In non-blocking mode the conversion was requested in the previous cycle.
    float tempC = tempSensors.getTempCByIndex(0);

    // DEVICE_DISCONNECTED_C is –127 on most implementations
    if (tempC == DEVICE_DISCONNECTED_C) {
        Serial.println("[TEMP] DS18B20 read error – using last known value");
        return currentTemperature;   // keep last good reading
    }
    return tempC;
}

// ═════════════════════════════════════════════════════════════════════════════
//  Mock pressure generation (correlated to flow & temperature)
// ═════════════════════════════════════════════════════════════════════════════
float generateMockPressure(float flowRate, float temperature) {
    // Small random noise ±0.25 bar
    float noise = static_cast<float>(random(-250, 251)) / 1000.0f;
    float pressure = 5.0f + (flowRate * 0.8f)
                           + ((temperature - 25.0f) * 0.02f)
                           + noise;
    return pressure;
}

// ═════════════════════════════════════════════════════════════════════════════
//  pH computation (formula-based with random noise ±0.1)
// ═════════════════════════════════════════════════════════════════════════════
float computePH(float flowRate, float temperature) {
    float noise = static_cast<float>(random(-100, 101)) / 1000.0f;  // ±0.1
    float ph = 7.0f
             + (flowRate - 5.0f) * 0.05f
             + (temperature - 25.0f) * 0.02f
             + noise;
    // Clamp to valid pH range
    if (ph < 0.0f)  ph = 0.0f;
    if (ph > 14.0f) ph = 14.0f;
    return ph;
}

// ═════════════════════════════════════════════════════════════════════════════
//  Simple anomaly detection (threshold-based for on-device flag)
// ═════════════════════════════════════════════════════════════════════════════
bool detectAnomaly(float flow, float temp, float pressure, float ph) {
    // Flow spike > 2× normal (~5 L/min baseline)
    if (flow > 10.0f) return true;
    // Temperature deviation ±10°C from 25°C baseline
    if (temp < 15.0f || temp > 35.0f) return true;
    // Pressure spike ±5 bar from ~5 bar baseline
    if (pressure < 0.0f || pressure > 10.0f) return true;
    // pH outlier < 6 or > 9
    if (ph < 6.0f || ph > 9.0f) return true;
    return false;
}

// ═════════════════════════════════════════════════════════════════════════════
//  Utility: round to 2 decimal places
// ═════════════════════════════════════════════════════════════════════════════
float round2(float value) {
    return roundf(value * 100.0f) / 100.0f;
}

// ═════════════════════════════════════════════════════════════════════════════
//  Publish JSON payload
// ═════════════════════════════════════════════════════════════════════════════
void publishData() {
#if ENABLE_MQTT
    if (!mqttClient.connected()) return;

    // Build JSON document (ArduinoJson v6 / v7 compatible)
#if ARDUINOJSON_VERSION_MAJOR >= 7
    JsonDocument doc;
#else
    StaticJsonDocument<200> doc;
#endif
    doc["timestamp"]     = millis();
    doc["flow_l_min"]    = round2(currentFlowRate);
    doc["temperature_c"] = round2(currentTemperature);
    doc["pressure_bar"]  = round2(currentPressure);
    doc["ph"]            = round2(currentPH);
    doc["anomaly"]       = currentAnomaly;

    char payload[256];
    serializeJson(doc, payload, sizeof(payload));

    // Use 2-arg publish (null-terminated string) – the 3-arg overload
    // expects const uint8_t* which would need an explicit cast.
    if (mqttClient.publish(MQTT_TOPIC, payload)) {
        Serial.printf("[MQTT] Published: %s\n", payload);
    } else {
        Serial.println("[MQTT] Publish failed");
    }
#else
    // Serial monitor output when MQTT is disabled
    Serial.println("\n╔════════════════════════════════════════════════╗");
    Serial.printf("║  Timestamp:    %-10lu ms              ║\n", millis());
    Serial.println("╠════════════════════════════════════════════════╣");
    Serial.printf("║  Flow Rate:    %-8.2f L/min             ║\n", round2(currentFlowRate));
    Serial.printf("║  Temperature:  %-8.2f °C               ║\n", round2(currentTemperature));
    Serial.printf("║  Pressure:     %-8.2f bar              ║\n", round2(currentPressure));
    Serial.printf("║  pH:           %-8.2f                  ║\n", round2(currentPH));
    Serial.printf("║  Anomaly:      %-8s                  ║\n", currentAnomaly ? "YES" : "NO");
    Serial.println("╚════════════════════════════════════════════════╝");
#endif
}

// ═════════════════════════════════════════════════════════════════════════════
//  setup()
// ═════════════════════════════════════════════════════════════════════════════
void setup() {
    Serial.begin(115200);
    while (!Serial) { ; }
    Serial.println("\n========== ESP32 Sensor Monitor ==========");
#if ENABLE_MQTT
    Serial.println("[MODE] WiFi/MQTT enabled");
#else
    Serial.println("[MODE] Serial Monitor Only (MQTT disabled)");
    Serial.println("\n[PINS] Hardware Configuration:");
    Serial.println("  • Flow Sensor:  GPIO 27 (Hall-effect)");
    Serial.println("  • Temperature:  GPIO 25 (DS18B20 with 4.7kΩ pull-up)\n");
#endif

    // Seed RNG for mock pressure noise
    randomSeed(analogRead(0));

    // Flow sensor – input with internal pull-up, interrupt on rising edge
    pinMode(FLOW_SENSOR_PIN, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(FLOW_SENSOR_PIN), flowPulseISR, RISING);

    // DS18B20 temperature sensor - enable internal pull-up (workaround for missing external resistor)
    pinMode(TEMP_SENSOR_PIN, INPUT_PULLUP);  // Internal pull-up as substitute for 4.7kΩ resistor
    tempSensors.begin();
    tempSensors.setResolution(12);            // 12-bit → ~750 ms conversion
    tempSensors.setWaitForConversion(false);  // non-blocking reads

    // Network
#if ENABLE_MQTT
    wifiClient.setInsecure();  // Skip certificate validation (for quick setup)
    connectWiFi();
    mqttClient.setServer(MQTT_BROKER, MQTT_PORT);
    mqttClient.setKeepAlive(60);
    connectMQTT();
#endif

    // Request first temperature conversion so it's ready by first publish
    tempSensors.requestTemperatures();

    lastPublishTime = millis();
    Serial.println("[INIT] Setup complete\n");
}

// ═════════════════════════════════════════════════════════════════════════════
//  loop()  –  fully non-blocking
// ═════════════════════════════════════════════════════════════════════════════
void loop() {
    // ── Maintain connections (non-blocking with cooldown) ───────────────────
#if ENABLE_MQTT
    connectWiFi();
    connectMQTT();
    mqttClient.loop();   // handle MQTT keep-alive / incoming messages
#endif

    // ── Time-gated sensor read & publish ────────────────────────────────────
    unsigned long now = millis();
    if (now - lastPublishTime >= PUBLISH_INTERVAL_MS) {
        unsigned long elapsedMs = now - lastPublishTime;
        lastPublishTime = now;

        // 1. Read flow (pulses accumulated over elapsed window)
        currentFlowRate = readFlow(elapsedMs);

        // 2. Read temperature (conversion was requested in the previous cycle)
        currentTemperature = readTemperature();

        // 3. Generate mock pressure
        currentPressure = generateMockPressure(currentFlowRate, currentTemperature);

        // 4. Compute pH
        currentPH = computePH(currentFlowRate, currentTemperature);

        // 5. Detect anomaly
        currentAnomaly = detectAnomaly(currentFlowRate, currentTemperature,
                                       currentPressure, currentPH);

        // 6. Publish JSON
        publishData();

        // 7. Request next temperature conversion (ready in ~750 ms)
        tempSensors.requestTemperatures();
    }
}