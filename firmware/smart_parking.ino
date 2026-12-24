#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <SPI.h>
#include <MFRC522.h>
#include <ESP32Servo.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <MQTT.h>
#include <time.h>
#include "secrets.h"

// --- Parking Configuration ---
const int NUM_SLOTS = 3;

// --- Place Status LEDs (Push-Pull Red/Green: LOW = Red / Occupied, HIGH = Green / Free) ---
const int PIN_LED_PLACES[NUM_SLOTS] = { 23, 22, 21 };

// --- Hall Lighting LEDs & SG90 Barrier Servo ---
const int PIN_HALL_LEDS = 25;
const int PIN_SERVO     = 18; // Orange signal wire of SG90

// --- IR Obstacle Sensors (FC-51: LOW = Car Detected, HIGH = Clear) ---
const int PIN_IR_ENTRY = 36; // VP (Entry side, before barrier)
const int PIN_IR_EXIT  = 39; // VN (Exit side, after barrier)
const int PIN_IR_PLACES[NUM_SLOTS] = { 34, 35, 32 };

// --- Photoresistor (LDR) with Hysteresis ---
const int PIN_LDR                  = 33; // ADC1 (safe with Wi-Fi)
const int BRIGHTNESS_ON_THRESHOLD  = 20; // <= 20% turns Hall ON
const int BRIGHTNESS_OFF_THRESHOLD = 30; // >= 30% turns Hall OFF

// --- Custom I2C LCD Pins ---
const int I2C_SDA = 16;
const int I2C_SCL = 17;
LiquidCrystal_I2C lcd(0x27, 16, 2); // Change 0x27 to 0x3F if screen stays blank

// --- Custom SPI RFID-RC522 Pins ---
const int RFID_SCK  = 14;
const int RFID_MISO = 27;
const int RFID_MOSI = 13;
const int RFID_SS   = 26;
const int RFID_RST  = 5;
MFRC522 rfid(RFID_SS, RFID_RST);

// --- Authorized RFID Card UIDs (uppercase hex, no spaces) ---
const String AUTHORIZED_UIDS[] = {
  "97D4C02E",
  "11223344"
};
const int NUM_AUTHORIZED_UIDS = sizeof(AUTHORIZED_UIDS) / sizeof(AUTHORIZED_UIDS[0]);

// --- Servo Barrier Angles ---
const int ANGLE_CLOSED = 5;
const int ANGLE_OPEN   = 80;

// --- Directional Gate State Machine & Remote Override ---
enum GateState {
  GATE_CLOSED,
  GATE_ENTERING,
  GATE_EXITING
};

enum BarrierOverride {
  OVERRIDE_NONE,   // "auto"
  OVERRIDE_OPEN,   // "manuel" -> forced open
  OVERRIDE_CLOSED  // "manuel" -> forced closed
};

Servo barrierServo;
GateState gateState = GATE_CLOSED;
BarrierOverride barrierOverride = OVERRIDE_NONE;
bool reachedSecondSensor = false;
unsigned long clearTimestamp = 0;
unsigned long stateStartTime = 0;

const unsigned long CLOSE_DELAY_MS   = 700;  // 500 ms delay after opposite sensor clears
const unsigned long ABORT_TIMEOUT_MS = 8000; // Safety close if car backs out without crossing

// --- Per-Slot 1500 ms Non-Blocking Debounce ---
const unsigned long SLOT_DEBOUNCE_MS = 1500;
bool slotConfirmed[NUM_SLOTS]        = { false, false, false }; // true = occupied
bool slotRawPrev[NUM_SLOTS]          = { false, false, false };
unsigned long slotChangeStart[NUM_SLOTS] = { 0, 0, 0 };
bool wasFull = false;

// --- Lighting & Telemetry Timers ---
bool hallOn = false;
bool lastPublishedHallOn = false;
bool lastPublishedBarrierOpen = false;
bool lastPublishedBarrierManual = false;
unsigned long lastLuxPublishMs = 0;
unsigned long lastSerialLogMs  = 0;
const unsigned long LUX_PUBLISH_INTERVAL_MS = 5000;
const unsigned long SERIAL_LOG_INTERVAL_MS  = 1000;

// --- Network & MQTT ---
WiFiClientSecure net;
MQTTClient mqtt(512);
bool ntpConfigured = false;
unsigned long lastWifiAttemptMs = 0;
unsigned long lastMqttAttemptMs = 0;
const unsigned long WIFI_RETRY_INTERVAL_MS = 10000;
const unsigned long MQTT_RETRY_INTERVAL_MS = 5000;

// --- Non-blocking LCD Alert Banner ---
String alertLine1 = "";
String alertLine2 = "";
unsigned long alertUntil = 0;
String lastLcdLine1 = "";
String lastLcdLine2 = "";

// ============================================================================
// Helper Functions: LCD & RFID
// ============================================================================

void setLcdAlert(const String &line1, const String &line2, unsigned long durationMs) {
  alertLine1 = line1;
  alertLine2 = line2;
  alertUntil = millis() + durationMs;
}

void updateLcd(const String &line1, const String &line2) {
  String padded1 = line1;
  String padded2 = line2;
  while (padded1.length() < 16) padded1 += " ";
  while (padded2.length() < 16) padded2 += " ";
  padded1 = padded1.substring(0, 16);
  padded2 = padded2.substring(0, 16);

  if (padded1 != lastLcdLine1) {
    lcd.setCursor(0, 0);
    lcd.print(padded1);
    lastLcdLine1 = padded1;
  }
  if (padded2 != lastLcdLine2) {
    lcd.setCursor(0, 1);
    lcd.print(padded2);
    lastLcdLine2 = padded2;
  }
}

String readRfidUid() {
  if (!rfid.PICC_IsNewCardPresent() || !rfid.PICC_ReadCardSerial()) {
    return "";
  }
  String uid = "";
  for (byte i = 0; i < rfid.uid.size; i++) {
    if (rfid.uid.uidByte[i] < 0x10) uid += "0";
    uid += String(rfid.uid.uidByte[i], HEX);
  }
  uid.toUpperCase();
  rfid.PICC_HaltA();
  rfid.PCD_StopCrypto1();
  return uid;
}

bool isUidAuthorized(const String &uid) {
  for (int i = 0; i < NUM_AUTHORIZED_UIDS; i++) {
    if (uid == AUTHORIZED_UIDS[i]) return true;
  }
  return false;
}

int countFreeSpots() {
  int freeCount = 0;
  for (int i = 0; i < NUM_SLOTS; i++) {
    if (!slotConfirmed[i]) freeCount++;
  }
  return freeCount;
}

bool isBarrierPhysicallyOpen() {
  if (barrierOverride == OVERRIDE_OPEN)   return true;
  if (barrierOverride == OVERRIDE_CLOSED) return false;
  return (gateState != GATE_CLOSED);
}

// ============================================================================
// MQTT Publish & Callback Functions
// ============================================================================

void publishSlot(int index) {
  if (!mqtt.connected()) return;
  String topic = "fst/parking/places/" + String(index + 1) + "/etat";
  const char* payload = slotConfirmed[index] ? "occupe" : "libre";
  mqtt.publish(topic.c_str(), payload, true, 1);
}

void publishFreeCount(bool allowAlarm) {
  int freeSpots = countFreeSpots();
  if (mqtt.connected()) {
    mqtt.publish("fst/parking/libres", String(freeSpots).c_str(), true, 1);
    if (allowAlarm && freeSpots == 0 && !wasFull) {
      mqtt.publish("fst/parking/alarmes", "parking_plein", false, 1);
      Serial.println("[MQTT] Alarm published: parking_plein");
    }
  }
  wasFull = (freeSpots == 0);
}

void publishLighting(bool force) {
  if (!mqtt.connected()) return;
  if (force || hallOn != lastPublishedHallOn) {
    mqtt.publish("fst/parking/eclairage/etat", hallOn ? "on" : "off", true, 1);
    lastPublishedHallOn = hallOn;
  }
}

void publishBarrier(bool force) {
  if (!mqtt.connected()) return;
  bool isOpen   = isBarrierPhysicallyOpen();
  bool isManual = (barrierOverride != OVERRIDE_NONE);

  if (force || isOpen != lastPublishedBarrierOpen) {
    mqtt.publish("fst/parking/barriere/etat", isOpen ? "ouverte" : "fermee", true, 1);
    lastPublishedBarrierOpen = isOpen;
  }
  if (force || isManual != lastPublishedBarrierManual) {
    mqtt.publish("fst/parking/barriere/mode", isManual ? "manuel" : "auto", true, 1);
    lastPublishedBarrierManual = isManual;
  }
}

void publishAllRetainedStates() {
  mqtt.publish("fst/parking/etat", "en_ligne", true, 1);
  for (int i = 0; i < NUM_SLOTS; i++) {
    publishSlot(i);
  }
  publishFreeCount(false);
  publishLighting(true);
  publishBarrier(true);
}

void onMqttMessage(String &topic, String &payload) {
  if (topic != "fst/parking/barriere/cmd") return;

  String cmd = payload;
  cmd.trim();
  cmd.toLowerCase();
  Serial.println("[MQTT] Barrier command received: " + cmd);

  if (cmd == "ouvrir") {
    barrierOverride = OVERRIDE_OPEN;
    gateState = GATE_CLOSED;
    barrierServo.write(ANGLE_OPEN);
    setLcdAlert("REMOTE COMMAND", "Gate Forced OPEN", 2000);
  } else if (cmd == "fermer") {
    barrierOverride = OVERRIDE_CLOSED;
    gateState = GATE_CLOSED;
    barrierServo.write(ANGLE_CLOSED);
    setLcdAlert("REMOTE COMMAND", "Gate LOCKED", 2000);
  } else if (cmd == "auto") {
    barrierOverride = OVERRIDE_NONE;
    gateState = GATE_CLOSED;
    reachedSecondSensor = false;
    clearTimestamp = 0;
    barrierServo.write(ANGLE_CLOSED);
    setLcdAlert("REMOTE COMMAND", "Mode: AUTO", 2000);
  } else {
    Serial.println("[MQTT] Unknown barrier command ignored.");
    return;
  }

  publishBarrier(true);
}

// ============================================================================
// Non-Blocking Wi-Fi, NTP & MQTT Maintenance
// ============================================================================

bool isTimeSynced() {
  return time(nullptr) > 1700000000; // Sanity check (after Nov 2023)
}

void ensureNetworkAndMqtt() {
  unsigned long now = millis();

  // 1. Keep Wi-Fi connected
  if (WiFi.status() != WL_CONNECTED) {
    if (now - lastWifiAttemptMs >= WIFI_RETRY_INTERVAL_MS) {
      lastWifiAttemptMs = now;
      Serial.println("[WiFi] Reconnecting...");
      WiFi.disconnect();
      WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    }
    return;
  }

  // 2. Ensure NTP time is synced (required for TLS certificate verification)
  if (!ntpConfigured) {
    configTime(0, 0, "pool.ntp.org", "time.nist.gov");
    ntpConfigured = true;
    Serial.println("[NTP] Requested time sync...");
  }
  if (!isTimeSynced()) {
    return; // Wait until NTP finishes before attempting TLS handshake
  }

  // 3. Keep MQTT connected
  if (!mqtt.connected()) {
    if (now - lastMqttAttemptMs >= MQTT_RETRY_INTERVAL_MS) {
      lastMqttAttemptMs = now;
      Serial.print("[MQTT] Connecting over TLS to ");
      Serial.print(MQTT_BROKER_IP);
      Serial.print(":");
      Serial.println(MQTT_PORT);

      if (mqtt.connect(MQTT_CLIENT_ID, MQTT_USER, MQTT_PASS)) {
        Serial.println("[MQTT] Connected!");
        mqtt.subscribe("fst/parking/barriere/cmd", 1);
        publishAllRetainedStates();
      } else {
        Serial.print("[MQTT] Connect failed, lastError=");
        Serial.println(mqtt.lastError());
      }
    }
  } else {
    mqtt.loop();
  }
}

// ============================================================================
// Setup
// ============================================================================

void setup() {
  Serial.begin(115200);
  analogReadResolution(12);

  // Initialize I2C LCD
  Wire.begin(I2C_SDA, I2C_SCL);
  lcd.init();
  lcd.backlight();
  updateLcd("Smart Parking", "Initializing...");

  // Initialize SPI RFID
  SPI.begin(RFID_SCK, RFID_MISO, RFID_MOSI, RFID_SS);
  rfid.PCD_Init();

  // Initialize LEDs & Sensors
  pinMode(PIN_HALL_LEDS, OUTPUT);
  digitalWrite(PIN_HALL_LEDS, LOW);
  pinMode(PIN_IR_ENTRY, INPUT);
  pinMode(PIN_IR_EXIT,  INPUT);
  pinMode(PIN_LDR,      INPUT);

  for (int i = 0; i < NUM_SLOTS; i++) {
    pinMode(PIN_LED_PLACES[i], OUTPUT);
    pinMode(PIN_IR_PLACES[i],  INPUT);
    // Read actual initial state on boot
    bool occ = (digitalRead(PIN_IR_PLACES[i]) == LOW);
    slotConfirmed[i] = occ;
    slotRawPrev[i]   = occ;
    digitalWrite(PIN_LED_PLACES[i], occ ? LOW : HIGH);
  }
  wasFull = (countFreeSpots() == 0);

  // Initial LDR state
  int initBright = map(analogRead(PIN_LDR), 4095, 0, 0, 100);
  hallOn = (initBright <= BRIGHTNESS_ON_THRESHOLD);
  digitalWrite(PIN_HALL_LEDS, hallOn ? HIGH : LOW);

  // Initialize SG90 Servo
  barrierServo.setPeriodHertz(50);
  barrierServo.attach(PIN_SERVO, 500, 2400);
  barrierServo.write(ANGLE_CLOSED);

  // Start Wi-Fi & TLS MQTT (bounded wait so offline boot still works)
  updateLcd("Smart Parking", "Connecting WiFi");
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  unsigned long wifiStart = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - wifiStart < 8000) {
    delay(250);
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("[WiFi] Connected, IP: ");
    Serial.println(WiFi.localIP());
    configTime(0, 0, "pool.ntp.org", "time.nist.gov");
    ntpConfigured = true;

    updateLcd("Smart Parking", "Syncing Clock..");
    unsigned long ntpStart = millis();
    while (!isTimeSynced() && millis() - ntpStart < 6000) {
      delay(200);
    }
  } else {
    Serial.println("[WiFi] Offline at boot; running locally and retrying in background.");
  }

  // Configure TLS & MQTT client
  net.setCACert(MQTT_CA_CERT);
  mqtt.begin(MQTT_BROKER_IP, MQTT_PORT, net);
  mqtt.setWill("fst/parking/etat", "hors_ligne", true, 1);
  mqtt.onMessage(onMqttMessage);

  // Attempt initial MQTT connection if Wi-Fi & NTP are ready
  lastMqttAttemptMs = millis() - MQTT_RETRY_INTERVAL_MS;
  ensureNetworkAndMqtt();

  Serial.println("=== Smart Parking (RFID + LCD + Barrier + MQTT TLS) Ready ===");
}

// ============================================================================
// Main Loop
// ============================================================================

void loop() {
  unsigned long now = millis();

  // 0. Maintain Wi-Fi / NTP / MQTT without blocking local hardware
  ensureNetworkAndMqtt();

  // 1. Read entry/exit IR sensors & debounce the 3 parking slots (1500 ms)
  bool carEntry = (digitalRead(PIN_IR_ENTRY) == LOW);
  bool carExit  = (digitalRead(PIN_IR_EXIT)  == LOW);

  bool anySlotChanged = false;
  for (int i = 0; i < NUM_SLOTS; i++) {
    bool rawOcc = (digitalRead(PIN_IR_PLACES[i]) == LOW);
    if (rawOcc != slotRawPrev[i]) {
      slotRawPrev[i] = rawOcc;
      slotChangeStart[i] = now;
    }
    if (rawOcc != slotConfirmed[i] && (now - slotChangeStart[i] >= SLOT_DEBOUNCE_MS)) {
      slotConfirmed[i] = rawOcc;
      digitalWrite(PIN_LED_PLACES[i], slotConfirmed[i] ? LOW : HIGH);
      publishSlot(i);
      anySlotChanged = true;
      Serial.print("[SLOT] Place ");
      Serial.print(i + 1);
      Serial.println(slotConfirmed[i] ? " -> occupe" : " -> libre");
    }
  }

  int freeSpots = countFreeSpots();
  if (anySlotChanged) {
    publishFreeCount(true);
  }

  // 2. Hall Lighting with Hysteresis (ON <= 20%, OFF >= 30%)
  int ldrRaw = analogRead(PIN_LDR);
  int brightness = map(ldrRaw, 4095, 0, 0, 100);
  if (!hallOn && brightness <= BRIGHTNESS_ON_THRESHOLD) {
    hallOn = true;
  } else if (hallOn && brightness >= BRIGHTNESS_OFF_THRESHOLD) {
    hallOn = false;
  }
  digitalWrite(PIN_HALL_LEDS, hallOn ? HIGH : LOW);
  publishLighting(false);

  // Periodic luminosity telemetry (every 5 s, QoS 0, not retained)
  if (mqtt.connected() && (now - lastLuxPublishMs >= LUX_PUBLISH_INTERVAL_MS)) {
    lastLuxPublishMs = now;
    mqtt.publish("fst/parking/luminosite", String(brightness).c_str(), false, 0);
  }

  // 3. Directional Barrier + RFID Validation Logic (skipped when in manual override)
  if (barrierOverride == OVERRIDE_NONE) {
    switch (gateState) {
      case GATE_CLOSED: {
        String scannedUid = readRfidUid();
        if (scannedUid.length() > 0) {
          Serial.print("RFID Scanned UID: ");
          Serial.println(scannedUid);

          if (freeSpots == 0) {
            setLcdAlert("PARKING FULL", "No Spots Left", 2000);
          } else if (isUidAuthorized(scannedUid)) {
            gateState = GATE_ENTERING;
            reachedSecondSensor = false;
            clearTimestamp = 0;
            stateStartTime = now;
            barrierServo.write(ANGLE_OPEN);
            setLcdAlert("ACCESS GRANTED", "Welcome!", 1500);
            publishBarrier(false);
          } else {
            setLcdAlert("ACCESS DENIED", "Invalid Card", 2000);
          }
        } else if (carExit && !carEntry) {
          gateState = GATE_EXITING;
          reachedSecondSensor = false;
          clearTimestamp = 0;
          stateStartTime = now;
          barrierServo.write(ANGLE_OPEN);
          publishBarrier(false);
        }
        break;
      }

      case GATE_ENTERING:
        if (carExit) {
          reachedSecondSensor = true;
          clearTimestamp = 0;
        } else if (reachedSecondSensor) {
          if (clearTimestamp == 0) {
            clearTimestamp = now;
          } else if (now - clearTimestamp >= CLOSE_DELAY_MS) {
            barrierServo.write(ANGLE_CLOSED);
            gateState = GATE_CLOSED;
            publishBarrier(false);
          }
        } else if (!carEntry && (now - stateStartTime >= ABORT_TIMEOUT_MS)) {
          barrierServo.write(ANGLE_CLOSED);
          gateState = GATE_CLOSED;
          publishBarrier(false);
        }
        break;

      case GATE_EXITING:
        if (carEntry) {
          reachedSecondSensor = true;
          clearTimestamp = 0;
        } else if (reachedSecondSensor) {
          if (clearTimestamp == 0) {
            clearTimestamp = now;
          } else if (now - clearTimestamp >= CLOSE_DELAY_MS) {
            barrierServo.write(ANGLE_CLOSED);
            gateState = GATE_CLOSED;
            publishBarrier(false);
          }
        } else if (!carExit && (now - stateStartTime >= ABORT_TIMEOUT_MS)) {
          barrierServo.write(ANGLE_CLOSED);
          gateState = GATE_CLOSED;
          publishBarrier(false);
        }
        break;
    }
  }

  // 4. Update 16x2 I2C LCD Display
  if (now < alertUntil) {
    updateLcd(alertLine1, alertLine2);
  } else if (barrierOverride == OVERRIDE_OPEN) {
    updateLcd("ADMIN: GATE OPEN", "Manual Override");
  } else if (barrierOverride == OVERRIDE_CLOSED) {
    updateLcd("ADMIN: LOCKED", "Gate Closed");
  } else if (gateState == GATE_ENTERING) {
    updateLcd("GATE OPEN: ENTRY", "Drive In...");
  } else if (gateState == GATE_EXITING) {
    updateLcd("GATE OPEN: EXIT", "Goodbye!");
  } else if (carEntry && freeSpots == 0) {
    updateLcd("PARKING FULL", "Spots: 0/3");
  } else if (carEntry && freeSpots > 0) {
    updateLcd("SCAN RFID CARD", "Free: " + String(freeSpots) + "/3");
  } else {
    String line1 = "Spots Free: " + String(freeSpots) + "/3";
    String line2 = "1:" + String(slotConfirmed[0] ? "NO" : "OK") +
                   "  2:" + String(slotConfirmed[1] ? "NO" : "OK") +
                   "  3:" + String(slotConfirmed[2] ? "NO" : "OK");
    updateLcd(line1, line2);
  }

  // 5. Serial Monitor status (once per second to keep logs readable)
  if (now - lastSerialLogMs >= SERIAL_LOG_INTERVAL_MS) {
    lastSerialLogMs = now;
    Serial.print("Free: "); Serial.print(freeSpots); Serial.print("/3");
    Serial.print(" | Gate: ");
    if (barrierOverride == OVERRIDE_OPEN)        Serial.print("MAN_OPEN");
    else if (barrierOverride == OVERRIDE_CLOSED) Serial.print("MAN_LOCK");
    else if (gateState == GATE_CLOSED)           Serial.print("CLOSED  ");
    else if (gateState == GATE_ENTERING)         Serial.print("ENTERING");
    else                                         Serial.print("EXITING ");
    Serial.print(" | Light: "); Serial.print(brightness); Serial.print("%");
    Serial.print(" | Hall: ");  Serial.print(hallOn ? "ON " : "OFF");
    Serial.print(" | MQTT: ");  Serial.println(mqtt.connected() ? "ONLINE" : "OFFLINE");
  }

  delay(20);
}