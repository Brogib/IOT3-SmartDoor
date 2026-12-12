#include <Arduino.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <Keypad.h>
#include <WiFi.h>
#include <PubSubClient.h>

const char* WIFI_SSID = "ISI_NAMA_WIFI";
const char* WIFI_PASS = "ISI_PASSWORD_WIFI";

const char* MQTT_BROKER  = "broker.hivemq.com";
const int   MQTT_PORT    = 1883;
const char* TOPIK_MINTA  = "smartdoor-a7k2/wajah/minta";
const char* TOPIK_HASIL  = "smartdoor-a7k2/wajah/hasil";
const char* TOPIK_STATUS = "smartdoor-a7k2/status";

const String PIN_BENAR = "2580";
const int MAX_SALAH_PIN = 3;
const unsigned long DURASI_EMERGENCY_MS = 30000;

#define PIN_TRIG       17
#define PIN_ECHO       16
const float BATAS_JARAK_CM = 5.0;
const unsigned long WAKTU_TIDUR_MS = 5000;
const unsigned long TUNGGU_WAJAH_MS = 10000;

#define PIN_LED_OK     2
#define PIN_LED_TOLAK  4
#define PIN_LED_WIFI   18
#define PIN_LED_ALARM  19
#define PIN_BUZZER     23

const byte BARIS = 4, KOLOM = 4;
char tombol[BARIS][KOLOM] = {
  {'1','2','3','A'},
  {'4','5','6','B'},
  {'7','8','9','C'},
  {'*','0','#','D'}
};
byte pinBaris[BARIS] = {13, 12, 14, 27};
byte pinKolom[KOLOM] = {26, 25, 33, 32};
Keypad keypad(makeKeymap(tombol), pinBaris, pinKolom, BARIS, KOLOM);

LiquidCrystal_I2C lcd(0x27, 16, 2);

const int ledPins[4] = {PIN_LED_OK, PIN_LED_TOLAK, PIN_LED_WIFI, PIN_LED_ALARM};

WiFiClient espClient;
PubSubClient mqttClient(espClient);

#define EVT_TOMBOL             1
#define EVT_OBJEK_DEKAT        2
#define EVT_HASIL_WAJAH        3
#define EVT_TIDUR              4
#define EVT_AKSES_SELESAI      5
#define EVT_EMERGENCY_TICK     6
#define EVT_EMERGENCY_SELESAI  7
#define EVT_KONEKSI_BERUBAH    8
#define EVT_WIFI_MENYAMBUNG    9

struct Event {
  int tipe;
  char tombol;
  char isi[128];
};

struct PesanMQTT {
  char topik[40];
  char isi[32];
  bool retained;
};

QueueHandle_t antrianEvent;
QueueHandle_t antrianPublish;
SemaphoreHandle_t mutexLCD;

TimerHandle_t timerSleep;
TimerHandle_t timerEmergency;
TimerHandle_t timerTickEmergency;
TimerHandle_t timerAkses;

bool wifiTerhubung = false;
bool mqttTerhubung = false;

unsigned long lastInRangeAt = 0;
unsigned long resetAksesAt = 0;
unsigned long emergencyUntil = 0;

bool sedangTidur = false;
bool modeInputPin = false;
bool sedangEmergency = false;
bool sedangMenampilkanAkses = false;

String inputPin = "";
int jumlahSalahPin = 0;
float jarakCm = -1.0;

void kirimEvent(int tipe, char k, String isi) {
  Event ev;
  ev.tipe = tipe;
  ev.tombol = k;
  isi.toCharArray(ev.isi, sizeof(ev.isi));
  xQueueSend(antrianEvent, &ev, 0);
}

void kirimMQTT(String topik, String isi, bool retained) {
  PesanMQTT p;
  topik.toCharArray(p.topik, sizeof(p.topik));
  isi.toCharArray(p.isi, sizeof(p.isi));
  p.retained = retained;
  xQueueSend(antrianPublish, &p, 0);
}

void tampilLCD(int baris, String teks) {
  if (teks.length() > 16) {
    teks = teks.substring(0, 16);
  }
  while (teks.length() < 16) {
    teks += " ";
  }

  xSemaphoreTake(mutexLCD, portMAX_DELAY);
  lcd.setCursor(0, baris);
  lcd.print(teks);
  xSemaphoreGive(mutexLCD);
}

void lampuLCD(bool nyala) {
  xSemaphoreTake(mutexLCD, portMAX_DELAY);
  if (nyala) {
    lcd.backlight();
  } else {
    lcd.noBacklight();
  }
  xSemaphoreGive(mutexLCD);
}

void aturResetAkses(unsigned long durasiMs) {
  sedangMenampilkanAkses = true;
  resetAksesAt = millis() + durasiMs;
  xTimerChangePeriod(timerAkses, pdMS_TO_TICKS(durasiMs), 0);
}

void resetHitungTidur() {
  lastInRangeAt = millis();
  xTimerReset(timerSleep, 0);
}

void bunyiNada(int freq, int durasiMs) {
  tone(PIN_BUZZER, freq);
  vTaskDelay(pdMS_TO_TICKS(durasiMs));
  noTone(PIN_BUZZER);
}

void bunyiKlik() {
  bunyiNada(1800, 45);
}

void bunyiAksesDiterima() {
  bunyiNada(2100, 110);
  vTaskDelay(pdMS_TO_TICKS(50));
  bunyiNada(2600, 160);
}

void bunyiAksesDitolak() {
  bunyiNada(950, 200);
  vTaskDelay(pdMS_TO_TICKS(70));
  bunyiNada(650, 280);
}

unsigned long sisaDetikEmergency() {
  if (millis() >= emergencyUntil) {
    return 0;
  }
  return (emergencyUntil - millis() + 999) / 1000;
}

void tampilkanSiaga() {
  digitalWrite(PIN_LED_OK, LOW);
  digitalWrite(PIN_LED_TOLAK, LOW);
  digitalWrite(PIN_LED_ALARM, LOW);
  sedangMenampilkanAkses = false;
  modeInputPin = false;
  inputPin = "";

  if (sedangEmergency) {
    tampilLCD(0, "AUTO EMERGENCY");
    tampilLCD(1, "Tunggu " + String(sisaDetikEmergency()) + " dtk");
    return;
  }

  if (sedangTidur) {
    tampilLCD(0, "Mode Sleep");
    tampilLCD(1, "Dekat <=5cm wake");
    return;
  }

  tampilLCD(0, "Pintu Siaga");
  if (mqttTerhubung) {
    tampilLCD(1, "B:Wajah C:PIN");
  } else if (wifiTerhubung) {
    tampilLCD(1, "WiFi OK, MQTT...");
  } else {
    tampilLCD(1, "Menyambung...");
  }
}

bool sedangDiam() {
  if (sedangTidur || sedangEmergency || sedangMenampilkanAkses || modeInputPin) {
    return false;
  }
  return true;
}

void masukModeSleep() {
  if (sedangTidur || sedangEmergency) return;
  sedangTidur = true;
  modeInputPin = false;
  inputPin = "";
  sedangMenampilkanAkses = false;

  digitalWrite(PIN_LED_OK, LOW);
  digitalWrite(PIN_LED_TOLAK, LOW);
  digitalWrite(PIN_LED_ALARM, LOW);
  digitalWrite(PIN_LED_WIFI, LOW);

  kirimMQTT(TOPIK_STATUS, "tidur", true);

  tampilLCD(0, "Mode Sleep");
  tampilLCD(1, "Dekat <=5cm wake");
  lampuLCD(false);
  Serial.println("Sleep aktif (>5 detik tidak ada objek <=5 cm).");
}

void bangunDariSleep(String sumber) {
  resetHitungTidur();
  if (!sedangTidur) return;

  sedangTidur = false;
  lampuLCD(true);
  if (wifiTerhubung) {
    digitalWrite(PIN_LED_WIFI, HIGH);
  }
  kirimMQTT(TOPIK_STATUS, "aktif", true);

  bunyiKlik();
  tampilkanSiaga();
  Serial.println("Bangun dari sleep via: " + sumber);
}

void tickEmergency() {
  if (!sedangEmergency) return;
  tampilLCD(0, "AUTO EMERGENCY");
  tampilLCD(1, "Tunggu " + String(sisaDetikEmergency()) + " dtk");
  digitalWrite(PIN_LED_ALARM, !digitalRead(PIN_LED_ALARM));
  bunyiNada(1200, 120);
}

void mulaiAutoEmergency() {
  sedangEmergency = true;
  modeInputPin = false;
  inputPin = "";
  sedangMenampilkanAkses = false;
  emergencyUntil = millis() + DURASI_EMERGENCY_MS;
  xTimerStop(timerAkses, 0);
  xTimerStop(timerSleep, 0);

  digitalWrite(PIN_LED_OK, LOW);
  digitalWrite(PIN_LED_TOLAK, HIGH);
  digitalWrite(PIN_LED_ALARM, HIGH);

  tampilLCD(0, "AUTO EMERGENCY");
  tampilLCD(1, "Tunggu 30 dtk");
  Serial.println("3x salah PIN -> AUTO EMERGENCY 30 detik.");
  bunyiAksesDitolak();

  xTimerStart(timerEmergency, 0);
  xTimerStart(timerTickEmergency, 0);
  tickEmergency();
}

void selesaiAutoEmergency() {
  if (!sedangEmergency) return;
  xTimerStop(timerTickEmergency, 0);
  sedangEmergency = false;
  jumlahSalahPin = 0;
  lampuLCD(true);
  Serial.println("Auto emergency selesai (30 detik).");
  resetHitungTidur();
  tampilkanSiaga();
}

void beriAksesDiterima(String sumber) {
  jumlahSalahPin = 0;
  modeInputPin = false;
  inputPin = "";
  aturResetAkses(3000);

  digitalWrite(PIN_LED_OK, HIGH);
  digitalWrite(PIN_LED_TOLAK, LOW);
  digitalWrite(PIN_LED_ALARM, LOW);

  tampilLCD(0, "Akses Diterima");
  tampilLCD(1, sumber);
  Serial.println("AKSES DITERIMA (" + sumber + ")");
  bunyiAksesDiterima();
}

void beriAksesDitolak(String alasan) {
  aturResetAkses(2500);

  digitalWrite(PIN_LED_OK, LOW);
  digitalWrite(PIN_LED_TOLAK, HIGH);
  digitalWrite(PIN_LED_ALARM, HIGH);

  tampilLCD(0, "Akses Ditolak");
  tampilLCD(1, alasan);
  Serial.println("AKSES DITOLAK (" + alasan + ")");
  bunyiAksesDitolak();
}

void periksaPIN() {
  if (inputPin == PIN_BENAR) {
    beriAksesDiterima("PIN Benar");
    return;
  }

  jumlahSalahPin++;
  Serial.println("PIN salah (" + inputPin + "), percobaan ke-" + String(jumlahSalahPin));
  inputPin = "";
  modeInputPin = false;

  if (jumlahSalahPin >= MAX_SALAH_PIN) {
    mulaiAutoEmergency();
  } else {
    beriAksesDitolak("PIN Salah (" + String(jumlahSalahPin) + "/3)");
  }
}

float bacaUltrasonikCm() {
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);

  long durasi = pulseIn(PIN_ECHO, HIGH, 15000);
  if (durasi <= 0) {
    return -1.0;
  }
  return durasi * 0.0343 / 2.0;
}

void prosesHasilVerifikasi(String pesan) {
  if (sedangEmergency) return;

  if (sedangTidur) {
    bangunDariSleep("MQTT Hasil");
  }
  resetHitungTidur();

  if (pesan.indexOf("true") >= 0) {
    beriAksesDiterima("Wajah Cocok");
  } else if (pesan.indexOf("false") >= 0) {
    beriAksesDitolak("Wajah Tdk Cocok");
  } else {
    aturResetAkses(2500);
    tampilLCD(0, "Respon Pintu");
    tampilLCD(1, pesan);
    bunyiKlik();
  }
}

void tampilInputPin() {
  String masked = "";
  for (int i = 0; i < 4; i++) {
    if (i < inputPin.length()) {
      masked += "*";
    } else {
      masked += "_";
    }
  }
  tampilLCD(0, "Masukkan PIN:");
  tampilLCD(1, "PIN: " + masked + " #=OK");
}

void prosesTombol(char k) {
  if (sedangTidur) {
    bangunDariSleep("Keypad");
  }

  if (sedangEmergency) {
    bunyiNada(700, 120);
    return;
  }

  resetHitungTidur();
  Serial.print("Tombol: ");
  Serial.println(k);

  if (k == 'C' && !modeInputPin) {
    modeInputPin = true;
    inputPin = "";
    sedangMenampilkanAkses = false;
    xTimerStop(timerAkses, 0);
    bunyiKlik();
    tampilLCD(0, "Masukkan PIN:");
    tampilLCD(1, "PIN: ____ *=Btl");
    return;
  }

  if (modeInputPin) {
    if (k == '*') {
      bunyiKlik();
      tampilkanSiaga();
    } else if (k == '#') {
      periksaPIN();
    } else if (k >= '0' && k <= '9') {
      bunyiKlik();
      if (inputPin.length() < 4) {
        inputPin += k;
      }
      tampilInputPin();
      if (inputPin.length() == 4) {
        vTaskDelay(pdMS_TO_TICKS(120));
        periksaPIN();
      }
    } else {
      bunyiNada(900, 120);
    }
    return;
  }

  if (k == 'B') {
    if (mqttTerhubung) {
      kirimMQTT(TOPIK_MINTA, "minta_wajah", false);
      aturResetAkses(TUNGGU_WAJAH_MS);
      tampilLCD(0, "Cek Wajah...");
      tampilLCD(1, "Lihat kamera");
      bunyiKlik();
    } else {
      beriAksesDitolak("MQTT Terputus");
    }
    return;
  }

  if (k >= '1' && k <= '4') {
    int idx = k - '1';
    digitalWrite(ledPins[idx], !digitalRead(ledPins[idx]));
    aturResetAkses(1500);
    tampilLCD(0, "Tombol " + String(k));
    tampilLCD(1, "LED " + String(idx + 1) + " diubah");
    bunyiKlik();
  } else if (k == '5') {
    aturResetAkses(1500);
    tampilLCD(0, "Tes Buzzer");
    tampilLCD(1, "Pintu Siaga");
    bunyiNada(2000, 250);
  } else {
    aturResetAkses(1500);
    tampilLCD(0, "Tombol " + String(k));
    tampilLCD(1, "C:PIN B:Wajah");
    bunyiKlik();
  }
}

void callbackMQTT(char* topic, byte* payload, unsigned int length) {
  String pesan = "";
  for (int i = 0; i < length; i++) {
    pesan += (char)payload[i];
  }
  Serial.println("MQTT masuk [" + String(topic) + "]: " + pesan);

  if (String(topic) == TOPIK_HASIL) {
    kirimEvent(EVT_HASIL_WAJAH, 0, pesan);
  }
}

void hubungkanWiFi() {
  if (WiFi.status() == WL_CONNECTED) {
    wifiTerhubung = true;
    if (!sedangTidur) digitalWrite(PIN_LED_WIFI, HIGH);
    return;
  }

  wifiTerhubung = false;
  digitalWrite(PIN_LED_WIFI, LOW);
  Serial.println("Menghubungkan ke Wi-Fi: " + String(WIFI_SSID));
  kirimEvent(EVT_WIFI_MENYAMBUNG, 0, "");

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  unsigned long mulai = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - mulai < 15000) {
    vTaskDelay(pdMS_TO_TICKS(500));
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    wifiTerhubung = true;
    if (!sedangTidur) digitalWrite(PIN_LED_WIFI, HIGH);
    Serial.print("Wi-Fi terhubung! IP: ");
    Serial.println(WiFi.localIP());
  } else {
    digitalWrite(PIN_LED_WIFI, LOW);
    Serial.println("Wi-Fi gagal terhubung.");
  }
  kirimEvent(EVT_KONEKSI_BERUBAH, 0, "");
}

void hubungkanMQTT() {
  if (WiFi.status() != WL_CONNECTED) return;
  if (mqttClient.connected()) return;

  String clientId = "esp32-smartdoor-" + String(random(100000));
  Serial.println("Menghubungkan ke MQTT broker " + String(MQTT_BROKER));

  if (mqttClient.connect(clientId.c_str(), TOPIK_STATUS, 1, true, "tidur")) {
    Serial.println("MQTT terhubung!");
    if (!sedangTidur) digitalWrite(PIN_LED_WIFI, HIGH);
    mqttClient.subscribe(TOPIK_HASIL);
    mqttTerhubung = true;
    kirimEvent(EVT_KONEKSI_BERUBAH, 0, "");
  } else {
    Serial.print("MQTT gagal, rc=");
    Serial.println(mqttClient.state());
  }
}

void cbTimerSleep(TimerHandle_t t) {
  kirimEvent(EVT_TIDUR, 0, "");
}

void cbTimerAkses(TimerHandle_t t) {
  kirimEvent(EVT_AKSES_SELESAI, 0, "");
}

void cbTimerEmergency(TimerHandle_t t) {
  kirimEvent(EVT_EMERGENCY_SELESAI, 0, "");
}

void cbTimerTickEmergency(TimerHandle_t t) {
  kirimEvent(EVT_EMERGENCY_TICK, 0, "");
}

void taskSensor(void* param) {
  while (true) {
    jarakCm = bacaUltrasonikCm();
    if (jarakCm > 0 && jarakCm <= BATAS_JARAK_CM && !sedangEmergency) {
      kirimEvent(EVT_OBJEK_DEKAT, 0, "");
    }
    vTaskDelay(pdMS_TO_TICKS(250));
  }
}

void taskKeypad(void* param) {
  while (true) {
    char k = keypad.getKey();
    if (k) {
      kirimEvent(EVT_TOMBOL, k, "");
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

void taskLogika(void* param) {
  Event ev;
  tampilkanSiaga();
  resetHitungTidur();

  while (true) {
    xQueueReceive(antrianEvent, &ev, portMAX_DELAY);

    if (ev.tipe == EVT_TOMBOL) {
      prosesTombol(ev.tombol);
    }
    else if (ev.tipe == EVT_OBJEK_DEKAT) {
      if (sedangTidur) {
        bangunDariSleep("HC-SR04 <=5cm");
      } else if (!sedangEmergency) {
        resetHitungTidur();
      }
    }
    else if (ev.tipe == EVT_HASIL_WAJAH) {
      prosesHasilVerifikasi(String(ev.isi));
    }
    else if (ev.tipe == EVT_TIDUR) {
      if (sedangDiam() && millis() - lastInRangeAt >= WAKTU_TIDUR_MS - 20) {
        masukModeSleep();
      }
    }
    else if (ev.tipe == EVT_AKSES_SELESAI) {
      if (!sedangEmergency && sedangMenampilkanAkses && millis() + 20 >= resetAksesAt) {
        resetHitungTidur();
        tampilkanSiaga();
      }
    }
    else if (ev.tipe == EVT_EMERGENCY_TICK) {
      tickEmergency();
    }
    else if (ev.tipe == EVT_EMERGENCY_SELESAI) {
      selesaiAutoEmergency();
    }
    else if (ev.tipe == EVT_KONEKSI_BERUBAH) {
      if (sedangDiam()) {
        tampilkanSiaga();
      }
    }
    else if (ev.tipe == EVT_WIFI_MENYAMBUNG) {
      if (sedangDiam()) {
        tampilLCD(0, "Koneksi Wi-Fi");
        tampilLCD(1, "Mohon tunggu...");
      }
    }
  }
}

void taskJaringan(void* param) {
  mqttClient.setServer(MQTT_BROKER, MQTT_PORT);
  mqttClient.setCallback(callbackMQTT);

  unsigned long lastMqttReconnectAttempt = 0;
  bool mqttSebelumnya = false;
  PesanMQTT p;

  hubungkanWiFi();
  hubungkanMQTT();

  while (true) {
    if (WiFi.status() != WL_CONNECTED) {
      hubungkanWiFi();
    }

    if (WiFi.status() == WL_CONNECTED && !mqttClient.connected()) {
      if (millis() - lastMqttReconnectAttempt > 5000) {
        lastMqttReconnectAttempt = millis();
        hubungkanMQTT();
      }
    }

    if (mqttClient.connected()) {
      mqttClient.loop();
    }

    mqttTerhubung = mqttClient.connected();
    if (mqttTerhubung != mqttSebelumnya) {
      mqttSebelumnya = mqttTerhubung;
      kirimEvent(EVT_KONEKSI_BERUBAH, 0, "");
    }

    while (xQueueReceive(antrianPublish, &p, 0) == pdTRUE) {
      if (mqttClient.connected()) {
        mqttClient.publish(p.topik, p.isi, p.retained);
      }
    }

    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

void setup() {
  Serial.begin(115200);
  for (int i = 0; i < 4; i++) {
    pinMode(ledPins[i], OUTPUT);
    digitalWrite(ledPins[i], LOW);
  }
  pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
  digitalWrite(PIN_TRIG, LOW);

  Wire.begin(21, 22);
  lcd.init();
  lcd.backlight();

  mutexLCD       = xSemaphoreCreateMutex();
  antrianEvent   = xQueueCreate(20, sizeof(Event));
  antrianPublish = xQueueCreate(10, sizeof(PesanMQTT));

  timerSleep         = xTimerCreate("timerSleep", pdMS_TO_TICKS(WAKTU_TIDUR_MS), pdFALSE, NULL, cbTimerSleep);
  timerEmergency     = xTimerCreate("timerEmergency", pdMS_TO_TICKS(DURASI_EMERGENCY_MS), pdFALSE, NULL, cbTimerEmergency);
  timerTickEmergency = xTimerCreate("timerTickEmg", pdMS_TO_TICKS(1000), pdTRUE, NULL, cbTimerTickEmergency);
  timerAkses         = xTimerCreate("timerAkses", pdMS_TO_TICKS(1500), pdFALSE, NULL, cbTimerAkses);

  tampilLCD(0, "Smart Door");
  tampilLCD(1, "Memulai sistem...");

  for (int i = 0; i < 4; i++) {
    digitalWrite(ledPins[i], HIGH);
    delay(200);
    digitalWrite(ledPins[i], LOW);
  }
  bunyiKlik();

  xTaskCreatePinnedToCore(taskJaringan, "taskJaringan", 8192, NULL, 1, NULL, 0);
  xTaskCreatePinnedToCore(taskLogika,   "taskLogika",   6144, NULL, 3, NULL, 1);
  xTaskCreatePinnedToCore(taskKeypad,   "taskKeypad",   3072, NULL, 2, NULL, 1);
  xTaskCreatePinnedToCore(taskSensor,   "taskSensor",   3072, NULL, 2, NULL, 1);
}

void loop() {
  vTaskDelete(NULL);
}
