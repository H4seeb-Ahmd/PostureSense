#include <Wire.h>
#include <math.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>

// BLE UUIDs (Nordic UART Service style)
#define SERVICE_UUID           "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define CHARACTERISTIC_RX_UUID "6E400002-B5A3-F393-E0A9-E50E24DCCA9E" // App -> ESP32
#define CHARACTERISTIC_TX_UUID "6E400003-B5A3-F393-E0A9-E50E24DCCA9E" // ESP32 -> App

// Hardware Pins
const int MPU_ADDR = 0x68;
const int MPU_VCC_PIN = 3; // MPU6050 VCC
const int SDA_PIN = 6;     // MPU6050 SDA
const int SCL_PIN = 7;     // MPU6050 SCL
const int BUTTON_PIN = 4;  // Active-low push button to GND
const int MOTOR_PIN = 10;  // 1k ohm -> 2N2222 base

// System Power / Sleep State
bool isSystemActive = true;

// Baselines and Thresholds
float baseX = 0, baseZ = 0, gyroY_offset = 0;
float currentAngleY = 0;
float forwardThresholdX = 25.0;               // Forward slouch threshold [x] (degrees: vibrates from x to 90)
float backThresholdX = 25.0;                  // Backward slouch threshold [y] (degrees: vibrates from 360-y to 90)
unsigned long slouchTimeThresholdMs = 5000;   // Default vibration delay (ms)
const unsigned long RECOVERY_HOLD_MS = 200;  // Optimal angle hold time to stop vibration when delay > 0

// Temporal & Slouch Logic Variables
unsigned long prevTime = 0;
unsigned long slouchStartTime = 0;
unsigned long recoveryStartTime = 0;
bool isSlouching = false;
bool isVibrating = false;
bool isRecovering = false;
unsigned long lastBleNotifyTime = 0;

// Button Press, Hold & Multi-Tap Logic Variables
bool rawButtonState = HIGH;
bool debouncedButtonState = HIGH;
unsigned long lastDebounceTime = 0;
const unsigned long DEBOUNCE_DELAY = 30;

unsigned long buttonPressStartTime = 0;
bool isButtonHeld = false;
bool longPressTriggered = false;
const unsigned long LONG_PRESS_DURATION = 1500; // 1.5s hold to set threshold

uint8_t tapCount = 0;
unsigned long lastTapReleaseTime = 0;
const unsigned long MULTI_TAP_WINDOW = 800; // Max ms between taps

// BLE State
BLEServer *pServer = nullptr;
BLECharacteristic *pTxCharacteristic = nullptr;
bool bleDeviceConnected = false;
String pendingBleCommand = "";
bool hasPendingBleCommand = false;

// Forward declarations
void resetSlouchState();
void calibrateSensor();
void setSystemState(bool active);
void sendAppTelemetry(float printX);

void resetSlouchState() {
  isSlouching = false;
  isVibrating = false;
  isRecovering = false;
  digitalWrite(MOTOR_PIN, LOW);
}

float normalize360(float angle) {
  angle = fmod(angle, 360.0);
  if (angle < 0) {
    angle += 360.0;
  }
  return angle;
}

// Forward tilt -> 0..180 (e.g., 20.0, 30.0)
// Backward tilt -> 360 - angle (e.g., 340.0 for 20 deg back, 330.0 for 30 deg back)
float getDisplayAngle(float normX) {
  float ang = normalize360(normX);
  if (ang == 0.0f) {
    return 0.0f;
  }
  return 360.0f - ang;
}

// Signed tilt magnitude: positive = forward (0..180), negative = backward (-180..0)
float getSignedTiltMagnitude(float normX) {
  float disp = getDisplayAngle(normX);
  if (disp <= 180.0f) {
    return disp;
  } else {
    return disp - 360.0f;
  }
}

// Magnitude of slouch (0..180 deg) for either forward or backward tilt
float getSlouchMagnitude(float normX) {
  return fabsf(getSignedTiltMagnitude(normX));
}

// Forward: vibrates from x to 90 deg; Backward: vibrates from y to 90 deg (360-y on display)
bool isPastSlouchThreshold(float normX) {
  float signedMag = getSignedTiltMagnitude(normX);
  if (signedMag >= 0.0f) {
    return (signedMag >= forwardThresholdX && signedMag <= 90.0f);
  } else {
    float backMag = -signedMag;
    return (backMag >= backThresholdX && backMag <= 90.0f);
  }
}

void bleSendLine(const String &msg) {
  Serial.println(msg);
  if (bleDeviceConnected && pTxCharacteristic != nullptr) {
    String payload = msg + "\n";
    pTxCharacteristic->setValue(payload.c_str());
    pTxCharacteristic->notify();
  }
}

class MyServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer *server) override {
    bleDeviceConnected = true;
    Serial.println("[BLE] Phone connected");
  }

  void onDisconnect(BLEServer *server) override {
    bleDeviceConnected = false;
    Serial.println("[BLE] Phone disconnected, restarting advertising...");
    server->getAdvertising()->start();
  }
};

class MyRxCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *pCharacteristic) override {
    String rxValue = pCharacteristic->getValue().c_str();
    rxValue.trim();
    if (rxValue.length() > 0 && !hasPendingBleCommand) {
      pendingBleCommand = rxValue;
      hasPendingBleCommand = true;
    }
  }
};

void initBLE() {
  BLEDevice::init("PostureMonitor-C3");
  pServer = BLEDevice::createServer();
  pServer->setCallbacks(new MyServerCallbacks());

  BLEService *pService = pServer->createService(SERVICE_UUID);

  pTxCharacteristic = pService->createCharacteristic(
      CHARACTERISTIC_TX_UUID,
      BLECharacteristic::PROPERTY_NOTIFY | BLECharacteristic::PROPERTY_READ);
  pTxCharacteristic->addDescriptor(new BLE2902());

  BLECharacteristic *pRxCharacteristic = pService->createCharacteristic(
      CHARACTERISTIC_RX_UUID,
      BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  pRxCharacteristic->setCallbacks(new MyRxCallbacks());

  pService->start();
  BLEAdvertising *pAdvertising = BLEDevice::getAdvertising();
  pAdvertising->addServiceUUID(SERVICE_UUID);
  pAdvertising->setScanResponse(true);
  BLEDevice::startAdvertising();
  Serial.println("[BLE] Advertising as PostureMonitor-C3");
}

void wakeMPU6050() {
  pinMode(MPU_VCC_PIN, OUTPUT);
  digitalWrite(MPU_VCC_PIN, HIGH);
  delay(80);

  Wire.begin(SDA_PIN, SCL_PIN);
  delay(20);

  Wire.beginTransmission(MPU_ADDR);
  Wire.write(0x6B); // PWR_MGMT_1
  Wire.write(0x00); // Wake up
  Wire.endTransmission(true);

  Wire.beginTransmission(MPU_ADDR);
  Wire.write(0x1B); // GYRO_CONFIG
  Wire.write(0x08); // +/- 500 deg/s
  Wire.endTransmission(true);
  delay(50);
}

void sleepMPU6050() {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(0x6B); // PWR_MGMT_1
  Wire.write(0x40); // Sleep bit
  Wire.endTransmission(true);
  delay(10);

  Wire.end();
  pinMode(SDA_PIN, INPUT);
  pinMode(SCL_PIN, INPUT);

  pinMode(MPU_VCC_PIN, OUTPUT);
  digitalWrite(MPU_VCC_PIN, LOW);
}

void calibrateSensor() {
  bleSendLine("[CALIBRATE] Zeroing all axes to 0...");
  long sumUserX = 0, sumUserY = 0, sumUserZ = 0, sumGyroUserY = 0;

  for (int i = 0; i < 200; i++) {
    Wire.beginTransmission(MPU_ADDR);
    Wire.write(0x3B);
    Wire.endTransmission(false);
    Wire.requestFrom(MPU_ADDR, 14, true);

    int16_t physX = Wire.read() << 8 | Wire.read();
    int16_t physY = Wire.read() << 8 | Wire.read();
    int16_t physZ = Wire.read() << 8 | Wire.read();
    for (int j = 0; j < 2; j++) Wire.read(); // Skip Temp

    int16_t physGyroX = Wire.read() << 8 | Wire.read();
    int16_t physGyroY = Wire.read() << 8 | Wire.read();
    int16_t physGyroZ = Wire.read() << 8 | Wire.read();
    (void)physGyroX;
    (void)physGyroZ;

    sumUserX += physX;
    sumUserY += physY;
    sumUserZ += physZ;
    sumGyroUserY += physGyroY;

    delay(10);
  }

  float avgUserX = (sumUserX / 200.0) / 16384.0;
  float avgUserY = (sumUserY / 200.0) / 16384.0;
  float avgUserZ = (sumUserZ / 200.0) / 16384.0;

  baseX = atan2(avgUserZ, avgUserY) * 180.0 / PI;
  baseZ = atan2(avgUserX, avgUserY) * 180.0 / PI;
  gyroY_offset = sumGyroUserY / 200.0;

  currentAngleY = 0.0;
  prevTime = millis();
  resetSlouchState();

  bleSendLine("Zeroed! System is at 0, 0, 0");
}

void setSystemState(bool active) {
  isSystemActive = active;
  tapCount = 0;
  isButtonHeld = false;
  longPressTriggered = false;
  resetSlouchState();

  if (isSystemActive) {
    bleSendLine(">>> SYSTEM ON (ACTIVE) <<<");
    wakeMPU6050();
    calibrateSensor();
  } else {
    bleSendLine(">>> SYSTEM OFF (SLEEP MODE) <<<");
    sleepMPU6050();
  }
}

void setThresholdFromCurrentAngle(float printX) {
  float signedMag = getSignedTiltMagnitude(printX);
  float mag = fabsf(signedMag);
  if (mag > 1.0f && mag <= 90.0f) {
    if (signedMag >= 0.0f) {
      forwardThresholdX = mag;
      bleSendLine(">>> NEW FWD THRESHOLD SET BY HOLD: " + String(forwardThresholdX, 1) + " deg <<<");
    } else {
      backThresholdX = mag;
      bleSendLine(">>> NEW BACK THRESHOLD SET BY HOLD: " + String(backThresholdX, 1) + " deg <<<");
    }
  } else {
    bleSendLine("[ERROR] Slouch forward or back to set a valid threshold.");
  }
}

void sendAppTelemetry(float printX) {
  float dispAngle = getDisplayAngle(printX);
  float delaySec = slouchTimeThresholdMs / 1000.0f;
  String status = isSystemActive ? "ON" : "OFF";

  String line = "Angle: " + String(dispAngle, 1) +
                " | Fwd: " + String(forwardThresholdX, 1) +
                " | Back: " + String(backThresholdX, 1) +
                " | Delay: " + String(delaySec, 1) +
                "s | Status: " + status;
  bleSendLine(line);
}

void applyForwardAngle(float newAngle) {
  if (newAngle >= 5.0f && newAngle <= 90.0f) {
    forwardThresholdX = newAngle;
    bleSendLine("ACK,SET_FWD_ANGLE:" + String(forwardThresholdX, 1));
  } else {
    bleSendLine("ERR,FWD_ANGLE_OUT_OF_RANGE (5..90 deg)");
  }
}

void applyBackAngle(float newAngle) {
  if (newAngle >= 5.0f && newAngle <= 90.0f) {
    backThresholdX = newAngle;
    bleSendLine("ACK,SET_BACK_ANGLE:" + String(backThresholdX, 1));
  } else {
    bleSendLine("ERR,BACK_ANGLE_OUT_OF_RANGE (5..90 deg)");
  }
}

void applyDelayValue(String rawVal) {
  rawVal.trim();
  rawVal.toLowerCase();
  long newDelayMs = -1;

  if (rawVal.endsWith("s") && !rawVal.endsWith("ms")) {
    String numPart = rawVal.substring(0, rawVal.length() - 1);
    numPart.trim();
    float secVal = numPart.toFloat();
    if (secVal > 0.0f) {
      newDelayMs = lroundf(secVal * 1000.0f);
    }
  } else {
    if (rawVal.endsWith("ms")) {
      rawVal = rawVal.substring(0, rawVal.length() - 2);
      rawVal.trim();
    }
    newDelayMs = rawVal.toInt();
  }

  if (newDelayMs >= 0 && newDelayMs <= 120000) {
    slouchTimeThresholdMs = (unsigned long)newDelayMs;
    resetSlouchState();
    bleSendLine("ACK,SET_DELAY_MS:" + String(slouchTimeThresholdMs));
  } else {
    bleSendLine("ERR,DELAY_OUT_OF_RANGE (0..120000 ms)");
  }
}

void handleAppCommand(String cmd, float currentPrintX) {
  cmd.trim();
  if (cmd.length() == 0) return;

  String upper = cmd;
  upper.toUpperCase();

  if (upper == "ZERO") {
    if (!isSystemActive) {
      setSystemState(true);
    } else {
      calibrateSensor();
    }
    bleSendLine("ACK,ZERO");
  } else if (upper.startsWith("FWD ")) {
    applyForwardAngle(cmd.substring(4).toFloat());
  } else if (upper.startsWith("FWD:")) {
    applyForwardAngle(cmd.substring(4).toFloat());
  } else if (upper.startsWith("SET_FWD:")) {
    applyForwardAngle(cmd.substring(8).toFloat());
  } else if (upper.startsWith("BACK ")) {
    applyBackAngle(cmd.substring(5).toFloat());
  } else if (upper.startsWith("BACK:")) {
    applyBackAngle(cmd.substring(5).toFloat());
  } else if (upper.startsWith("SET_BACK:")) {
    applyBackAngle(cmd.substring(9).toFloat());
  } else if (upper.startsWith("SET_ANGLE:")) {
    applyForwardAngle(cmd.substring(10).toFloat());
  } else if (upper.startsWith("ANGLE ")) {
    applyForwardAngle(cmd.substring(6).toFloat());
  } else if (upper.startsWith("SET_DELAY_MS:")) {
    applyDelayValue(cmd.substring(13));
  } else if (upper.startsWith("DELAY ")) {
    applyDelayValue(cmd.substring(6));
  } else if (upper.startsWith("DELAY:")) {
    applyDelayValue(cmd.substring(6));
  } else if (upper.startsWith("DELAY_MS:")) {
    applyDelayValue(cmd.substring(9));
  } else if (upper == "GET_STATE") {
    sendAppTelemetry(currentPrintX);
  } else {
    bleSendLine("ERR,UNKNOWN_CMD: Use FWD <x>, BACK <y>, or DELAY <ms|s>");
  }
}

void setup() {
  Serial.begin(115200);

  pinMode(MPU_VCC_PIN, OUTPUT);
  digitalWrite(MPU_VCC_PIN, HIGH);
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  pinMode(MOTOR_PIN, OUTPUT);
  digitalWrite(MOTOR_PIN, LOW);

  initBLE();

  delay(200);
  wakeMPU6050();
  delay(1500);
  calibrateSensor();
}

void loop() {
  unsigned long now = millis();

  // Debounce button input
  bool reading = digitalRead(BUTTON_PIN);
  if (reading != rawButtonState) {
    rawButtonState = reading;
    lastDebounceTime = now;
  }
  if ((now - lastDebounceTime) > DEBOUNCE_DELAY) {
    debouncedButtonState = rawButtonState;
  }

  float printX = 0.0;
  float printZ = 0.0;

  if (isSystemActive) {
    Wire.beginTransmission(MPU_ADDR);
    Wire.write(0x3B);
    Wire.endTransmission(false);
    Wire.requestFrom(MPU_ADDR, 14, true);

    float physX = (int16_t)(Wire.read() << 8 | Wire.read()) / 16384.0;
    float physY = (int16_t)(Wire.read() << 8 | Wire.read()) / 16384.0;
    float physZ = (int16_t)(Wire.read() << 8 | Wire.read()) / 16384.0;
    for (int i = 0; i < 2; i++) Wire.read(); // Skip Temp
    int16_t physGyroX = Wire.read() << 8 | Wire.read();
    int16_t physGyroY = Wire.read() << 8 | Wire.read();
    int16_t physGyroZ = Wire.read() << 8 | Wire.read();
    (void)physGyroX;
    (void)physGyroZ;

    float absAngleX = atan2(physZ, physY) * 180.0 / PI;
    float absAngleZ = atan2(physX, physY) * 180.0 / PI;

    float finalAngleX = absAngleX - baseX;
    float finalAngleZ = absAngleZ - baseZ;

    float dt = (now - prevTime) / 1000.0;
    prevTime = now;

    float gyroRateY = (physGyroY - gyroY_offset) / 65.5;
    currentAngleY += gyroRateY * dt;

    printX = normalize360(finalAngleX);
    printZ = normalize360(finalAngleZ);
  }

  // Handle any command received from phone app over BLE
  if (hasPendingBleCommand) {
    String cmdCopy = pendingBleCommand;
    hasPendingBleCommand = false;
    handleAppCommand(cmdCopy, printX);
  }

  // Button Press, Hold, and Triple-Tap Handling
  bool buttonPressed = (debouncedButtonState == LOW);

  if (buttonPressed) {
    if (!isButtonHeld) {
      isButtonHeld = true;
      longPressTriggered = false;
      buttonPressStartTime = now;
    } else if (isSystemActive && !longPressTriggered && (now - buttonPressStartTime >= LONG_PRESS_DURATION)) {
      longPressTriggered = true;
      tapCount = 0;
      setThresholdFromCurrentAngle(printX);
    }
  } else {
    if (isButtonHeld) {
      unsigned long holdDuration = now - buttonPressStartTime;
      isButtonHeld = false;

      if (!longPressTriggered && holdDuration > 10 && holdDuration < LONG_PRESS_DURATION) {
        tapCount++;
        lastTapReleaseTime = now;

        if (tapCount >= 3) {
          setSystemState(!isSystemActive);
        }
      }
    }
  }

  if (!isButtonHeld && tapCount > 0 && tapCount < 3 && (now - lastTapReleaseTime > MULTI_TAP_WINDOW)) {
    if (isSystemActive && tapCount == 1) {
      calibrateSensor();
    }
    tapCount = 0;
  }

  // Slouch Detection Logic (Forward or Back Slouch, Only when ON)
  if (isSystemActive) {
    if (isPastSlouchThreshold(printX)) {
      isRecovering = false; // Slouching again resets the 5s optimal-angle hold
      if (!isSlouching) {
        isSlouching = true;
        slouchStartTime = now;
      }
      if (!isVibrating && (now - slouchStartTime >= slouchTimeThresholdMs)) {
        isVibrating = true;
        digitalWrite(MOTOR_PIN, HIGH);
      }
    } else {
      if (isVibrating && slouchTimeThresholdMs > 0) {
        if (!isRecovering) {
          isRecovering = true;
          recoveryStartTime = now;
        } else if (now - recoveryStartTime >= RECOVERY_HOLD_MS) {
          resetSlouchState();
        }
      } else {
        resetSlouchState();
      }
    }

    if (now - lastBleNotifyTime >= 200) {
      lastBleNotifyTime = now;
      sendAppTelemetry(printX);
    }
  } else if (now - lastBleNotifyTime >= 1000) {
    lastBleNotifyTime = now;
    sendAppTelemetry(0.0f);
  }

  delay(20);
}
