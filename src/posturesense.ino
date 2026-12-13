// ... (previous constants) ...
const int BUTTON_PIN = 4;

bool rawButtonState = HIGH;
bool debouncedButtonState = HIGH;
unsigned long lastDebounceTime = 0;
const unsigned long DEBOUNCE_DELAY = 30;

unsigned long buttonPressStartTime = 0;
bool isButtonHeld = false;
bool longPressTriggered = false;
const unsigned long LONG_PRESS_DURATION = 1500;

void setThresholdFromCurrentAngle(float printX) {
  float signedMag = getSignedTiltMagnitude(printX);
  float mag = fabsf(signedMag);
  if (mag > 1.0f && mag <= 90.0f) {
    if (signedMag >= 0.0f) {
      forwardThresholdX = mag;
      Serial.println(">>> NEW FWD THRESHOLD: " + String(forwardThresholdX, 1) + " deg <<<");
    } else {
      backThresholdX = mag;
      Serial.println(">>> NEW BACK THRESHOLD: " + String(backThresholdX, 1) + " deg <<<");
    }
  } else {
    Serial.println("[ERROR] Slouch forward or back to set a valid threshold.");
  }
}

// Inside setup():
// pinMode(BUTTON_PIN, INPUT_PULLUP);

// Inside loop():
bool reading = digitalRead(BUTTON_PIN);
if (reading != rawButtonState) {
  rawButtonState = reading;
  lastDebounceTime = now;
}
if ((now - lastDebounceTime) > DEBOUNCE_DELAY) {
  debouncedButtonState = rawButtonState;
}

bool buttonPressed = (debouncedButtonState == LOW);
if (buttonPressed) {
  if (!isButtonHeld) {
    isButtonHeld = true;
    longPressTriggered = false;
    buttonPressStartTime = now;
  } else if (!longPressTriggered && (now - buttonPressStartTime >= LONG_PRESS_DURATION)) {
    longPressTriggered = true;
    setThresholdFromCurrentAngle(printX);
  }
} else if (isButtonHeld) {
  unsigned long holdDuration = now - buttonPressStartTime;
  isButtonHeld = false;
  if (!longPressTriggered && holdDuration > 10 && holdDuration < LONG_PRESS_DURATION) {
    calibrateSensor();
  }
}
