#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include "DHT.h"
#include <WiFiManager.h> // <-- Thư viện cài đặt Wi-Fi

// --- CẤU HÌNH MQTT ---
char mqttServer[40] = "192.168.2.253"; 
char mqttUser[40] = ""; 
char mqttPassword[40] = "";
const int mqttPort = 1883;
const char* mqttDataTopic = "iot/fire_project/data";
const char* mqttCommandTopic = "iot/fire_project/command";

// --- ĐỊNH NGHĨA CHÂN ---
#define DHTPIN 4
#define DHTTYPE DHT11
DHT dht(DHTPIN, DHTTYPE);
#define FLAME_PIN 26
#define MQ135_PIN 34
#define IR_SENSOR_PIN 27
#define BUZZER_PIN 23
#define LED_PIN 5

// --- BIẾN TRẠNG THÁI ---
bool offlineMode = true;
bool alarmActive = false;
unsigned long lastMQTTAttempt = 0;
unsigned long lastBeepTime = 0;
const unsigned long MQTT_RETRY_INTERVAL = 10000;
const unsigned long BEEP_INTERVAL = 400;
int mqttFailCount = 0;
const int MAX_MQTT_FAILS = 3;
const char* DEVICE_ID = "ESP_FIRE_01";

// --- TỰ ĐỘNG RESTART ---
unsigned long offlineSince = 0;
const unsigned long RESTART_AFTER_OFFLINE_MS = 300000;

// --- NGƯỠNG ---
const int AIR_THRESHOLD = 800;
const float TEMP_THRESHOLD = 45.0;
const float HUMIDITY_LOW = 30.0;

// --- MQTT Client ---
WiFiClient espClient;
PubSubClient client(espClient);

// --- HÀM CÀI ĐẶT ---
void setup() {
  Serial.begin(115200);
  
  pinMode(0, INPUT_PULLUP);
  pinMode(FLAME_PIN, INPUT_PULLUP);
  pinMode(MQ135_PIN, INPUT);
  pinMode(IR_SENSOR_PIN, INPUT_PULLUP);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(LED_PIN, OUTPUT);
  
  digitalWrite(BUZZER_PIN, HIGH);
  digitalWrite(LED_PIN, LOW);
  
  dht.begin();
  setupWifi();
  
  if (WiFi.status() == WL_CONNECTED) {
    client.setServer(mqttServer, mqttPort);
    client.setCallback(callback);
  } else {
    Serial.println("!!! KHONG CO WI-FI - BAT CHE DO OFFLINE !!!");
  }
}

// --- HÀM KẾT NỐI WI-FI ---
void setupWifi() {
  WiFiManager wm;
  wm.setConfigPortalTimeout(60);

  WiFiManagerParameter custom_mqtt_server("mqtt_server", "MQTT Server IP", mqttServer, 40);
  WiFiManagerParameter custom_mqtt_user("mqtt_user", "MQTT User (neu co)", mqttUser, 40);
  WiFiManagerParameter custom_mqtt_pass("mqtt_pass", "MQTT Password (neu co)", mqttPassword, 40);
  
  wm.addParameter(&custom_mqtt_server);
  wm.addParameter(&custom_mqtt_user);
  wm.addParameter(&custom_mqtt_pass);

  Serial.println("Khoi tao WiFiManager...");

  if (wm.autoConnect("ESP_Fire_Alarm", "12345678")) {
    Serial.println("\nDa ket noi Wi-Fi (da luu)!");
    Serial.print("Dia chi IP: ");
    Serial.println(WiFi.localIP());

    strcpy(mqttServer, custom_mqtt_server.getValue());
    strcpy(mqttUser, custom_mqtt_user.getValue());
    strcpy(mqttPassword, custom_mqtt_pass.getValue());
    
    Serial.print("Da luu MQTT Server: "); Serial.println(mqttServer);
    Serial.print("Da luu MQTT User: "); Serial.println(mqttUser);
    
    offlineMode = false;
  } else {
    Serial.println("\n!!! KHONG THE KET NOI WI-FI (HET GIO CAI DAT) !!!");
    offlineMode = true;
  }
}

// --- XỬ LÝ LỆNH TỪ MQTT ---
void callback(char* topic, byte* payload, unsigned int length) {
  Serial.print("Nhan duoc tin nhan tu topic [");
  Serial.print(topic);
  Serial.print("]: ");
  String message = "";
  for (int i = 0; i < length; i++) {
    message += (char)payload[i];
  }
  Serial.println(message);

  if (String(topic) == mqttCommandTopic) {
    if (message == "ALARM_ON") {
      Serial.println("!!! SERVER RA LENH: BAT BAO DONG (Tu Camera) !!!");
      digitalWrite(BUZZER_PIN, LOW);
      digitalWrite(LED_PIN, HIGH);
      delay(2000);
      digitalWrite(BUZZER_PIN, HIGH);
      digitalWrite(LED_PIN, LOW);
    }
  }
}

// --- KẾT NỐI LẠI MQTT ---
void reconnect() {
  if (millis() - lastMQTTAttempt < MQTT_RETRY_INTERVAL) {
    return;
  }
  lastMQTTAttempt = millis();

  if (WiFi.status() == WL_CONNECTED) {
    if (!client.connected()) {
      Serial.print("Dang ket noi MQTT...");
      
      bool result;
      if (String(mqttUser) == "") {
        result = client.connect("ESP32_FireClient");
      } else {
        result = client.connect("ESP32_FireClient", mqttUser, mqttPassword);
      }

      if (result) {
        Serial.println("Da ket noi!");
        client.subscribe(mqttCommandTopic);
        Serial.print("Da dang ky topic: ");
        Serial.println(mqttCommandTopic);
        mqttFailCount = 0;
      } else {
        Serial.print("Loi, rc=");
        Serial.print(client.state());
        Serial.println(" - Thu lai sau 10s");
        mqttFailCount++;
        if (mqttFailCount >= MAX_MQTT_FAILS) {
          Serial.println("!!! LOI SERVER MQTT - CHUYEN SANG CHE DO OFFLINE !!!");
        }
      }
    }
  } else {
    Serial.println("Wi-Fi mat ket noi, chuyen sang che do offline.");
  }
}

// --- LOGIC BÁO ĐỘNG OFFLINE ---
bool checkOfflineDanger(float temp, float humidity, int airValue, int fireState, int irValue) {
  bool danger = false;
  if (fireState == LOW) { Serial.println("!!! [OFFLINE] PHAT HIEN LUA !!!"); danger = true; }
  if (irValue == 0) { Serial.println("!!! [OFFLINE] PHAT HIEN VAT CAN !!!"); danger = true; }
  if (airValue < AIR_THRESHOLD) { Serial.printf("!!! [OFFLINE] CANH BAO KHONG KHI: %d\n", airValue); danger = true; }
  if (temp > TEMP_THRESHOLD) { Serial.printf("!!! [OFFLINE] NHIET DO CAO: %.1fC\n", temp); danger = true; }
  return danger;
}

// --- HÀM BÁO ĐỘNG ---
void handleAlarm(bool shouldAlarm) {
  if (shouldAlarm) {
    if (!alarmActive) { Serial.println("==> BAT BAO DONG"); alarmActive = true; }
    unsigned long currentTime = millis();
    if (currentTime - lastBeepTime >= BEEP_INTERVAL) {
      lastBeepTime = currentTime;
      digitalWrite(BUZZER_PIN, !digitalRead(BUZZER_PIN));
      digitalWrite(LED_PIN, !digitalRead(LED_PIN));
    }
  } else {
    if (alarmActive) { Serial.println("==> TAT BAO DONG"); alarmActive = false; }
    digitalWrite(BUZZER_PIN, HIGH);
    digitalWrite(LED_PIN, LOW);
  }
}

// --- LOOP ---
void loop() {
  // 1. Nút reset Wi-Fi
  if (digitalRead(0) == LOW) {
    delay(50);
    if (digitalRead(0) == LOW) {
      Serial.println("!!! NUT BOOT DUOC NHAN GIU !!!");
      Serial.println("Dang xoa cau hinh Wi-Fi/MQTT va khoi dong lai...");
      WiFiManager wm;
      wm.resetSettings();
      Serial.println("Da xoa. Khoi dong lai...");
      delay(1000);
      ESP.restart();
    }
  }

  // 2. Kiểm tra trạng thái mạng
  if (WiFi.status() == WL_CONNECTED && client.connected()) {
    if (offlineMode) {
      Serial.println("Da co Wi-Fi + MQTT → CHUYEN ONLINE");
      offlineMode = false;
      offlineSince = 0;
    }
    client.loop();
    mqttFailCount = 0;
  } else {
    if (!offlineMode) {
      Serial.println("!!! MAT KET NOI MANG (Wi-Fi hoac MQTT) → CHUYEN OFFLINE !!!");
      offlineMode = true;
      offlineSince = millis();
    }

    if (WiFi.status() != WL_CONNECTED) {
      static unsigned long lastWifiRetry = 0;
      if (millis() - lastWifiRetry > 30000) {
        lastWifiRetry = millis();
        Serial.println("Dang thu ket noi lai Wi-Fi...");
        WiFi.begin();
      }
    } else if (!client.connected()) {
      reconnect();
    }

    if (millis() - offlineSince > RESTART_AFTER_OFFLINE_MS) {
      Serial.println("!!! Da offline qua 5 phut. Tu dong khoi dong lai...");
      delay(1000);
      ESP.restart();
    }
  }

  // 3. Đọc cảm biến
  int fireState = digitalRead(FLAME_PIN);
  float humidity = dht.readHumidity();
  float temp_c = dht.readTemperature();
  int mq135_value = analogRead(MQ135_PIN);
  int irValue = digitalRead(IR_SENSOR_PIN);

  if (isnan(humidity) || isnan(temp_c)) {
    Serial.println("Loi doc DHT11!");
    delay(2000);
    return;
  }

  Serial.print(offlineMode ? "[OFFLINE] " : "[ONLINE] ");
  Serial.printf("T: %.1fC, H: %.1f%%, Gas: %d, Fire: %d, IR: %d\n",
                temp_c, humidity, mq135_value, fireState, irValue);

  // 4. Xử lý báo động
  bool shouldAlarm = false;
  if (offlineMode) {
    shouldAlarm = checkOfflineDanger(temp_c, humidity, mq135_value, fireState, irValue);
  } else {
    if (fireState == LOW || irValue == 0 || mq135_value < AIR_THRESHOLD) {
      if (fireState == LOW) Serial.println("!!! CANH BAO LUA (ONLINE) !!!");
      if (irValue == 0) Serial.println("!!! CANH BAO VAT CAN (ONLINE) !!!");
      if (mq135_value < AIR_THRESHOLD) Serial.println("!!! CANH BAO O NHIEM (ONLINE) !!!");
      shouldAlarm = true;
    }
  }
  handleAlarm(shouldAlarm);

  // 5. Gửi dữ liệu MQTT
  static unsigned long lastSendTime = 0;
  if (!offlineMode && client.connected()) {
    if (millis() - lastSendTime >= 5000) {
      lastSendTime = millis();
      JsonDocument doc;
      doc["deviceId"] = DEVICE_ID;
      doc["temperature"] = temp_c;
      doc["humidity"] = humidity;
      doc["airValue"] = mq135_value;
      doc["isFire"] = fireState;
      doc["irValue"] = irValue;
      doc["mode"] = "online";

      String jsonPayload;
      serializeJson(doc, jsonPayload);

      if (client.publish(mqttDataTopic, jsonPayload.c_str())) {
        Serial.println("-> Gui du lieu len MQTT thanh cong");
      } else {
        Serial.println("-> Loi gui MQTT, chuyen sang offline");
        mqttFailCount++;
        if (mqttFailCount >= MAX_MQTT_FAILS) {
          offlineMode = true;
        }
      }
    }
  }

  delay(100);
}
