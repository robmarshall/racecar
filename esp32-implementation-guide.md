# ESP32 Implementation Guide

This guide outlines the steps to port the simulator to an actual ESP32-powered RC car.

## Overview

The ESP32 will:
1. **First boot**: Create "RaceCar-Setup" WiFi network for easy configuration
2. Connect to your home WiFi network (credentials saved automatically)
3. Register `racecar.local` via mDNS (or `racecar1.local`, `racecar2.local` for multiple cars)
4. Serve the web app files from flash storage (SPIFFS/LittleFS)
5. Handle WebSocket connections from players
6. Convert throttle/steering inputs to PWM motor signals

## First-Time WiFi Setup (WiFiManager)

No more hardcoding WiFi credentials! The car uses WiFiManager for easy setup:

### Initial Setup Flow
1. **Power on the car** - it creates a WiFi network called "RaceCar-Setup"
2. **Connect your phone** to "RaceCar-Setup" (no password needed)
3. **Captive portal appears** - select your home WiFi and enter password
4. **Car saves credentials** and reboots
5. **Done!** Car now auto-connects to your WiFi on every boot

### Resetting WiFi Credentials
If you need to change the WiFi network:
1. Navigate to `http://racecar.local/reset-wifi` in your browser
2. Car will clear saved credentials and reboot into setup mode
3. Connect to "RaceCar-Setup" to reconfigure

## Simplified Player Flow

Since each car has its own URL (racecar1.local vs racecar2.local), players simply:
1. Open the car's URL in their browser
2. Pick their role (Throttle or Steering)
3. Play!

The URL itself identifies which car they're connecting to.

---

## Hardware Required

| Part | Purpose |
|------|---------|
| ESP32 Dev Board | Brain - runs the server |
| L9110S Motor Driver | Controls both DC motors |
| Jumper wires | Connections |
| Your RC car | Chassis with 2 DC motors |

### Wiring Diagram

```
ESP32 Pin Connections:
─────────────────────

Power:
  VIN (5V)  ←── Battery positive
  GND       ←── Battery negative

Motor Driver (L9110S):
  GPIO 25   ──→ Motor A - IA (throttle forward)
  GPIO 26   ──→ Motor A - IB (throttle backward)
  GPIO 27   ──→ Motor B - IA (steering left)
  GPIO 14   ──→ Motor B - IB (steering right)

L9110S Connections:
  VCC       ←── Battery positive (same as ESP32)
  GND       ←── Battery negative (same as ESP32)
  Motor A   ──→ Rear drive motor (yellow/green wires)
  Motor B   ──→ Front steering motor (blue/white wires)
```

---

## Software Setup

### 1. Install Arduino IDE + ESP32 Support

1. Download Arduino IDE from https://www.arduino.cc/en/software
2. Go to **File → Preferences**
3. Add to "Additional Board Manager URLs":
   ```
   https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json
   ```
4. Go to **Tools → Board → Boards Manager**
5. Search "ESP32" and install "ESP32 by Espressif Systems"

### 2. Install Required Libraries

In Arduino IDE, go to **Sketch → Include Library → Manage Libraries** and install:

- **WiFiManager** (by tzapu) - for easy WiFi configuration
- **ESPAsyncWebServer** (by me-no-dev) - async web server
- **AsyncTCP** (by me-no-dev) - async TCP for ESP32
- **ArduinoJson** (by Benoit Blanchon) - JSON parsing

Or install via PlatformIO if using that instead.

### 3. Upload Web Files to SPIFFS

The HTML/CSS/JS files need to be stored on the ESP32's flash filesystem.

1. Install the "ESP32 Sketch Data Upload" tool
2. Create a `data/` folder in your Arduino sketch folder
3. Copy the web files:
   ```
   data/
   ├── index.html
   ├── simulator.html  (optional - won't be used on real car)
   ├── throttle.html
   ├── steering.html
   └── css/
       └── styles.css
   ```
4. Use **Tools → ESP32 Sketch Data Upload** to flash the files

---

## ESP32 Sketch Structure

The complete sketch is available at `esp32/esp32-racecar.ino`. Here's the key structure:

```cpp
// Required includes
#include <WiFi.h>
#include <WiFiManager.h>        // <-- WiFiManager for easy setup!
#include <ESPmDNS.h>
#include <SPIFFS.h>
#include <ESPAsyncWebServer.h>
#include <AsyncWebSocket.h>
#include <ArduinoJson.h>

// mDNS hostname (racecar1, racecar2, etc.)
const char* HOSTNAME = "racecar";

// WiFiManager settings
#define AP_NAME "RaceCar-Setup"
#define CONFIG_PORTAL_TIMEOUT 180  // seconds

// Motor pins
#define THROTTLE_FWD  25
#define THROTTLE_BWD  26
#define STEERING_LEFT 27
#define STEERING_RIGHT 14

// PWM settings
#define PWM_FREQ 5000
#define PWM_RES 8  // 8-bit = 0-255

// Server objects
AsyncWebServer server(80);
AsyncWebSocket ws("/ws");

// Player tracking
uint32_t throttleClientId = 0;
uint32_t steeringClientId = 0;
float throttleValue = 0;
float steeringValue = 0;
```

---

## Key Implementation Steps

### Step 1: WiFi Setup with WiFiManager

WiFiManager handles WiFi connection automatically - no hardcoded credentials needed!

```cpp
void setupWiFi() {
  WiFiManager wifiManager;

  // Set captive portal timeout (3 minutes)
  wifiManager.setConfigPortalTimeout(180);

  // Try to connect with saved credentials
  // If fails, start AP mode with captive portal
  if (!wifiManager.autoConnect("RaceCar-Setup")) {
    Serial.println("Failed to connect - restarting");
    delay(3000);
    ESP.restart();
  }

  Serial.println("WiFi connected!");
  Serial.println("IP Address: " + WiFi.localIP().toString());
}

void setupMDNS() {
  // Start mDNS (use "racecar1", "racecar2" etc for multiple cars)
  if (MDNS.begin(HOSTNAME)) {
    Serial.printf("mDNS started: http://%s.local\n", HOSTNAME);
    MDNS.addService("http", "tcp", 80);
  }
}
```

### Step 2: SPIFFS + Web Server

```cpp
void setup() {
  // ... WiFi code ...

  // Initialize SPIFFS
  if (!SPIFFS.begin(true)) {
    Serial.println("SPIFFS mount failed!");
    return;
  }

  // Serve static files
  server.serveStatic("/", SPIFFS, "/").setDefaultFile("index.html");
  server.serveStatic("/css/", SPIFFS, "/css/");

  // Clean URLs
  server.on("/throttle", HTTP_GET, [](AsyncWebServerRequest *req) {
    req->send(SPIFFS, "/throttle.html", "text/html");
  });
  server.on("/steering", HTTP_GET, [](AsyncWebServerRequest *req) {
    req->send(SPIFFS, "/steering.html", "text/html");
  });

  // Start server
  server.begin();
}
```

### Step 3: WebSocket Handler

```cpp
// Client tracking
uint32_t throttleClientId = 0;
uint32_t steeringClientId = 0;

void broadcastStatus() {
  // Send player status to all connected clients
  StaticJsonDocument<100> doc;
  doc["type"] = "player-status";
  doc["throttleConnected"] = (throttleClientId != 0);
  doc["steeringConnected"] = (steeringClientId != 0);

  String output;
  serializeJson(doc, output);
  ws.textAll(output);
}

void onWebSocketEvent(AsyncWebSocket *server, AsyncWebSocketClient *client,
                      AwsEventType type, void *arg, uint8_t *data, size_t len) {

  if (type == WS_EVT_CONNECT) {
    Serial.println("Client connected");
  }

  else if (type == WS_EVT_DISCONNECT) {
    // Handle player disconnect
    if (client->id() == throttleClientId) {
      throttleClientId = 0;
      throttleValue = 0;
      updateMotors();
      broadcastStatus();
    }
    if (client->id() == steeringClientId) {
      steeringClientId = 0;
      steeringValue = 0;
      updateMotors();
      broadcastStatus();
    }
  }

  else if (type == WS_EVT_DATA) {
    // Parse JSON message
    StaticJsonDocument<200> doc;
    deserializeJson(doc, data, len);

    String msgType = doc["type"];

    if (msgType == "join") {
      String role = doc["role"];

      if (role == "throttle" && throttleClientId == 0) {
        throttleClientId = client->id();
        sendJson(client, "join-success", "throttle");
        broadcastStatus();
      }
      else if (role == "steering" && steeringClientId == 0) {
        steeringClientId = client->id();
        sendJson(client, "join-success", "steering");
        broadcastStatus();
      }
      else {
        sendJson(client, "join-error", "Role already taken!");
      }
    }

    else if (msgType == "throttle-input") {
      if (client->id() == throttleClientId) {
        throttleValue = doc["value"];
        updateMotors();
      }
    }

    else if (msgType == "steering-input") {
      if (client->id() == steeringClientId) {
        steeringValue = doc["value"];
        updateMotors();
      }
    }
  }
}

void sendJson(AsyncWebSocketClient *client, const char* type, const char* data) {
  StaticJsonDocument<100> doc;
  doc["type"] = type;
  if (strcmp(type, "join-success") == 0) {
    doc["role"] = data;
  } else {
    doc["message"] = data;
  }
  String output;
  serializeJson(doc, output);
  client->text(output);
}

void setup() {
  // ... other setup ...

  ws.onEvent(onWebSocketEvent);
  server.addHandler(&ws);
}
```

### Step 4: Motor Control

```cpp
void setupMotors() {
  // Configure PWM channels
  ledcSetup(0, PWM_FREQ, PWM_RES);  // Throttle FWD
  ledcSetup(1, PWM_FREQ, PWM_RES);  // Throttle BWD
  ledcSetup(2, PWM_FREQ, PWM_RES);  // Steering LEFT
  ledcSetup(3, PWM_FREQ, PWM_RES);  // Steering RIGHT

  // Attach pins to channels
  ledcAttachPin(THROTTLE_FWD, 0);
  ledcAttachPin(THROTTLE_BWD, 1);
  ledcAttachPin(STEERING_LEFT, 2);
  ledcAttachPin(STEERING_RIGHT, 3);
}

void updateMotors() {
  // Convert -1 to 1 range to PWM values
  int throttlePWM = abs(throttleValue) * 255;
  int steeringPWM = abs(steeringValue) * 255;

  // Throttle motor
  if (throttleValue > 0) {
    ledcWrite(0, throttlePWM);  // Forward
    ledcWrite(1, 0);
  } else if (throttleValue < 0) {
    ledcWrite(0, 0);
    ledcWrite(1, throttlePWM);  // Backward
  } else {
    ledcWrite(0, 0);
    ledcWrite(1, 0);            // Stop
  }

  // Steering motor
  if (steeringValue < 0) {
    ledcWrite(2, steeringPWM);  // Left
    ledcWrite(3, 0);
  } else if (steeringValue > 0) {
    ledcWrite(2, 0);
    ledcWrite(3, steeringPWM);  // Right
  } else {
    ledcWrite(2, 0);
    ledcWrite(3, 0);            // Center
  }
}
```

## Frontend Files for ESP32

The web files (`index.html`, `throttle.html`, `steering.html`, `css/styles.css`) can be copied directly from the `server/public/` folder to the ESP32's SPIFFS `data/` folder - no changes needed!

You won't need `simulator.html` on the real car - the ESP32 IS the car.

---

## Testing Steps

1. **Flash the sketch** to ESP32 via USB
2. **Upload web files** to SPIFFS
3. **Open Serial Monitor** to see:
   - WiFi connection status
   - IP address
   - mDNS hostname
4. **Connect phone** to same WiFi
5. **Open browser** to `http://racecar.local` (or IP address)
6. **Pick your role** (Throttle or Steering), test motors!

---

## Troubleshooting

| Issue | Solution |
|-------|----------|
| Can't connect to racecar.local | Use IP address instead (shown in Serial Monitor) |
| Motors don't spin | Check wiring, verify PWM pins match code |
| WebSocket disconnects | Check WiFi signal strength near car |
| Pages don't load | Verify SPIFFS upload succeeded |

---

## File Checklist

```
esp32/
├── esp32-racecar.ino       # Main sketch (with WiFiManager!)
└── data/                   # SPIFFS files
    ├── index.html          # Role selection page
    ├── driver.html         # Controller page
    └── css/
        └── styles.css
```

### Available Endpoints
- `http://racecar.local/` - Main page (role selection)
- `http://racecar.local/driver` - Controller page
- `http://racecar.local/reset-wifi` - Clear WiFi credentials and reconfigure
- `http://racecar.local/status` - JSON status (for debugging)

---

## Next Steps

When you have your ESP32 and L9110S:
1. Wire up the components on a breadboard first
2. Test WiFi connection and web server
3. Test motor control with hardcoded values
4. Combine everything
5. Mount in car and test!

Let me know when you have the parts and I can help write the complete sketch!
