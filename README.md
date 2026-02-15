# ESP32 Sensor MQTT Publisher

An ESP32-based telemetry system that reads real sensors (flow + temperature), generates mock data (pressure + pH), performs on-device anomaly detection, and publishes JSON payloads to an MQTT broker over TLS.

Built with [PlatformIO](https://platformio.org/) for the ESP32 platform.

---

## Table of Contents

- [Hardware Setup](#hardware-setup)
- [Software Dependencies](#software-dependencies)
- [Configuration](#configuration)
- [How It Works](#how-it-works)
  - [Sensors](#sensors)
  - [Data Pipeline](#data-pipeline)
  - [MQTT Payload](#mqtt-payload)
  - [Anomaly Detection](#anomaly-detection)
- [Operating Modes](#operating-modes)
- [Building & Flashing](#building--flashing)
- [Project Structure](#project-structure)

---

## Hardware Setup

| Component | GPIO Pin | Notes |
|---|---|---|
| Hall-effect water flow sensor | **GPIO 27** | Interrupt on rising edge, internal pull-up enabled |
| DS18B20 temperature sensor | **GPIO 25** | Requires 4.7 kΩ external pull-up on data line (internal pull-up used as fallback) |

### Wiring Diagram (simplified)

```
ESP32 GPIO 27 ──── Flow Sensor Signal
ESP32 GPIO 25 ──── DS18B20 Data (+ 4.7kΩ pull-up to 3.3V)
ESP32 3.3V    ──── Sensor VCC
ESP32 GND     ──── Sensor GND
```

---

## Software Dependencies

All libraries are managed by PlatformIO. The firmware uses:

| Library | Purpose |
|---|---|
| **WiFi** | ESP32 Wi-Fi connectivity (built-in) |
| **WiFiClientSecure** | TLS-encrypted MQTT connection |
| **PubSubClient** | MQTT client |
| **OneWire** | 1-Wire protocol for DS18B20 |
| **DallasTemperature** | DS18B20 temperature reading |
| **ArduinoJson** | JSON serialization (v6 & v7 compatible) |

---

## Configuration

All configuration is in `src/main.cpp` at the top of the file:

### MQTT Toggle

```cpp
#define ENABLE_MQTT 1   // 1 = WiFi/MQTT enabled, 0 = Serial Monitor only
```

### WiFi & MQTT Broker

```cpp
static const char* WIFI_SSID     = "YourSSID";
static const char* WIFI_PASSWORD = "YourPassword";
static const char* MQTT_BROKER   = "your-broker.hivemq.cloud";
static const uint16_t MQTT_PORT  = 8883;  // TLS
static const char* MQTT_USER     = "your_user";
static const char* MQTT_PASS     = "your_pass";
static const char* MQTT_CLIENT   = "esp32-reactor1";
static const char* MQTT_TOPIC    = "factory/reactor1/sensors";
```

### Timing

| Parameter | Default | Description |
|---|---|---|
| `PUBLISH_INTERVAL_MS` | 1000 ms | Telemetry publish rate |
| `WIFI_RETRY_COOLDOWN` | 15000 ms | Delay between WiFi reconnect attempts |
| `MQTT_RETRY_COOLDOWN` | 5000 ms | Delay between MQTT reconnect attempts |

### Flow Sensor Calibration

```cpp
static const float FLOW_CALIBRATION_FACTOR = 7.5f;  // pulses/sec per L/min
```

---

## How It Works

### Sensors

1. **Flow Rate (Hall-effect sensor)**
   - An ISR (`flowPulseISR`) counts rising-edge pulses from the sensor.
   - Each publish cycle atomically reads and resets the counter.
   - Pulse frequency is converted to **L/min** using the calibration factor: `flowRate = frequency / 7.5`.

2. **Temperature (DS18B20)**
   - Uses **non-blocking** 12-bit conversion (~750 ms).
   - A conversion is requested at the end of each cycle; the result is read in the *next* cycle.
   - If the sensor is disconnected (`-127 °C`), the last known good value is retained.

3. **Pressure (mock)**
   - Simulated with a formula correlated to flow and temperature:
     ```
     pressure = 5.0 + (flow × 0.8) + ((temp - 25) × 0.02) + noise(±0.25)
     ```

4. **pH (mock)**
   - Computed from flow and temperature with random noise:
     ```
     pH = 7.0 + (flow - 5) × 0.05 + (temp - 25) × 0.02 + noise(±0.1)
     ```
   - Clamped to the valid range [0, 14].

### Data Pipeline

Every **1 second**, the `loop()` function:

1. Reads flow rate from accumulated pulses
2. Reads temperature from the DS18B20
3. Generates mock pressure
4. Computes mock pH
5. Runs anomaly detection
6. Publishes a JSON payload via MQTT (or prints to Serial)
7. Requests the next temperature conversion

### MQTT Payload

Published to topic `factory/reactor1/sensors`:

```json
{
  "timestamp": 123456,
  "flow_l_min": 3.45,
  "temperature_c": 24.80,
  "pressure_bar": 7.12,
  "ph": 6.95,
  "anomaly": false
}
```

### Anomaly Detection

A simple threshold-based check flags anomalies when **any** reading is out of range:

| Metric | Normal Range | Anomaly Trigger |
|---|---|---|
| Flow | 0 – 10 L/min | > 10 L/min |
| Temperature | 15 – 35 °C | < 15 °C or > 35 °C |
| Pressure | 0 – 10 bar | < 0 or > 10 bar |
| pH | 6.0 – 9.0 | < 6.0 or > 9.0 |

---

## Operating Modes

| Mode | `ENABLE_MQTT` | Behavior |
|---|---|---|
| **MQTT Mode** | `1` | Connects to WiFi + HiveMQ Cloud broker over TLS. Publishes JSON every second. |
| **Serial Only** | `0` | No network activity. Prints a formatted table to the Serial Monitor at 115200 baud. |

---

## Building & Flashing

### Prerequisites

- [PlatformIO CLI](https://docs.platformio.org/en/stable/core/installation.html) or [PlatformIO IDE](https://platformio.org/platformio-ide) (VS Code extension)
- ESP32 board connected via USB

### Commands

```bash
# Build
pio run

# Upload to ESP32
pio run --target upload

# Monitor serial output
pio device monitor --baud 115200

# Build + Upload + Monitor
pio run --target upload && pio device monitor --baud 115200
```

---

## Project Structure

```
esp32_BOOTCAMP/
├── platformio.ini          # PlatformIO project configuration
├── README.md               # This file
├── src/
│   └── main.cpp            # Main firmware source
├── include/                # Project header files
├── lib/                    # Project-specific libraries
├── test/                   # Unit tests
└── esp32_code/             # Cloned reference repository
    ├── LICENSE
    └── README.md
```

---

## License

See [esp32_code/LICENSE](esp32_code/LICENSE) for license details.
