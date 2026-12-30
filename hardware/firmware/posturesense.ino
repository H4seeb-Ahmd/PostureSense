#include <Wire.h>
#include <math.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include "driver/gpio.h"

// BLE UUIDs (Nordic UART Service style)
#define SERVICE_UUID           "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define CHARACTERISTIC_RX_UUID "6E400002-B5A3-F393-E0A9-E50E24DCCA9E" // App -> ESP32
#define CHARACTERISTIC_TX_UUID "6E400003-B5A3-F393-E0A9-E50E24DCCA9E" // ESP32 -> App

// Hardware Pins (unchanged)
const int MPU_ADDR = 0x68;
const int MPU_VCC_PIN = 3; // MPU6050 VCC
const int SDA_PIN = 6;     // MPU6050 SDA
const int SCL_PIN = 7;     // MPU6050 SCL
const int BUTTON_PIN = 4;  // Active-low push button to GND
const int MOTOR_PIN = 10;  // 1k ohm -> 2N2222 base

// Flip to +1.0f only if the angle briefly kicks the wrong way during fast tilts
const float GYRO_X_SIGN = -1.0f;

// System Power / Sleep State
bool isSystemActive = true;
bool wireInitialized = false;
bool mpuReady = false;
bool hasValidCalibration = false;
uint8_t consecutiveReadFailures = 0;
unsigned long lastRecoveryAttemptMs = 0;
const unsigned long RECOVERY_RETRY_MS = 1500;

// Baselines and Thresholds
float baseX = 0.0f, baseZ = 0.0f;
float gyroX_offset = 0.0f, gyroY_offset = 0.0f;
float filteredAngleX = 0.0f;
float currentAngleY = 0.0f;
float lastValidPrintX = 0.0f;

float forwardThresholdX = 25.0f;             // Forward slouch threshold [x] (degrees: vibrates from x to 90)
float backThresholdX = 25.0f;                // Backward slouch threshold [y] (degrees: vibrates from 360-y to 90)
unsigned long slouchTimeThresholdMs = 5000;  // Default vibration delay (ms)
const unsigned long RECOVERY_HOLD_MS = 200;  // Optimal angle hold time to stop vibration when delay > 0

// Motor Soft-Start State (reduces Switched Vbat inrush droop)
int motorPwm = 0;
const int MOTOR_START_PWM = 120;
const int MOTOR_RAMP_STEP = 45;
unsigned long motorStopTime = 0;
const unsigned long MOTOR_SPINDOWN_MS = 400; // Keep vibration-rejection filter active while motor coasts down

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
bool wakeMPU6050();
bool recoverI2CBus();
void sleepMPU6050();
bool calibrateSensor();
void setSystemState(bool active);
void sendAppTelemetry(float printX);

void resetSlouchState() {
  if (isVibrating || motorPwm > 0) {
    motorStopTime = millis();
  }
  isSlouching = false;
  isVibrating = false;
  isRecovering = false;
  motorPwm = 0;
  analogWrite(MOTOR_PIN, 0);
}

void updateMotorOutput() {
  if (isVibrating) {
    if (motorPwm < 255) {
      motorPwm = (motorPwm == 0) ? MOTOR_START_PWM : min(255, motorPwm + MOTOR_RAMP_STEP);
      analogWrite(MOTOR_PIN, motorPwm);
    }
  } else if (motorPwm != 0) {
    motorPwm = 0;
    analogWrite(MOTOR_PIN, 0);
    motorStopTime = millis();
  }
}

float normalize360(float angle) {
  angle = fmodf(angle, 360.0f);
  if (angle < 0.0f) {
    angle += 360.0f;
  }
  if (angle >= 360.0f) {
    angle = 0.0f;
  }
  return angle;
}

float wrap180(float angle) {
  angle = fmodf(angle + 180.0f, 360.0f);
  if (angle < 0.0f) {
    angle += 360.0f;
  }
  return angle - 180.0f;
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
// Bad angle anywhere outside [0, forwardThresholdX] and [360 - backThresholdX, 360]
bool isPastSlouchThreshold(float normX) {
  float disp = getDisplayAngle(normX);
  bool inForwardSafe = (disp >= 0.0f && disp <= forwardThresholdX);
  bool inBackwardSafe = (disp >= (360.0f - backThresholdX) && disp <= 360.0f);
  return !(inForwardSafe || inBackwardSafe);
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

bool writeMPUReg(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(reg);
  Wire.write(val);
  return (Wire.endTransmission(true) == 0);
}

bool readMPUReg(uint8_t reg, uint8_t &val) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(true) != 0) {
    return false;
  }
  if (Wire.requestFrom(MPU_ADDR, 1, true) != 1) {
    return false;
  }
  val = Wire.read();
  return true;
}

bool configureMPU6050() {
  for (int i = 0; i < 5; i++) {
    bool ok = true;
    ok &= writeMPUReg(0x6B, 0x00); // Wake up (internal 8 MHz oscillator)
    delay(10);
    ok &= writeMPUReg(0x19, 0x09); // Sample rate = 100 Hz (with DLPF enabled)
    ok &= writeMPUReg(0x1A, 0x06); // DLPF = 5 Hz (suppresses 150-250 Hz motor vibration)
    ok &= writeMPUReg(0x1B, 0x08); // Gyro +/- 500 deg/s (65.5 LSB/deg/s)
    ok &= writeMPUReg(0x1C, 0x00); // Accel +/- 2g (16384 LSB/g)

    uint8_t pwrMgmt = 0xFF;
    if (ok && readMPUReg(0x6B, pwrMgmt) && ((pwrMgmt & 0x40) == 0)) {
      delay(40);
      return true;
    }
    delay(30);
  }
  return false;
}

bool readMPURaw(int16_t &ax, int16_t &ay, int16_t &az,
                int16_t &gx, int16_t &gy, int16_t &gz) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(0x3B);
  if (Wire.endTransmission(true) != 0) {
    return false;
  }
  if (Wire.requestFrom(MPU_ADDR, 14, true) != 14) {
    return false;
  }

  ax = (int16_t)((Wire.read() << 8) | Wire.read());
  ay = (int16_t)((Wire.read() << 8) | Wire.read());
  az = (int16_t)((Wire.read() << 8) | Wire.read());
  (void)Wire.read();
  (void)Wire.read(); // Skip Temp
  gx = (int16_t)((Wire.read() << 8) | Wire.read());
  gy = (int16_t)((Wire.read() << 8) | Wire.read());
  gz = (int16_t)((Wire.read() << 8) | Wire.read());

  // Reject silent brownout-to-sleep (all 0) and failed bus reads (all -1 -> 135 deg)
  if ((ax == 0 && ay == 0 && az == 0) ||
      (ax == -1 && ay == -1 && az == -1)) {
    return false;
  }
  return true;
}

// Frees a stuck I2C bus with 9 SCL clock pulses while keeping MPU_VCC_PIN steadily HIGH
bool recoverI2CBus() {
  if (wireInitialized) {
    Wire.end();
    wireInitialized = false;
  }

  pinMode(SDA_PIN, INPUT_PULLUP);
  pinMode(SCL_PIN, OUTPUT);
  for (int i = 0; i < 9; i++) {
    digitalWrite(SCL_PIN, LOW);
    delayMicroseconds(10);
    digitalWrite(SCL_PIN, HIGH);
    delayMicroseconds(10);
  }
  // Generate STOP condition
  pinMode(SDA_PIN, OUTPUT);
  digitalWrite(SDA_PIN, LOW);
  delayMicroseconds(10);
  digitalWrite(SCL_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(SDA_PIN, HIGH);
  delayMicroseconds(10);

  Wire.begin(SDA_PIN, SCL_PIN);
  Wire.setClock(50000); // 50 kHz for higher noise immunity on GPIO-powered rail
  Wire.setTimeOut(50);
  wireInitialized = true;
  delay(20);

  if (configureMPU6050()) {
    mpuReady = true;
    consecutiveReadFailures = 0;
    prevTime = millis();
    return true;
  }

  mpuReady = false;
  return false;
}

bool wakeMPU6050() {
  // Keep I2C pins high-impedance BEFORE applying VCC so pull-ups do not load down GPIO 3
  if (wireInitialized) {
    Wire.end();
    wireInitialized = false;
  }
  pinMode(SDA_PIN, INPUT);
  pinMode(SCL_PIN, INPUT);

  pinMode(MPU_VCC_PIN, OUTPUT);
  gpio_set_drive_capability((gpio_num_t)MPU_VCC_PIN, GPIO_DRIVE_CAP_3);
  digitalWrite(MPU_VCC_PIN, HIGH);
  delay(150); // Allow onboard regulator and MPU6050 power-on reset to settle

  Wire.begin(SDA_PIN, SCL_PIN);
  Wire.setClock(50000);
  Wire.setTimeOut(50);
  wireInitialized = true;
  delay(20);

  if (configureMPU6050()) {
    mpuReady = true;
    consecutiveReadFailures = 0;
    prevTime = millis();
    return true;
  }

  // Try one bus recovery without cutting power to GPIO 3
  if (recoverI2CBus()) {
    return true;
  }

  mpuReady = false;
  bleSendLine("[ERR] MPU6050 not responding on I2C");
  return false;
}

void sleepMPU6050() {
  if (wireInitialized) {
    writeMPUReg(0x6B, 0x40); // Sleep bit
    delay(10);
    Wire.end();
    wireInitialized = false;
  }

  pinMode(SDA_PIN, INPUT);
  pinMode(SCL_PIN, INPUT);

  pinMode(MPU_VCC_PIN, OUTPUT);
  digitalWrite(MPU_VCC_PIN, LOW);
  mpuReady = false;
}

bool calibrateSensor() {
  resetSlouchState(); // Ensure motor is off while zeroing
  delay(80);

  if (!mpuReady && !recoverI2CBus()) {
    bleSendLine("[ERR] Calibration skipped: MPU6050 not responding");
    return false;
  }

  bleSendLine("[CALIBRATE] Zeroing all axes to 0...");
  long sumUserX = 0, sumUserY = 0, sumUserZ = 0;
  long sumGyroUserX = 0, sumGyroUserY = 0;
  int validSamples = 0;

  for (int i = 0; i < 250 && validSamples < 150; i++) {
    int16_t physX, physY, physZ, physGyroX, physGyroY, physGyroZ;
    if (readMPURaw(physX, physY, physZ, physGyroX, physGyroY, physGyroZ)) {
      sumUserX += physX;
      sumUserY += physY;
      sumUserZ += physZ;
      sumGyroUserX += physGyroX;
      sumGyroUserY += physGyroY;
      validSamples++;
    }
    delay(10);
  }

  if (validSamples < 50) {
    bleSendLine("[ERR] Calibration failed: insufficient valid MPU6050 samples");
    return false;
  }

  float avgUserX = (sumUserX / (float)validSamples) / 16384.0f;
  float avgUserY = (sumUserY / (float)validSamples) / 16384.0f;
  float avgUserZ = (sumUserZ / (float)validSamples) / 16384.0f;

  baseX = atan2f(avgUserZ, avgUserY) * 180.0f / PI;
  baseZ = atan2f(avgUserX, avgUserY) * 180.0f / PI;
  gyroX_offset = sumGyroUserX / (float)validSamples;
  gyroY_offset = sumGyroUserY / (float)validSamples;

  filteredAngleX = 0.0f;
  currentAngleY = 0.0f;
  lastValidPrintX = 0.0f;
  hasValidCalibration = true;
  prevTime = millis();
  resetSlouchState();

  bleSendLine("Zeroed! System is at 0, 0, 0");
  return true;
}

void setSystemState(bool active) {
  isSystemActive = active;
  tapCount = 0;
  isButtonHeld = false;
  longPressTriggered = false;
  resetSlouchState();

  if (isSystemActive) {
    bleSendLine(">>> SYSTEM ON (ACTIVE) <<<");
    if (wakeMPU6050()) {
      calibrateSensor();
    }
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
  String status = isSystemActive ? (mpuReady ? "ON" : "SENSOR_ERR") : "OFF";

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

  pinMode(BUTTON_PIN, INPUT_PULLUP);
  pinMode(MOTOR_PIN, OUTPUT);
  analogWrite(MOTOR_PIN, 0);

  // Power up and calibrate MPU6050 BEFORE starting BLE so radio spikes
  // do not disturb sensor startup on GPIO 3.
  if (wakeMPU6050()) {
    calibrateSensor();
  }

  initBLE();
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

  float printX = lastValidPrintX;
  bool gotValidSample = false;

  if (isSystemActive) {
    if (!mpuReady) {
      if (now - lastRecoveryAttemptMs >= RECOVERY_RETRY_MS) {
        lastRecoveryAttemptMs = now;
        // Soft bus recovery only (keeps GPIO 3 steadily HIGH)
        if (recoverI2CBus() && !hasValidCalibration) {
          calibrateSensor();
        }
      }
    } else {
      int16_t rawAX, rawAY, rawAZ, rawGX, rawGY, rawGZ;
      if (readMPURaw(rawAX, rawAY, rawAZ, rawGX, rawGY, rawGZ)) {
        consecutiveReadFailures = 0;
        gotValidSample = true;

        float physX = rawAX / 16384.0f;
        float physY = rawAY / 16384.0f;
        float physZ = rawAZ / 16384.0f;

        float dt = (now - prevTime) / 1000.0f;
        prevTime = now;
        if (dt <= 0.0f || dt > 0.1f) {
          dt = 0.02f;
        }

        // Gyroscope integration
        float gyroRateX = GYRO_X_SIGN * ((rawGX - gyroX_offset) / 65.5f);
        float gyroRateY = (rawGY - gyroY_offset) / 65.5f;
        currentAngleY += gyroRateY * dt;

        // Accelerometer tilt and total G magnitude (1.0g when still)
        float absAngleX = atan2f(physZ, physY) * 180.0f / PI;
        float accelRelX = wrap180(absAngleX - baseX);
        float accelMag = sqrtf(physX * physX + physY * physY + physZ * physZ);

        // Adaptive complementary filter: ignore shaky accelerometer during motor vibration
        bool motorActiveOrSpinningDown = isVibrating || (now - motorStopTime < MOTOR_SPINDOWN_MS);
        float alpha;
        if (motorActiveOrSpinningDown) {
          alpha = 0.997f; // Trust gyro almost exclusively while motor shakes the sensor
        } else if (fabsf(accelMag - 1.0f) > 0.15f) {
          alpha = 0.990f; // Reject sudden physical bumps/shocks
        } else {
          alpha = 0.940f; // Normal drift correction when still
        }

        filteredAngleX = wrap180(filteredAngleX + gyroRateX * dt);
        float innovation = wrap180(accelRelX - filteredAngleX);
        filteredAngleX = wrap180(filteredAngleX + (1.0f - alpha) * innovation);

        printX = normalize360(filteredAngleX);
        lastValidPrintX = printX;
      } else {
        consecutiveReadFailures++;
        if (consecutiveReadFailures == 3) {
          // Fast re-wake in case a motor/BLE voltage dip reset MPU6050 to sleep
          if (configureMPU6050()) {
            consecutiveReadFailures = 0;
            prevTime = millis();
          }
        } else if (consecutiveReadFailures >= 6 && (now - lastRecoveryAttemptMs >= RECOVERY_RETRY_MS)) {
          lastRecoveryAttemptMs = now;
          bleSendLine("[WARN] I2C glitch detected, recovering bus...");
          recoverI2CBus();
        }
      }
    }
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

  // Slouch Detection Logic (Forward or Back Slouch, Only when ON and sensor valid)
  if (isSystemActive) {
    if (gotValidSample) {
      if (isPastSlouchThreshold(printX)) {
        isRecovering = false;
        if (!isSlouching) {
          isSlouching = true;
          slouchStartTime = now;
        }
        if (!isVibrating && (now - slouchStartTime >= slouchTimeThresholdMs)) {
          isVibrating = true;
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
    }

    updateMotorOutput();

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
