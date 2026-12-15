# Bill of Materials (BOM)

| S.No | Component | Specification / Description | Qty | Unit Price (₹) | Total Price (₹) | Notes / Schematic Reference |
| :--- | :--- | :--- | :---: | :---: | :---: | :--- |
| 1 | **Microcontroller** | ESP32-C3 SuperMini (Wi-Fi + BLE, USB-C) | 1 | 275 | 275 | Main controller |
| 2 | **IMU Sensor** | MPU6050 6-Axis Accelerometer & Gyroscope Module | 1 | 140 | 140 | Connected via I2C (GPIO 6/7) & GPIO 3 |
| 3 | **Charging Module** | TP4056 1A Li-ion Charger Module (with Protection) | 1 | 20 | 20 | Type-C or Micro-USB variant |
| 4 | **Battery** | 3.7V 1000mAh (3.7Wh) Li-ion / LiPo Rechargeable Cell | 1 | 250 | 250 | Labeled `3.7V, 1.8A, 3.7Wh` in diagram |
| 5 | **Vibration Motor** | 3V–3.7V Mini Coin / ERM Vibration Motor | 1 | 40 | 40 | Haptic feedback (`Vibrator M`) |
| 6 | **NPN Transistor** | 2N2222 General Purpose NPN Switching Transistor | 1 | 5 | 5 | Low-side driver for motor |
| 7 | **Flyback Diode** | 1N4007 (or 1N4148) Rectifier / Switching Diode | 1 | 2 | 2 | Back-EMF protection across motor |
| 8 | **Resistor** | 1 kΩ, 1/4W Carbon/Metal Film Resistor | 1 | 2 | 2 | Base resistor on GPIO 10 |
| 9 | **Push Button** | 2-Pin / 4-Pin Tactile Momentary Push Button Switch | 1 | 5 | 5 | Connected to GPIO 4 & GND |
| 10 | **Slider Switch** | SPDT Mini Slide Switch (3-Pin, 2-Way) | 1 | 15 | 15 | Power cutoff switch (added per request) |
| 11 | **Connecting Wires** | 26–28 AWG Stranded Silicone / Jumper Hookup Wires (~1m) | 1 set | 40 | 40 | For internal point-to-point soldering |
| 12 | **Enclosure** | Custom 3D Printed Case | 1 | 350 | 350 | Added per request |
| | **Total Estimated Cost** | | | | **₹1,144** | *Excludes shipping & solder consumables* |
