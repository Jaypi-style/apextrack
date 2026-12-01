/* ============================================================
 *  APEXTRACK — RFID-Based Employee Attendance &
 *              Project Monitoring System
 * ============================================================
 *  Hardware Required:
 *    - ESP32 Dev Board (e.g., ESP32-WROOM-32)
 *    - MFRC522 RFID Reader Module
 *    - 16x2 I2C LCD Display (PCF8574 backpack)
 *    - Green LED  (Access Granted)
 *    - Red   LED  (Access Denied)
 *    - Active Buzzer
 *    - 220 Ohm resistors (for LEDs)
 *
 *  Libraries Required (install via Library Manager):
 *    - MFRC522           by GithubCommunity
 *    - LiquidCrystal_I2C by Frank de Brabander
 *    - WiFiManager       by tzapu
 *    - Wire              (built-in)
 *    - SPI               (built-in)
 *    - WiFi              (built-in)
 *    - HTTPClient        (built-in)
 *
 *  Board Setup:
 *    - Install ESP32 support: File → Preferences → Additional Boards URLs:
 *      https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json
 *    - Tools → Board → ESP32 Arduino → ESP32 Dev Module
 *    - Tools → Upload Speed → 115200
 *
 *  Wiring Diagram (ESP32 VSPI):
 *  ┌─────────────────────────────────────────────┐
 *  │  MFRC522 Pin  →  ESP32 Pin                  │
 *  │  SDA (SS)     →  GPIO 5                     │
 *  │  SCK          →  GPIO 18  (VSPI CLK)        │
 *  │  MOSI         →  GPIO 23  (VSPI MOSI)       │
 *  │  MISO         →  GPIO 19  (VSPI MISO)       │
 *  │  IRQ          →  (not connected)            │
 *  │  GND          →  GND                        │
 *  │  RST          →  GPIO 4                     │
 *  │  3.3V         →  3.3V                       │
 *  ├─────────────────────────────────────────────┤
 *  │  LCD (I2C)    →  ESP32 Pin                  │
 *  │  SDA          →  GPIO 21  (default I2C SDA) │
 *  │  SCL          →  GPIO 22  (default I2C SCL) │
 *  │  VCC          →  3.3V or 5V (check module)  │
 *  │  GND          →  GND                        │
 *  ├─────────────────────────────────────────────┤
 *  │  Green LED (+) → GPIO 25  (via 220Ω)        │
 *  │  Red   LED (+) → GPIO 26  (via 220Ω)        │
 *  │  Buzzer  (+)  → GPIO 27                     │
 *  └─────────────────────────────────────────────┘
 *
 *  Serial Output (115200 baud) → Connect to PC / Raspberry Pi
 *  for dashboard integration.
 *
 *  Format:  TAP|<UID>|<NAME>|<ROLE>|<STATUS>|<UPTIME_MS>
 *  Example: TAP|A3F2C1B0|John Dela Cruz|Developer|TIME_IN|1745392800000
 * ============================================================
 */

#include <HTTPClient.h>
#include <LiquidCrystal_I2C.h>
#include <MFRC522.h>
#include <SPI.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <WiFiManager.h> // Captive Portal: Configure Wi-Fi from smartphone/PC
#include <Wire.h>

// ─── Firebase Database Configuration ──────────────────────
const char *FIREBASE_HOST =
    "https://apextrack-ee80c-default-rtdb.asia-southeast1.firebasedatabase.app";
const char *FIREBASE_AUTH = "AIzaSyCz88i2uepBax4tEVQ25uA7AwJGGxnC4GA";

// ─── Pin Definitions (ESP32) ──────────────────────────────
#define SS_PIN 5  // RFID SDA/SS   → GPIO 5
#define RST_PIN 4 // RFID RST      → GPIO 4
// VSPI defaults used automatically by SPI.begin():
//   SCK  → GPIO 18,  MOSI → GPIO 23,  MISO → GPIO 19
#define GREEN_LED 25 // Access granted indicator → GPIO 25
#define RED_LED 26   // Access denied indicator  → GPIO 26
#define BUZZER 27    // Buzzer pin               → GPIO 27

// ─── I2C Pins (ESP32 defaults) ────────────────────────────
#define I2C_SDA 21
#define I2C_SCL 22

// ─── Object Instances ─────────────────────────────────────
MFRC522 rfid(SS_PIN, RST_PIN);
LiquidCrystal_I2C lcd(0x27, 16, 2); // I2C addr 0x27, 16 cols, 2 rows

// ─── System Configuration ─────────────────────────────────
#define MAX_EMPLOYEES 10 // Max registered employees
#define DEBOUNCE_MS 2000 // Prevent double-tap within 2 seconds
#define BEEP_SHORT 100   // Short beep duration (ms)
#define BEEP_LONG 500    // Long beep duration (ms)

// ─── Employee Record Structure ────────────────────────────
struct Employee {
  String uid;            // RFID card UID (hex string)
  String name;           // Employee full name
  String role;           // Employee role / department
  bool isTimedIn;        // Current shift status
  unsigned long lastTap; // millis() of last successful tap
};

// ─── Registered Employees Database ───────────────────────
//  Replace UIDs with the actual hex UIDs printed on Serial
//  Monitor when you tap an unregistered card.
Employee employees[MAX_EMPLOYEES] = {
    {"25D0D900", "KEN FELONGCO", "CHEF TECHNICAL OFFICER", false, 0},
    {"E3138F2E", "RONNEL LABATA", "DEVELOPER", false, 0},
    {"C5D4E3B2", "JANN LEMOR MMALAKAD", "SENIOR DEVELOPER", false, 0},
    {"D6C5F4C3", "JOHN PAUL TERANIA", "DESIGNER", false, 0},
    {"E7B6A5D4", "ENGR. NONITO", "CEO", false, 0},
    // Add more employees below (up to MAX_EMPLOYEES):
    // { "XXXXXXXX", "Full Name", "Role", false, 0 },
};

int registeredCount = 5; // Update this when adding employees

// ─── Custom LCD Characters ────────────────────────────────
byte checkMark[8] = {0b00000, 0b00001, 0b00011, 0b10110,
                     0b11100, 0b01000, 0b00000, 0b00000};
byte crossMark[8] = {0b00000, 0b10001, 0b01010, 0b00100,
                     0b01010, 0b10001, 0b00000, 0b00000};
byte rfidIcon[8] = {0b01110, 0b10001, 0b10001, 0b01110,
                    0b00100, 0b00100, 0b00100, 0b00000};

// ─────────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  SPI.begin();
  rfid.PCD_Init();
  Wire.begin(I2C_SDA, I2C_SCL); // ESP32: must specify SDA, SCL pins

  // LCD setup
  lcd.init();
  lcd.backlight();
  lcd.createChar(0, checkMark);
  lcd.createChar(1, crossMark);
  lcd.createChar(2, rfidIcon);

  // Pin modes
  pinMode(GREEN_LED, OUTPUT);
  pinMode(RED_LED, OUTPUT);
  pinMode(BUZZER, OUTPUT);
  digitalWrite(GREEN_LED, LOW);
  digitalWrite(RED_LED, LOW);
  digitalWrite(BUZZER, LOW);

  // Run boot animation
  bootSequence();

  // Connect to Wi-Fi for Firebase Cloud Realtime Database sync
  connectWiFi();
  showReady();

  // Announce readiness to connected PC / dashboard
  Serial.println("SYSTEM|APEXTRACK|READY|" + String(millis()));
}

// ─────────────────────────────────────────────────────────
void loop() {
  // Handle any incoming Serial commands from dashboard
  handleSerialCommand();

  // Wait for a new RFID card
  if (!rfid.PICC_IsNewCardPresent() || !rfid.PICC_ReadCardSerial()) {
    return;
  }

  // Extract UID as uppercase hex string
  String uid = getUID();

  // Look up employee
  int idx = findEmployee(uid);

  if (idx >= 0) {
    // Debounce: ignore if tapped too quickly
    if (millis() - employees[idx].lastTap < DEBOUNCE_MS) {
      showMessage("Please Wait!", "Tap in 2 sec", false);
      shortError();
      delay(1500);
      showReady();
      rfid.PICC_HaltA();
      rfid.PCD_StopCrypto1();
      return;
    }

    // Toggle attendance state
    employees[idx].isTimedIn = !employees[idx].isTimedIn;
    employees[idx].lastTap = millis();

    String status = employees[idx].isTimedIn ? "TIME_IN" : "TIME_OUT";
    String label = employees[idx].isTimedIn ? "Time In " : "Time Out";

    // Show confirmation on LCD
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.write(byte(0)); // Check mark
    lcd.print(" " + truncate(employees[idx].name, 14));
    lcd.setCursor(0, 1);
    lcd.print(label + " Recorded!");

    // Feedback
    successBeep();
    flashLED(GREEN_LED, 3);

    // Send event to Serial → dashboard
    // Format: TAP|UID|NAME|ROLE|STATUS|UPTIME_MS
    Serial.println("TAP|" + uid + "|" + employees[idx].name + "|" +
                   employees[idx].role + "|" + status + "|" + String(millis()));

    // Push tap event to Firebase Cloud Database (Instant Web Sync)
    pushToFirebase(uid, employees[idx].name, employees[idx].role, status);

    delay(2000);

  } else {
    // Unregistered card
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.write(byte(1)); // Cross mark
    lcd.print(" Access Denied");
    lcd.setCursor(0, 1);
    lcd.print("UID: " + uid);

    errorBeep();
    flashLED(RED_LED, 3);

    // Report unknown card to dashboard
    Serial.println("UNKNOWN|" + uid + "|" + String(millis()));

    delay(2500);
  }

  showReady();
  rfid.PICC_HaltA();
  rfid.PCD_StopCrypto1();
}

// ═══ CLOUD & WI-FI FUNCTIONS ═════════════════════════════

// Callback invoked when WiFiManager enters Captive Portal AP mode
void configModeCallback(WiFiManager *myWiFiManager) {
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("Connect to AP:");
  lcd.setCursor(0, 1);
  lcd.print("APEXTRACK-SETUP");

  Serial.println("\n[WiFiManager] Entered Configuration Portal");
  Serial.println("[WiFiManager] Access Point SSID: APEXTRACK-SETUP");
  Serial.print("[WiFiManager] Web Portal IP: ");
  Serial.println(WiFi.softAPIP());
}

// Connect ESP32 to Wi-Fi using WiFiManager (On-the-fly configuration)
void connectWiFi() {
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("Connecting WiFi");
  Serial.println("Connecting to saved Wi-Fi network...");

  WiFiManager wm;

  // Set callback for when AP mode starts
  wm.setAPCallback(configModeCallback);

  // Set portal timeout so the reader still functions if no phone connects (e.g.
  // 180 seconds)
  wm.setConfigPortalTimeout(180);

  // Attempts to connect to previously saved Wi-Fi.
  // If no network saved or cannot connect, it creates AP "APEXTRACK-SETUP"
  bool connected = wm.autoConnect("APEXTRACK-SETUP");

  lcd.clear();
  if (connected) {
    Serial.println("\nWiFi Connected! IP: " + WiFi.localIP().toString());
    lcd.setCursor(0, 0);
    lcd.print("WiFi Connected!");
    lcd.setCursor(0, 1);
    lcd.print("Cloud DB Active");
    delay(1500);
  } else {
    Serial.println("\nWiFi Offline/Timed Out - Running in Local Mode");
    lcd.setCursor(0, 0);
    lcd.print("WiFi Offline");
    lcd.setCursor(0, 1);
    lcd.print("Local Mode Active");
    delay(1500);
  }
}

// Push RFID attendance record directly to Firebase Realtime Database
void pushToFirebase(String uid, String name, String role, String type) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("FIREBASE|OFFLINE|Tap recorded locally");
    return;
  }

  WiFiClientSecure client;
  client.setInsecure(); // Allows HTTPS without loading certificate bundle

  HTTPClient https;
  // REST API endpoint: /attendance_logs.json?auth=<FIREBASE_AUTH>
  String url = String(FIREBASE_HOST) +
               "/attendance_logs.json?auth=" + String(FIREBASE_AUTH);

  if (https.begin(client, url)) {
    https.addHeader("Content-Type", "application/json");

    // JSON payload matching ApexTrack database schema
    String payload = "{\"uid\":\"" + uid +
                     "\","
                     "\"name\":\"" +
                     name +
                     "\","
                     "\"role\":\"" +
                     role +
                     "\","
                     "\"type\":\"" +
                     type +
                     "\","
                     "\"timestamp\":" +
                     String(millis()) + "}";

    int httpCode = https.POST(payload);

    if (httpCode > 0) {
      Serial.println("FIREBASE|LOG_SUCCESS|HTTP " + String(httpCode));
    } else {
      Serial.println("FIREBASE|LOG_ERROR|" + https.errorToString(httpCode));
    }
    https.end();
  } else {
    Serial.println("FIREBASE|FAILED_TO_CONNECT");
  }

  // Also update employee status under /employees/<UID>.json
  String empUrl = String(FIREBASE_HOST) + "/employees/" + uid +
                  ".json?auth=" + String(FIREBASE_AUTH);
  if (https.begin(client, empUrl)) {
    https.addHeader("Content-Type", "application/json");
    String empPayload =
        "{\"isTimedIn\":" + String(type == "TIME_IN" ? "true" : "false") +
        ","
        "\"status\":\"" +
        String(type == "TIME_IN" ? "present" : "absent") + "\"}";
    https.PATCH(empPayload);
    https.end();
  }
}

// ═══ HELPER FUNCTIONS ════════════════════════════════════

// Get card UID as uppercase hex string
String getUID() {
  String uid = "";
  for (byte i = 0; i < rfid.uid.size; i++) {
    if (rfid.uid.uidByte[i] < 0x10)
      uid += "0";
    uid += String(rfid.uid.uidByte[i], HEX);
  }
  uid.toUpperCase();
  return uid;
}

// Find employee by UID; returns index or -1
int findEmployee(String uid) {
  for (int i = 0; i < registeredCount; i++) {
    if (employees[i].uid.equalsIgnoreCase(uid))
      return i;
  }
  return -1;
}

// Truncate string to maxLen characters
String truncate(String s, int maxLen) {
  if (s.length() > maxLen)
    return s.substring(0, maxLen);
  return s;
}

// Show idle / ready screen on LCD
void showReady() {
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("  APEXTRACK v1.0");
  lcd.setCursor(0, 1);
  lcd.write(byte(2)); // RFID icon
  lcd.print(" Tap your card");
}

// Show 2-line message on LCD
void showMessage(String line1, String line2, bool success) {
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.write(success ? byte(0) : byte(1));
  lcd.print(" " + line1);
  lcd.setCursor(0, 1);
  lcd.print(line2);
}

// Boot splash + progress bar
void bootSequence() {
  lcd.clear();
  lcd.setCursor(2, 0);
  lcd.print("APEXTRACK");
  lcd.setCursor(0, 1);
  lcd.print("Starting up...");
  beep(BEEP_SHORT);
  delay(800);

  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("Loading system");
  lcd.setCursor(0, 1);
  for (int i = 0; i < 16; i++) {
    lcd.print((char)255);
    delay(70);
  }

  lcd.clear();
  lcd.setCursor(1, 0);
  lcd.print("System Ready!");
  digitalWrite(GREEN_LED, HIGH);
  beep(BEEP_LONG);
  delay(400);
  digitalWrite(GREEN_LED, LOW);
  delay(300);
}

// Raw buzzer beep
void beep(int duration) {
  digitalWrite(BUZZER, HIGH);
  delay(duration);
  digitalWrite(BUZZER, LOW);
}

// Two short beeps for success
void successBeep() {
  beep(BEEP_SHORT);
  delay(80);
  beep(BEEP_SHORT);
}

// One long beep for error
void errorBeep() { beep(BEEP_LONG); }

// Brief beep for debounce warning
void shortError() { beep(150); }

// Flash an LED N times
void flashLED(int pin, int times) {
  for (int i = 0; i < times; i++) {
    digitalWrite(pin, HIGH);
    delay(180);
    digitalWrite(pin, LOW);
    delay(100);
  }
}

// ═══ SERIAL COMMAND HANDLER ══════════════════════════════
/*
 *  The dashboard can send the following commands via Serial:
 *
 *  PING                        → Health check → "PONG|APEXTRACK|<ms>"
 *  STATUS                      → All employee records
 *  REGISTER|<UID>|<NAME>|<ROLE>→ Add a new employee card
 *  REMOVE|<UID>                → Remove an employee card
 *  RESETWIFI                   → Clear saved Wi-Fi & open Captive Portal
 *
 *  Response format:  CMD|RESULT|DATA
 */
void handleSerialCommand() {
  if (!Serial.available())
    return;

  String cmd = Serial.readStringUntil('\n');
  cmd.trim();

  if (cmd.length() == 0)
    return;

  if (cmd == "PING") {
    Serial.println("PONG|APEXTRACK|" + String(millis()));

  } else if (cmd == "STATUS") {
    for (int i = 0; i < registeredCount; i++) {
      Serial.println("STATUS|" + employees[i].uid + "|" + employees[i].name +
                     "|" + employees[i].role + "|" +
                     (employees[i].isTimedIn ? "IN" : "OUT") + "|" +
                     String(employees[i].lastTap));
    }
    Serial.println("STATUS|END|" + String(registeredCount));

  } else if (cmd.startsWith("REGISTER|")) {
    // Format: REGISTER|UID|NAME|ROLE
    if (registeredCount < MAX_EMPLOYEES) {
      int p1 = cmd.indexOf('|', 9);
      int p2 = cmd.indexOf('|', p1 + 1);
      if (p1 > 0 && p2 > p1) {
        String newUID = cmd.substring(9, p1);
        String newName = cmd.substring(p1 + 1, p2);
        String newRole = cmd.substring(p2 + 1);
        newUID.toUpperCase();

        employees[registeredCount] = {newUID, newName, newRole, false, 0};
        registeredCount++;
        Serial.println("REGISTER|OK|" + newUID);
      } else {
        Serial.println("REGISTER|ERROR|BAD_FORMAT");
      }
    } else {
      Serial.println("REGISTER|ERROR|MAX_CAPACITY");
    }

  } else if (cmd.startsWith("REMOVE|")) {
    String targetUID = cmd.substring(7);
    targetUID.toUpperCase();
    int idx = findEmployee(targetUID);
    if (idx >= 0) {
      for (int i = idx; i < registeredCount - 1; i++) {
        employees[i] = employees[i + 1];
      }
      registeredCount--;
      Serial.println("REMOVE|OK|" + targetUID);
    } else {
      Serial.println("REMOVE|ERROR|NOT_FOUND");
    }

  } else if (cmd == "RESETWIFI" || cmd == "WIFIRESET") {
    WiFiManager wm;
    wm.resetSettings();
    Serial.println("WIFI|SETTINGS_RESET|Restarting ESP32...");
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("Resetting WiFi..");
    delay(1500);
    ESP.restart();

  } else {
    Serial.println("ERROR|UNKNOWN_CMD|" + cmd);
  }
}
