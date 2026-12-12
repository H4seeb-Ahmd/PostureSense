#include <Wire.h>
#include <math.h>

const int MPU_ADDR = 0x68;
const int MPU_VCC_PIN = 3;
const int SDA_PIN = 6;
const int SCL_PIN = 7;

float normalize360(float angle) {
  angle = fmod(angle, 360.0);
  if (angle < 0) angle += 360.0;
  return angle;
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

void setup() {
  Serial.begin(115200);
  wakeMPU6050();
}

void loop() {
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
  (void)physGyroX; (void)physGyroY; (void)physGyroZ;

  float absAngleX = atan2(physZ, physY) * 180.0 / PI;
  Serial.print("Raw Pitch Angle: ");
  Serial.println(normalize360(absAngleX));

  delay(100);
}
