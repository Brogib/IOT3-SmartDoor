# Smart Door (ESP32) with PIN and Face Recognition

**Group 9**

| Name                                  | Student ID  |
| ------------------------------------- | ----------- |
| Muhammad Agib Anugrah Pratama         | 2406450415  |
| Naufalafif Ahighama                 |2406368965    |
| Arfasya Setyadi                       |2406368914       |
| Muhammad Risyad Ali                   | 2406368984  |

## 1. Introduction

### Problem
A lot of houses and kos rooms still use a normal key. Keys can get lost or copied, and you never know who opened the door. A keypad lock is better, but people can see you type the PIN, and the device is on all day even if the door is only used a few times.

We also had a problem on the code side. Our first version put everything in one `loop()`, and the keypad stopped working every time the ESP32 was reconnecting to WiFi. So we moved the firmware to FreeRTOS, added face recognition as a second way to unlock, and added a standby mode for when nobody is near the door.

### Solution
We made a smart door with an ESP32 that can be unlocked with a 4 digit PIN or with your face. The ESP32 can't run a face recognition model, so the face check runs on a laptop and the ESP32 talks to it using MQTT. The webcam only turns on when someone presses B.

How it works:

1. If something is within 5 cm of the HC SR04, the device wakes up and sends `aktif` over MQTT.
2. Press **C** to enter the PIN or **B** for face check.
3. PIN: digits show as `*` and the PIN is checked after 4 digits. If you get it wrong 3 times in a row, the keypad is locked for 30 seconds.
4. Face: the ESP32 sends `minta_wajah`. The laptop takes a photo with the webcam, checks it with our FastAPI server (DeepFace + SFace), and sends the result back. If there is no reply in 10 seconds, access is denied.
5. If nothing is near the sensor and no key is pressed for 5 seconds, the LCD backlight and LEDs turn off and the ESP32 sends `tidur`.

Device states:

| Condition                          | LED            | LCD Message        | Buzzer              |
| ---------------------------------- | -------------- | ------------------ | ------------------- |
| Standby (no activity for 5 s)      | All off        | `Mode Sleep` (backlight off) | Off       |
| Ready                              | WiFi LED on    | `Pintu Siaga`      | Off                 |
| Correct PIN or registered face     | Green          | `Akses Diterima`   | Two rising tones    |
| Wrong PIN or unknown face          | Red            | `Akses Ditolak`    | Two falling tones   |
| Three wrong PINs in a row          | Alarm (blinking) | `AUTO EMERGENCY` + countdown | Beeps every second |

## 2. Implementation

### Materials
| No. | Component / Tool                     | Qty  | Purpose                                         |
| --- | ------------------------------------ | ---- | ----------------------------------------------- |
| 1   | ESP32 DevKit 38-pin (USB-C)          | 1    | Main microcontroller                            |
| 2   | Keypad 4x4                           | 1    | PIN input and menu keys                         |
| 3   | LCD I²C 16x2 (address 0x27)          | 1    | Status messages                                 |
| 4   | HC-SR04 ultrasonic sensor            | 1    | Detects a person near the door (wake-up)        |
| 5   | LED (2 green, 2 red)                 | 4    | Access granted, access denied, WiFi, alarm      |
| 6   | Buzzer                               | 1    | Key click, access tones, alarm                  |
| 7   | Resistor 220 Ω                       | 7    | 4 for the LEDs, 3 for the ECHO voltage divider  |
| 8   | Breadboard                           | 1    | Circuit prototyping                             |
| 9   | Jumper wires                         | Many | Connections                                     |
| 10  | Laptop with webcam                   | 1    | Runs the face verification server and client    |

### Pin Assignment

| Function                           | ESP32 Pin          | Direction |
| ---------------------------------- | ------------------ | --------- |
| HC-SR04 TRIG                       | GPIO 17            | Output    |
| HC-SR04 ECHO (via voltage divider) | GPIO 16            | Input     |
| Keypad rows R1-R4                  | GPIO 13, 12, 14, 27 | Output   |
| Keypad columns C1-C4               | GPIO 26, 25, 33, 32 | Input    |
| LCD I²C SDA                        | GPIO 21            | Bi-dir    |
| LCD I²C SCL                        | GPIO 22            | Output    |
| Green LED (access granted)         | GPIO 2             | Output    |
| Red LED (access denied)            | GPIO 4             | Output    |
| Green LED (WiFi status)            | GPIO 18            | Output    |
| Red LED (alarm)                    | GPIO 19            | Output    |
| Buzzer                             | GPIO 23            | Output    |

The ECHO pin of the HC-SR04 gives 5 V, but the ESP32 only takes 3.3 V. We used a voltage divider (220 Ω on top, two 220 Ω in series on the bottom) to get around 3.3 V. The LCD and HC-SR04 are powered from the 5V pin.

### Circuit Diagram
Schematic:

<img width="421" height="308" alt="Screenshot 2026-12-12 114354" src="https://github.com/user-attachments/assets/dded6ed9-bea1-45d4-8042-01c82fdb367c" />


Physical:

<img width="1200" height="1288" alt="WhatsApp Image 2026-12-11 at 21 07 43" src="https://github.com/user-attachments/assets/398e1823-acd0-4444-a33b-5a800964d26a" />


##Software implementation

### Libraries Used

| Library               | Used in          | Purpose                                  |
| --------------------- | ---------------- | ---------------------------------------- |
| `Wire.h`              | ESP32            | I²C bus for the LCD                      |
| `LiquidCrystal_I2C.h` | ESP32            | 16x2 I²C LCD driver                      |
| `Keypad.h`            | ESP32            | 4x4 keypad scanning                      |
| `WiFi.h`              | ESP32            | WiFi connection                          |
| `PubSubClient.h`      | ESP32            | MQTT client                              |
| FastAPI, Uvicorn      | Laptop (Python)  | Face verification HTTP server            |
| DEEPFace (SFace, YuNet) | Laptop (Python) | Face embeddin and detection            |
| OpenCV                | Laptop (Python)  | Webcam capture                           |
| paho-mqtt, requests   | Laptop (Python)  | MQTT link to the ESP32, calls to the server |

### Repository Structure
```
firmware/      ESP32 firmware (PlatformIO): src/main.cpp, platformio.ini, CATATAN.md
face-server/   FastAPI face verification server: app.py, requirements.txt
client/        Laptop webcam client: client_pintu.py
docs/          Flowchart and photos
```

### Algorithm

**1. Setup**
- Start Serial at 115200 and set the pin modes for the LEDs, buzzer, TRIG and ECHO
- Start the LCD on GPIO 21/22 and show SmartDoor / "Memulai sistem..."
- Make the LCD mutex, the two queues (`antrianEvent` size 20, `antrianPublish` size 10), and the four software timers
- Blink each LED once and click the buzzer to check they work
- Create the four tasks. `loop()` just deletes itself because the tasks do all the work

**2. Tasks**

| Task           | Core | Priority | Runs             | What it does |
| -------------- | ---- | -------- | ---------------- | ------------ |
| `taskSensor`   | 1    | 2        | every 250 ms     | Reads the distance, senf an event if something is within 5 cm |
| `taskKeypad`   | 1    | 2        | every 20 ms      | Reads the keypad and send the key as an event |
| `taskLogika`   | 1    | 3        | when an event comes in | Handles the LCD, LEDs, buzzer, PIN, emergency, and standby |
| `taskJaringan` | 0    | 1        | all the time     | Connects to WiFi and MQTT and send the messages in `antrianPublish` |

`taskLogika` has the highest priority since it is the part the user actually sees. `taskJaringan` is on core 0 by itself, so when the Wifi takes a while to connect the keypad and LCD still work. Only `taskJaringan` uses the MQTT client, so two tasks never use it at the same time. THe imer callbacks only put an event in the queue.

**Timers**

| Timer                | Time       | What it does |
| -------------------- | ---------- | ------------ |
| `timerSleep`         | 5 s        | Goes to standby if there is no activity |
| `timerAkses`         | 1.5-10 s   | How long a message stays on the LCD, and the 10 s wait for the face result |
| `timerEmergency`     | 30 s       | Keypad lock after 3 wrong PINs |
| `timerTickEmergency` | 1 s, repeat | Updates the countdown, blinks the alarm LED, beeps the buzzer |

**3. Main logic (`taskLogika`)**
- wait for an event from `antrianEvent`
- object near or key pressed: wake up if in standby, then restart `timerSleep`
- key C: show "Masukkan PIN:" and read 4 digits
  - correct PIN: green LED and "Akses Diterima"
  - wrong PIN: red LED and "Akses Ditolak". On the 3rd wrong PIN in a row, start the emergency timers and ignore the keypad for 30 s
- key B: show "Cek Wajah...", send `minta_wajah`, and wait up to 10 s
- face result: `true` means access granted, `false` means denied
- `timerSleep` runs out: turn off the baclight and LEDs and send `tidur`.
- `timerAkses` runs out: go back to "Pintu Siaga"

**4. Face check with laptop cam**
- `client_pintu.py jaga` listen to the ESP32's MQTT topics.
- When `minta_wajah` comes in and the ESP32 is awake, it opens the webcam, takes a photo after a 3 second countdown and closes the webcam.
- The photo goes to `POST /cek-wajah`. The server turns it into an SFace embedding and compares it with the saved faces using cosine distance. If the distance is 0.65 or less, it's a match.
- The result (for example `{"cocok": true, "nama": "Gib", "skor": 0.8}`) is sent back to the ESP32.
- To addv a new face, run `client_pintu.py daftar --nama <name> --sampel 3`. The face data is saved in a JSON file on the laptop.

MQTT topics (broker `broker.hivemq.com:1883`):

| Topic                         | Direction        | Content |
| ----------------------------- | ---------------- | ------- |
| `smartdoor-a7k2/wajah/minta`  | ESP32 to laptop   | `minta_wajah` |
| `smartdoor-a7k2/wajah/hasil`  | laptop to ESP32   | `{"cocok": true, "nama": "Gib", "skor": 0.8}` |
| `smartdoor-a7k2/status`       | ESP32 to laptop   | `aktif` / `tidur` (retained, also the Last Will) |

### Flowchart
<img width="2450" height="2328" alt="flowchartsmartdooren" src="https://github.com/user-attachments/assets/1663515a-e1ab-49d1-a86b-0d261d403388" />


### How to reun
1. **Firmware:** open `firmware/` in VS Code with PlatformIO, fill in `WIFI_SSID` and `WIFI_PASS` in `src/main.cpp` (2.4 GHz network), then upload.
2. **Face server** (Python 3.10+):
   ```
   cd face-server
   pip install -r requirements.txt
   uvicorn app:app --host 0.0.0.0 --port 8000
   ```
3. **Client** (second terminal):
   ```
   cd client
   python client_pintu.py daftar --nama Gib --sampel 3
   python client_pintu.py jaga
   ```

## 3. Testing and Evaluation
### Test Case
We tested everything on the real circuit, not a simulator.

| # | Scenario                              | Expected Result                                         | Result                       | Documentation |
| - | ------------------------------------- | ------------------------------------------------------- | ---------------------------- | ------------- |
| 1 | Correct PIN (C, then 4 digits)        | Green LED, `Akses Diterima`                             | 5 of 5 succeeded             |<img width="1600" height="1200" alt="WhatsApp Image 2026-12-11 at 21 07 44 (2)" src="https://github.com/user-attachments/assets/50d47996-da42-42c1-843a-e7053afae2e9" />|
| 2 | Three wrong PINs in a row             | Keypad locked 30 s, countdown, blinking alarm LED, buzzer | As expected, 30 s          |<img width="1600" height="1200" alt="WhatsApp Image 2026-12-11 at 21 07 45 (2)" src="https://github.com/user-attachments/assets/edf18d8b-0221-4b9f-8c9c-b9d744e7f516" />|
| 3 | Registered face, facing straight      | Access granted                                          | About 3-4 of 5 accepted      | <img width="1600" height="1200" alt="WhatsApp Image 2026-12-11 at 21 07 46 (2)" src="https://github.com/user-attachments/assets/042e6a42-9a83-48c5-83aa-b45ca276ecbb" />|
| 4 | Registered face, head tilted or unclear | Observe                                               | Rejected                     | <img width="1600" height="1200" alt="WhatsApp Image 2026-12-11 at 21 07 46 (1)" src="https://github.com/user-attachments/assets/450f5c61-8dfd-46c9-a34e-f42999577c9a" />|
| 5 | Unregistered face                     | Access denied                                           | Always rejected              | <img <img width="900" height="1600" alt="WhatsApp Image 2026-12-11 at 21 08 17" src="https://github.com/user-attachments/assets/9956ec58-4803-4b26-b55d-533402bf2734" />|
| 6 | Hand moved within 5 cm of HC-SR04     | Device wakes up                                         | As configured                |<img width="1600" height="1200" alt="WhatsApp Image 2026-12-11 at 21 07 44" src="https://github.com/user-attachments/assets/594a46bb-f4c8-40bf-88d1-fe72cda3c8c6" />|
| 7 | Device left idle                      | LCD and LEDs off after 5 s                              | About 5 s                    | <img width="1600" height="1200" alt="WhatsApp Image 2026-12-11 at 21 07 45 (3)" src="https://github.com/user-attachments/assets/41748a5e-b647-4ba9-b4b6-2a4fe09fc10a" /> |

### Evaluation
PIN, emergency lock, and standby all worked like we planned. Face recognition was the weakest part. It never accepted someone who wasn't registered, but it also rejected the registered face sometimes, and every time the head was tilted. We think this is because all the registration photos were taken facing straight at the camera.

We used 6 lab modules: Module 1 (tasks on both cores), Module 2 (4 tasks with different priorities), Module 3 (2 queues), Module 4 (LCD mutex), Module 5 (4 software timers), and Module 7 (WiFi and MQTT). Compared to our first version, the keypad and LCD don't freeze anymore when WiFi is reconnecting.

Things that still need work:
- The camera is the laptop webcam, so the laptop has to be on
- Standby only turns off the LCD and LEDs also The ESP32 and Wifi are still on so it doesnt save that much power like our purpose
- The MQTT broker is public and has no password
- There is no real lock yet. For now the door open is just the green LED and the LCD message

## 4. Conclusion and Future Work
### Conclusion
We built a smart door on the ESP32 that open with a PIN or face recognition.Well, In our tests the correct PIN always worked, the 30 second lock after 3 wrong PIN worked, unregistered face were alwaays rejecte and standby followed the 5 cm and 5 second settings. Using 4 tasks, 2 queues, a mutex and 4 timers kept the device responsive, and MQTT let us move the face recognition to the laptop.

### Future Work
- Add a solenoid lock with a relay
- Use an ESP32 CAM on the door inmstead of the laptop webcam
- Register more face photos from different angles and lighting
- Use real deep sleep.
- Use a private MQTT broker with a password and TLS.

## 6. References
- DigiLab DTE, "Module 1: Introduction to SMP with RTOS," Internet of Things. [Online]. Available: https://learn.digilabdte.com/books/internet-of-things/chapter/module-1-introduction-to-smp-with-rtos.[Accessed: Dec. 12, 2026].
- DigiLab DTE, "Module 2: Task Management," Internet of Things. [Online]. Available: https://learn.digilabdte.com/books/internet-of-things/chapter/module-2-task-management. [Accessed: Dec. 12, 2026].
- DigiLab DTE, "Module 3: Memory Management Queue," Internet of Things. [Online]. Available: https://learn.digilabdte.com/books/internet-of-things/chapter/module-3-memory-management-queue. [Accessed: Dec. 12, 2026].
- DigiLab DTE, "Module 4: Deadlock & Synchronization," Internet of Things. [Online]. Available: https://learn.digilabdte.com/books/internet-of-things/chapter/module-4-deadlock-synchronization. [Accessed: Dec. 12, 2026].
- DigiLab DTE, "Module 5: Software Timer," Internet of Things. [Online]. Available: https://learn.digilabdte.com/books/internet-of-things/chapter/module-5-software-timer. [Accessed: Dec. 12, 2026].
- DigiLab DTE, "Module 7: MQTT, HTTP, WiFi," Internet of Things. [Online]. Available: https://learn.digilabdte.com/books/internet-of-things/chapter/module-7-mqtt-http-wifi. [Accessed: Dec. 12, 2026].
- Espressif Systems, "ESP32 Series Datasheet." [Online]. Available: https://www.espressif.com/sites/default/files/documentation/esp32_datasheet_en.pdf [Accessed: Dec. 12, 2026].
- FreeRTOS, "FreeRTOS Documentation." [Online]. Available: https://www.freertos.org/. [Accessed: Dec. 12, 2026].
- N. O'Leary, "PubSubClient: Arduino Client for MQTT," GitHub. [Online]. Available: https://github.com/knolleary/pubsubclient. [Accessed: Dec. 12, 2026].
- HiveMQ, "Public MQTT Broker." [Online]. Available: https://www.hivemq.com/mqtt/public-mqtt-broker/. [Accessed: Dec. 12, 2026].
