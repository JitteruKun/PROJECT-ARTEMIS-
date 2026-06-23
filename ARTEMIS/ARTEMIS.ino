#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <ESP32Servo.h>
#include <DHT.h>
#include "soc/soc.h"
#include "soc/rtc_cntl_reg.h"
// --- WiFi & Firebase Configuration ---
#define WIFI_SSID "Popoy"
#define WIFI_PASSWORD "ARTEMIS123"
#define API_KEY "AIzaSyCOz-5yJsHnrTKDhNg1G2MuYHlIBz37Jnc"
#define PROJECT_ID "artemis-dfd2d"

// --- Hardware Pin Definitions ---
const int VIB_PIN = 34;          // Vibration Sensor Input (GPIO 34)
const int WATER_PIN = 35;        // Water Level Sensor Input (GPIO 35)
const int SERVO_LID_PIN = 25;  // orange (Main / testing)
const int SERVO_ELEVATOR_PIN = 32; // green
const int DHT_PIN = 26;          // DHT11 Data Pin
const int BUZZER_PIN = 27;       // Active/Passive Buzzer Pin

// I2C Bus 1: Shared ADXL345 & Keypad
const int SDA1 = 21;
const int SCL1 = 22;

// I2C Bus 2: Dedicated LCD Bus
const int SDA_LCD = 13;
const int SCL_LCD = 14;

// --- Configurable Constants ---
const float EQ_THRESHOLD = 5.0;  // Earthquake sensitivity in Gs (Increased to reduce false triggers)
const String PASSWORD = "1234";  // Safe Unlock Password

// --- Water Sensor Calibration ---
const int WATER_THRESHOLD = 1500; // Trigger when raw value goes ABOVE this (wet)

// Servo Angles
const int LID_OPEN = 0;  
const int LID_CLOSED = 90;

// Elevator Constants (360 Servo - Reversed)
const int ELEVATOR_UP = 180;
const int ELEVATOR_DOWN = 0;
const int ELEVATOR_STOP = 90;
const int ELEVATOR_RUNTIME = 900; // Calibrated base time
const int ELEVATOR_UP_EXTRA = 300; // Extra time for upward movement
const int ELEVATOR_DOWN_EXTRA = 110; // Calibrated extra time for downward movement

// --- Global Objects & Variables ---
LiquidCrystal_I2C lcd(0x27, 16, 2); 
Servo servoLid;
Servo servoElevator;
DHT dht(DHT_PIN, DHT11);

String idToken = "";
unsigned long tokenExpireTime = 0;

uint8_t adxlAddr = 0;
uint8_t keypadAddr = 0;

int currentState = 0; // 0: CLOSED, 1: NORMAL, 2: MAXIMUM
bool isSecure = true;
bool isOpened = false;
bool isMoving = false;
String inputBuffer = "";
float lastX = 0, lastY = 0, lastZ = 0;
unsigned long lastFirebaseUpdate = 0;
unsigned long lastKeyScan = 0;
unsigned long lastLCDUpdate = 0;
bool keyReleased = true;

// --- Firebase REST Auth ---
void getAnonymousToken() {
  if (WiFi.status() != WL_CONNECTED) return;
  HTTPClient http;
  String url = "https://identitytoolkit.googleapis.com/v1/accounts:signUp?key=" + String(API_KEY);
  http.begin(url);
  http.addHeader("Content-Type", "application/json");
  int httpCode = http.POST("{\"returnSecureToken\":true}");
  if (httpCode == 200) {
    String payload = http.getString();
    int tokenStart = payload.indexOf("idToken\": \"") + 11;
    int tokenEnd = payload.indexOf("\"", tokenStart);
    idToken = payload.substring(tokenStart, tokenEnd);
    tokenExpireTime = millis() + 3000000; // Approx 50 mins
    Serial.println("[FIREBASE] Auth Success");
  }
  http.end();
}

// --- Firestore REST Update ---
void updateFirestore(float x, float y, float z, int vib, int waterRaw, float temp, bool secure, bool opened) {
  if (WiFi.status() != WL_CONNECTED) return;
  if (idToken == "" || millis() > tokenExpireTime) getAnonymousToken();
  if (idToken == "") return;

  HTTPClient http;
  String url = "https://firestore.googleapis.com/v1/projects/" + String(PROJECT_ID) + "/databases/(default)/documents/telemetry/latest?updateMask.fieldPaths=x&updateMask.fieldPaths=y&updateMask.fieldPaths=z&updateMask.fieldPaths=temp&updateMask.fieldPaths=isSecure&updateMask.fieldPaths=isOpened&updateMask.fieldPaths=uptime&updateMask.fieldPaths=lastVib&updateMask.fieldPaths=water&key=" + String(API_KEY);
  
  http.begin(url);
  http.addHeader("Authorization", "Bearer " + idToken);
  http.addHeader("Content-Type", "application/json");

  long r = millis() / 1000;
  char uptimeStr[16];
  sprintf(uptimeStr, "%02d:%02d:%02d", (int)(r/3600), (int)((r%3600)/60), (int)(r%60));

  String statusMsg = "STABLE";
  bool isFlood = (waterRaw > WATER_THRESHOLD);
  if (vib == HIGH) statusMsg = "VIBRATION DETECTED";
  if (isFlood) statusMsg = "FLOOD ALERT!";

  String json = "{ \"fields\": {";
  json += "\"x\": {\"doubleValue\": " + String(x) + "},";
  json += "\"y\": {\"doubleValue\": " + String(y) + "},";
  json += "\"z\": {\"doubleValue\": " + String(z) + "},";
  json += "\"temp\": {\"doubleValue\": " + String(isnan(temp) ? 0 : temp) + "},";
  json += "\"isSecure\": {\"booleanValue\": " + String(secure ? "true" : "false") + "},";
  json += "\"isOpened\": {\"booleanValue\": " + String(opened ? "true" : "false") + "},";
  json += "\"uptime\": {\"stringValue\": \"" + String(uptimeStr) + "\"},";
  json += "\"lastVib\": {\"stringValue\": \"" + String(statusMsg) + "\"},";
  json += "\"water\": {\"integerValue\": " + String(waterRaw) + "}";
  json += "} }";

  int httpCode = http.sendRequest("PATCH", json);
  if (httpCode <= 0) Serial.printf("[ERROR] Firestore Update Failed: %s\n", http.errorToString(httpCode).c_str());
  http.end();
}

// --- Direct Register ADXL345 Functions ---
bool initADXL345() {
  uint8_t addresses[] = {0x53, 0x1D}; 
  for (uint8_t addr : addresses) {
    Wire1.beginTransmission(addr);
    Wire1.write(0x2D); // POWER_CTL
    Wire1.write(0x08); // Start measure
    if (Wire1.endTransmission() == 0) {
      adxlAddr = addr;
      Wire1.beginTransmission(adxlAddr);
      Wire1.write(0x31); // DATA_FORMAT
      Wire1.write(0x0B); 
      if (Wire1.endTransmission() == 0) return true;
    }
  }
  adxlAddr = 0; // Ensure it's 0 if not found
  return false;
}

bool readADXL345(float &x, float &y, float &z) {
  if (adxlAddr == 0) return false;
  
  Wire1.beginTransmission(adxlAddr);
  Wire1.write(0x32); 
  if (Wire1.endTransmission() != 0) {
    adxlAddr = 0; // Mark as lost to stop spamming NACK attempts
    Serial.println("[SYSTEM] ADXL345 Connection Lost!");
    return false;
  }

  Wire1.requestFrom(adxlAddr, (uint8_t)6);
  if (Wire1.available() < 6) return false;

  int16_t rawX = Wire1.read() | (Wire1.read() << 8);
  int16_t rawY = Wire1.read() | (Wire1.read() << 8);
  int16_t rawZ = Wire1.read() | (Wire1.read() << 8);

  x = rawX * 0.0039;
  y = rawY * 0.0039;
  z = rawZ * 0.0039;
  return true;
}

// --- Direct Register PCF8574 Keypad Scan Function ---
void scanI2C2KeypadAddress() {
  for (uint8_t addr = 0x20; addr <= 0x3F; addr++) {
    Wire1.beginTransmission(addr);
    if (Wire1.endTransmission() == 0) {
      keypadAddr = addr;
      Serial.printf("[SYSTEM] Keypad module detected at I2C address: 0x%02X\n", addr);
      return;
    }
  }
  Serial.println("[WARNING] Keypad not found! Defaulting to address 0x20.");
  keypadAddr = 0x20;
}

char getDirectKey() {
  if (keypadAddr == 0) return 0;

  Wire1.beginTransmission(keypadAddr);
  Wire1.write(0xF0); 
  if (Wire1.endTransmission() != 0) {
    Serial.println("[SYSTEM] Keypad Connection Lost!");
    keypadAddr = 0; // Stop spamming NACK attempts
    return 0;
  }

  Wire1.requestFrom(keypadAddr, (uint8_t)1);
  if (!Wire1.available()) return 0;
  uint8_t cols = Wire1.read() & 0xF0;

  if (cols == 0xF0) {
    keyReleased = true; 
    return 0;
  }

  if (!keyReleased) return 0;
  delay(25); 

  Wire1.beginTransmission(keypadAddr);
  Wire1.write(0x0F); 
  Wire1.endTransmission();

  Wire1.requestFrom(keypadAddr, (uint8_t)1);
  if (!Wire1.available()) return 0;
  uint8_t rows = Wire1.read() & 0x0F;

  Wire1.beginTransmission(keypadAddr);
  Wire1.write(0xFF);
  Wire1.endTransmission();

  int rowIndex = -1;
  if ((rows & 0x01) == 0) rowIndex = 0;
  else if ((rows & 0x02) == 0) rowIndex = 1;
  else if ((rows & 0x04) == 0) rowIndex = 2;
  else if ((rows & 0x08) == 0) rowIndex = 3;

  int colIndex = -1;
  if ((cols & 0x10) == 0) colIndex = 0;
  else if ((cols & 0x20) == 0) colIndex = 1;
  else if ((cols & 0x40) == 0) colIndex = 2;
  else if ((cols & 0x80) == 0) colIndex = 3;

  if (rowIndex != -1 && colIndex != -1) {
    const char keyLayout[4][4] = {
      {'1', '2', '3', 'A'},
      {'4', '5', '6', 'B'},
      {'7', '8', '9', 'C'},
      {'*', '0', '#', 'D'}
    };
    keyReleased = false; 
    return keyLayout[rowIndex][colIndex];
  }
  return 0;
}

// --- Power-Safe Sequential Servo Driving Routine (Lid First) ---
void openLid() {
  isMoving = true;
  Serial.println("[ACTUATORS] Opening Lid...");
  servoLid.attach(SERVO_LID_PIN);
  delay(100);
  servoLid.write(LID_OPEN);
  delay(1200);              
  servoLid.detach(); 
  isMoving = false;
}

void closeLid() {
  isMoving = true;
  Serial.println("[ACTUATORS] Closing Lid...");
  servoLid.attach(SERVO_LID_PIN);
  delay(100);
  servoLid.write(LID_CLOSED);
  delay(1200);              
  servoLid.detach(); 
  isMoving = false;
}

void moveElevator(bool up, int duration) {
  if (duration <= 0) return;
  isMoving = true;
  Serial.printf("[ACTUATORS] %s Elevator for %d ms...\n", up ? "Raising" : "Lowering", duration);
  servoElevator.attach(SERVO_ELEVATOR_PIN);
  delay(50);
  servoElevator.write(up ? ELEVATOR_UP : ELEVATOR_DOWN);
  delay(duration);
  servoElevator.write(ELEVATOR_STOP);
  delay(50);
  servoElevator.detach();
  isMoving = false;
}

void updateSystemState(int target) {
  if (target == currentState) return;
  Serial.printf("[SYSTEM] Transitioning from State %d to %d\n", currentState, target);
  
  if (target > currentState) {
    // Upward movement: Lid opens FIRST, then Elevator starts
    if (currentState == 0) {
      openLid();
      delay(1500); // Strict safety delay to ensure lid is fully clear
    }
    int moveTime = (target - currentState) * (ELEVATOR_RUNTIME + ELEVATOR_UP_EXTRA);
    moveElevator(true, moveTime);
  } else {
    // Downward movement: Elevator must lower FIRST before lid closes
    int moveTime = (currentState - target) * (ELEVATOR_RUNTIME + ELEVATOR_DOWN_EXTRA);
    moveElevator(false, moveTime);
    if (target == 0) {
      delay(1500); // Ensure elevator is fully docked before closing lid
      closeLid();
    }
  }
  
  currentState = target;
  isSecure = (currentState == 0);
  isOpened = (currentState > 0);
}

void setLid(bool open) {
  // Legacy support function
  updateSystemState(open ? 1 : 0);
}

// --- LCD Status Display ---
void updateLCD(float temp, bool secure, bool opened, int vib, int waterRaw) {
  lcd.clear();
  lcd.setCursor(0, 0);
  if (waterRaw > WATER_THRESHOLD) lcd.print("! FLOOD ALERT !");
  else if (vib == HIGH) lcd.print("! VIB DETECTED !");
  else if (secure) lcd.print("SYSTEM: SECURE");
  else lcd.print("SYSTEM: OPENED");

  lcd.setCursor(0, 1);
  if (inputBuffer.length() > 0) {
    lcd.print("CODE: ");
    for (int i=0; i<inputBuffer.length(); i++) lcd.print("*");
  } else {
    lcd.print(opened ? "UNLOCKED" : "LOCKED");
  }
}

void setup() {
  WRITE_PERI_REG(RTC_CNTL_BROWN_OUT_REG, 0); // Disable hardware brownout reset
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n===== ARTEMIS ARTIFACT SAFE SYSTEM =====");
  Serial.println("[BOOT] Connecting to WiFi...");

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  int wifiTimeout = 0;
  while (WiFi.status() != WL_CONNECTED && wifiTimeout < 30) {
    delay(500);
    Serial.print(".");
    wifiTimeout++;
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\n[BOOT] WiFi Connected successfully!");
    getAnonymousToken();
  } else {
    Serial.println("\n[BOOT] WiFi Connection Timeout! Running in offline backup mode.");
  }

  // Force I2C line pull-ups to prevent hangs if modules are unplugged/floating
  pinMode(SDA1, INPUT_PULLUP);
  pinMode(SCL1, INPUT_PULLUP);
  pinMode(SDA_LCD, INPUT_PULLUP);
  pinMode(SCL_LCD, INPUT_PULLUP);

  // Initialize Dedicated LCD Bus (Wire)
  Wire.begin(SDA_LCD, SCL_LCD);
  Wire.setClock(100000);
  
  // Initialize LCD
  lcd.init();
  lcd.backlight();
  lcd.setCursor(0, 0);
  lcd.print("ARTEMIS SYSTEM");
  lcd.setCursor(0, 1);
  lcd.print("BOOTING...");
  
  // Initialize Shared Bus (Wire1) for ADXL345 and Keypad
  Wire1.begin(SDA1, SCL1);
  Wire1.setClock(100000);
  Wire1.setTimeOut(50); 
  
  Serial.println("[BOOT] Shared I2C Bus initialized. Testing ADXL345...");
  if (initADXL345()) {
    Serial.printf("[SYSTEM] ADXL345 initialized at address 0x%02X\n", adxlAddr);
  } else {
    Serial.println("[ERROR] ADXL345 Accelerometer was not found!");
  }

  Serial.println("[BOOT] Scanning for keypad on Shared Bus...");
  scanI2C2KeypadAddress();

  pinMode(VIB_PIN, INPUT);
  pinMode(WATER_PIN, INPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  dht.begin();

  // Initialize system to STARTUP state (Lid opens first, then elevator rises)
  updateSystemState(1);
  
  // Initial Firestore Update
  if (WiFi.status() == WL_CONNECTED) {
    float x=0, y=0, z=1.0;
    readADXL345(x, y, z);
    updateFirestore(x, y, z, digitalRead(VIB_PIN), digitalRead(WATER_PIN), dht.readTemperature(), isSecure, isOpened);
  }
  
  Serial.println("[SYSTEM] Active Monitoring Online.");
}

void loop() {
  float temp = dht.readTemperature();
  float x = 0, y = 0, z = 1.0; 
  bool adxlSuccess = readADXL345(x, y, z);
  int vibTrigger = digitalRead(VIB_PIN);
  int waterRaw = analogRead(WATER_PIN);

  if (!adxlSuccess) {
    // Generate simulated noise for Python Seismometer visualization if sensor is missing
    x = (random(-10, 11) / 1000.0);
    y = (random(-10, 11) / 1000.0);
    z = 1.0 + (random(-10, 11) / 1000.0);
  }

  // Standardized telemetry stream prefix for the Python Seismometer
  //Serial.printf("SEIS:%.2f,%.2f,%.2f,%d,%d\n", x, y, z, vibTrigger, waterRaw);

  // Periodic Firestore Upload (Every 3 seconds)
  if (millis() - lastFirebaseUpdate > 3000) {
    lastFirebaseUpdate = millis();
    updateFirestore(x, y, z, vibTrigger, waterRaw, temp, isSecure, isOpened);
  }

  // Periodic LCD Update (Every 1 second)
  if (millis() - lastLCDUpdate > 1000) {
    lastLCDUpdate = millis();
    updateLCD(temp, isSecure, isOpened, vibTrigger, waterRaw);
  }

  // --- Sensor Logic & Actuator Control ---
  bool vibrationDetected = (vibTrigger == HIGH);
  if (adxlSuccess) {
    float deltaX = abs(x - lastX);
    float deltaY = abs(y - lastY);
    float deltaZ = abs(z - lastZ);
    if (lastX != 0 || lastY != 0 || lastZ != 0) {
      if (deltaX > EQ_THRESHOLD || deltaY > EQ_THRESHOLD || deltaZ > EQ_THRESHOLD) {
        vibrationDetected = true;
      }
    }
  }

  if (vibrationDetected && !isMoving) {
    if (currentState > 0) {
      Serial.println("\n[ALERT] VIBRATION DETECTED! SECURING (Elevator down first, then Lid close)...");
      // Continuous buzzer for 5 seconds during earthquake alert
      digitalWrite(BUZZER_PIN, HIGH);
      updateSystemState(0);
      delay(5000); 
      digitalWrite(BUZZER_PIN, LOW);
      inputBuffer = "";
    }
  } else if (waterRaw > WATER_THRESHOLD) {
    if (currentState == 0) {  
      Serial.println("\n[ALERT] FLOOD DETECTED (CLOSED)! OPENING TO NORMAL RANGE...");
      for(int i=0; i<3; i++) { digitalWrite(BUZZER_PIN, HIGH); delay(100); digitalWrite(BUZZER_PIN, LOW); delay(100); }
      updateSystemState(1);
    } else if (currentState == 1) {
      Serial.println("\n[ALERT] FLOOD DETECTED (NORMAL)! RISING TO MAXIMUM...");
      for(int i=0; i<3; i++) { digitalWrite(BUZZER_PIN, HIGH); delay(100); digitalWrite(BUZZER_PIN, LOW); delay(100); }
      updateSystemState(2);
    }
  }

  if (adxlSuccess) {
    lastX = x; lastY = y; lastZ = z;
  }

  // Always allow keypad input to toggle or reset state
  handleSecurityInput();

  delay(15); // Yield core processing (~66Hz sample rate)
}

void handleSecurityInput() {
  if (millis() - lastKeyScan > 150) {
    lastKeyScan = millis();
    char codeChar = getDirectKey();

    if (codeChar != 0) {
      Serial.print("[KEYPAD] Input Registered: ");
      Serial.println(codeChar);

      if (codeChar == '#') { 
        if (inputBuffer == PASSWORD) {
          digitalWrite(BUZZER_PIN, HIGH); delay(200); digitalWrite(BUZZER_PIN, LOW);
          if (currentState == 0) {
            Serial.println("[KEYPAD] CODE ACCEPTED. Manually rising artifact.");
            updateSystemState(1);
          } else {
            Serial.println("[KEYPAD] CODE ACCEPTED. Securing artifact (Lowering).");
            updateSystemState(0);
          }
          // Trigger immediate Firestore and LCD update
          float temp = dht.readTemperature();
          float x = 0, y = 0, z = 1.0;
          readADXL345(x, y, z);
          updateLCD(temp, isSecure, isOpened, digitalRead(VIB_PIN), digitalRead(WATER_PIN));
          updateFirestore(x, y, z, digitalRead(VIB_PIN), digitalRead(WATER_PIN), temp, isSecure, isOpened);
        } else {
          Serial.println("[KEYPAD] INVALID CODE. Try again.");
          digitalWrite(BUZZER_PIN, HIGH); delay(600); digitalWrite(BUZZER_PIN, LOW);
          lcd.setCursor(0, 1);
          lcd.print(" INVALID CODE! ");
          delay(1000);
        }
        inputBuffer = "";
      } 
      else if (codeChar == '*') { 
        inputBuffer = "";
        Serial.println("[KEYPAD] Entry cleared.");
        updateLCD(dht.readTemperature(), isSecure, isOpened, digitalRead(VIB_PIN), digitalRead(WATER_PIN));
      } 
      else {
        inputBuffer += codeChar;
        updateLCD(dht.readTemperature(), isSecure, isOpened, digitalRead(VIB_PIN), digitalRead(WATER_PIN));
      }
    }
  }
}
