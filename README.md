# Posture Sense

**MedCypher Grand Finale 2026** &nbsp;|&nbsp; Team ID: `HAC9` &nbsp;|&nbsp; Lead: _Role not specified in source_

> A personalized, motion-aware wearable that tells the difference between a slouch and a stretch — and corrects only what matters.

## Team

| Name | Role | College and course | GitHub |
|---|---|---|---|
| Haseeb Ahmed S | _Leader_ | _BMS College of Engineering, ECE, 2024-28_ | _@H4seeb-Ahmd_ |
| Chiranjeevi S | _Member_ | _BMS College of Engineering, ECE, 2024-28_ | _@Chiranjeevi-1620_ |
| Karthik S Doddamani | _Member_ | _BMS College of Engineering, ECE, 2024-28_ | _@username_ |
| Inchara Hiremath | _Member_ | _BMS College of Engineering, ECE, 2024-28_ | _@username_ |
| Manush Basappa Angadi | _Member_ | _BMS College of Engineering, ECE, 2024-28_ | _@username_ |
| Dhanyaashri P D | _Member_ | _Kempegowda Institute of Medical Sciences, MBBS, 2024-29_ | _@dhanyaa16_ |

## Problem

Prolonged sitting and sustained non-neutral posture during studying, computer use, and other desk-based activities can contribute to musculoskeletal strain, muscle fatigue, and discomfort, particularly around the neck, shoulders, and upper back. Gradual posture changes may go unnoticed, making timely adjustments difficult. The project explores an accessible way to monitor sustained postural changes and provide timely feedback.

## Our solution

Posture Sense is a proposed IMU-based wearable for upper-back posture monitoring and haptic feedback. The user sets a personal upright-posture baseline with a calibration button. An MPU6050 measures motion; an ESP32 filters the signal, estimates orientation, compares it with the baseline, and applies temporal and motion-aware logic. A vibration motor cues the user only when posture deviation exceeds the personalized limit for a set duration while the user is relatively stationary. Processing and feedback are designed to run locally on the device, without a cloud connection.

## Tech stack

- **Hardware:** MPU6050 IMU; ESP32 (the circuit diagram specifies an ESP32-C3 SuperMini); calibration push button; transistor-driven vibration motor.
- **Power components shown:** TP4056 charging module and a rechargeable 3.7 V Li-ion battery.
- **On-device processing:** complementary filtering, orientation estimation, personalized baseline comparison, motion detection, and temporal decision logic.
- **Programming language, software framework, model, and API:** _Not specified in the source._

## How to run it

```bash
# 1. Clone the repository
git clone <your-repo-url>
cd <repo-folder>

# 2. Set up Arduino IDE for ESP32-C3
# - Install the "esp32" board package by Espressif Systems via Boards Manager
# - Select Board: "ESP32C3 Dev Module"
# - Enable "USB CDC On Boot" in Tools menu (required for Serial Monitor output)

# 3. Wire the hardware to the ESP32-C3 SuperMini
# - MPU6050: VCC -> GPIO 3, GND -> GND, SDA -> GPIO 6, SCL -> GPIO 7
# - Push Button: GPIO 4 -> GND (uses internal INPUT_PULLUP)
# - Vibration Motor: GPIO 10 -> 1k ohm resistor -> 2N2222 base

# 4. Flash the firmware
# - Open src/posture_sense.ino in Arduino IDE
# - Connect the ESP32-C3 via USB, select the COM/tty port, and click Upload

# 5. Calibrate and test
# - Sit upright, wait ~1.5s after boot (or single-tap button) to zero baseline
# - Long-press button (1.5s) while tilted to capture custom slouch threshold
# - Triple-tap button to toggle sleep/active mode
# - Connect via any BLE UART app (e.g., nRF Connect) to "PostureMonitor-C3"
#   to view live telemetry or send commands (ZERO, FWD <deg>, BACK <deg>, DELAY <ms|s>)
```

## Current status

| Feature | Status |
|---|---|
| MPU6050 I2C tilt sensing & 200-sample baseline zero-calibration | Working |
| Forward & backward slouch detection with configurable delay timer | Working |
| Haptic vibration motor alert via 2N2222 transistor driver | Working |
| Push-button controls (single-tap zero, triple-tap sleep) | Working |
| Hardware sleep mode (MPU6050 power-down + VCC cutoff) | Working |
| BLE Nordic UART telemetry & remote command interface (`PostureMonitor-C3`) | Working |
| Custom vibration delay | In progress |
| Companion mobile application UI | In progress |
| Final wearable enclosure & strap assembly | In progress |

## Datasets, APIs and credits

- **Datasets:** None (all calibration baselines and posture thresholds are computed locally on-device in real time; no patient or external training datasets are used).
- **BLE Protocol / Service Specification:** [Nordic UART Service (NUS) UUID Standard](https://docs.nordicsemi.com/bundle/ncs-latest/page/nrf/libraries/bluetooth/services/nus.html) (`6E400001-B5A3-F393-E0A9-E50E24DCCA9E`) for wireless serial telemetry and configuration.
- **Libraries & Frameworks:**
  - [Arduino-ESP32 Core](https://github.com/espressif/arduino-esp32) — Board support package and built-in `Wire` (I2C) and `BLEDevice` / `BLEServer` GATT libraries.
  - Standard C/C++ `<math.h>` — Trigonometric tilt calculation (`atan2`, `fmod`, `fabsf`).

## Repository structure

```
docs/research/       notes, papers, references
docs/architecture/   diagrams, design decisions
src/                 source code (or frontend/, backend/, ml/)
hardware/firmware/   firmware and device code
hardware/schematics/ circuit diagrams
hardware/bom/        component list
demo/                screenshots, demo video, final PPT
```

---

<sub>Private repository. Visible only to this team and the PANACEA admins.</sub>
