#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <DHT.h>

// ==================== FreeRTOS 头文件 ====================
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>

// ==================== WiFi 配置 ====================
const char *ssid = "80";
const char *password = "1234567890";

// ==================== 后端服务器配置（保持不变）====================
const char *server_url = "http://192.168.209.79:5000/api/device/data";

// ==================== 传感器引脚定义 ====================
#define DHTPIN 4
#define DHTTYPE DHT22
#define SOUND_PIN 5
#define PMS_RX_PIN 16
#define PMS_TX_PIN 17
#define MQ135_PIN 6
#define BUZZER_PIN 9
#define ALERT_LED_PIN 8

// ==================== 报警阈值 ====================
#define TEMP_HIGH_THRESHOLD 50.0
#define TEMP_LOW_THRESHOLD -5.0
#define PM25_THRESHOLD 75.0
#define PM10_THRESHOLD 150.0
#define SOUND_THRESHOLD 800
#define MQ135_THRESHOLD 100.0

// ==================== MQ135 参数 ====================
#define RLOAD 10.0
#define VCC 5.0
#define RZERO 76.63

// ==================== RTOS 信号量和队列 ====================
SemaphoreHandle_t xMutex;
QueueHandle_t xSensorDataQueue;

// ==================== 传感器数据结构体 ====================
struct SensorData
{
    float temperature;
    float humidity;
    uint16_t pm1_0;
    uint16_t pm2_5;
    uint16_t pm10;
    int sound;
    float mq135_voltage;
    float mq135_ppm;
    bool has_alert;
    String alert_messages;
};

// ==================== 全局对象 ====================
DHT dht(DHTPIN, DHTTYPE);
SensorData g_sensorData;
WiFiClient client;

// ==================== 函数声明 ====================
void sensorTask(void *pvParameters);
void httpTask(void *pvParameters);
void alertTask(void *pvParameters);
void ledTask(void *pvParameters);
void connectWiFi();
bool readPMS(uint16_t &pm1_0, uint16_t &pm2_5, uint16_t &pm10);
float readMQ135Voltage();
float calculateMQ135PPM(float voltage);
String getAirQuality(uint16_t pm2_5, uint16_t pm10);
String getGasQuality(float ppm);
void sendDataToServer(SensorData data);

// ==================== WiFi 连接 ====================
void connectWiFi()
{
    Serial.print("正在连接 WiFi");
    WiFi.begin(ssid, password);
    int attempts = 0;
    while (WiFi.status() != WL_CONNECTED && attempts < 20)
    {
        delay(500);
        Serial.print(".");
        attempts++;
    }
    if (WiFi.status() == WL_CONNECTED)
    {
        Serial.println("\n✅ WiFi 连接成功！");
        Serial.print("IP地址: ");
        Serial.println(WiFi.localIP());
    }
}

// ==================== 传感器函数 ====================
bool readPMS(uint16_t &pm1_0, uint16_t &pm2_5, uint16_t &pm10)
{
    uint8_t buffer[32];
    int idx = 0;
    unsigned long startTime = millis();
    while (Serial2.available() < 32 && (millis() - startTime) < 3000)
        delay(10);
    if (Serial2.available() < 32)
        return false;
    while (Serial2.available() && idx < 32)
        buffer[idx++] = Serial2.read();

    int headerPos = -1;
    for (int i = 0; i < idx - 1; i++)
    {
        if (buffer[i] == 0x42 && buffer[i + 1] == 0x4D)
        {
            headerPos = i;
            break;
        }
    }
    if (headerPos == -1 || headerPos + 32 > idx)
        return false;

    uint16_t sum = 0;
    for (int i = headerPos; i < headerPos + 30; i++)
        sum += buffer[i];
    uint16_t checksum = (buffer[headerPos + 30] << 8) | buffer[headerPos + 31];
    if (sum != checksum)
        return false;

    pm1_0 = (buffer[headerPos + 8] << 8) | buffer[headerPos + 9];
    pm2_5 = (buffer[headerPos + 10] << 8) | buffer[headerPos + 11];
    pm10 = (buffer[headerPos + 12] << 8) | buffer[headerPos + 13];
    return true;
}

float readMQ135Voltage()
{
    return analogRead(MQ135_PIN) * (5.0 / 4095.0);
}

float calculateMQ135PPM(float voltage)
{
    if (voltage <= 0.001)
        return 0;
    float rs = (VCC - voltage) / voltage * RLOAD;
    float ratio = rs / RZERO;
    float ppm = 10.0 * pow(ratio, -2.5);
    if (ppm < 0)
        ppm = 0;
    if (ppm > 1000)
        ppm = 1000;
    return ppm;
}

String getAirQuality(uint16_t pm2_5, uint16_t pm10)
{
    if (pm2_5 <= 35 && pm10 <= 50)
        return "优";
    if (pm2_5 <= 75 && pm10 <= 100)
        return "良";
    if (pm2_5 <= 115 && pm10 <= 150)
        return "轻度污染";
    if (pm2_5 <= 150 && pm10 <= 200)
        return "中度污染";
    return "重度污染";
}

String getGasQuality(float ppm)
{
    if (ppm < 50)
        return "优";
    if (ppm < 100)
        return "良";
    if (ppm < 200)
        return "中等";
    return "差";
}

// ==================== HTTP上报函数 ====================
void sendDataToServer(SensorData data)
{
    StaticJsonDocument<512> doc;
    doc["temperature"] = data.temperature;
    doc["humidity"] = data.humidity;
    doc["pm1_0"] = data.pm1_0;
    doc["pm2_5"] = data.pm2_5;
    doc["pm10"] = data.pm10;
    doc["sound"] = data.sound;
    doc["mq135_voltage"] = data.mq135_voltage;
    doc["mq135_ppm"] = data.mq135_ppm;
    doc["air_quality"] = getAirQuality(data.pm2_5, data.pm10);
    doc["gas_quality"] = getGasQuality(data.mq135_ppm);
    doc["has_alert"] = data.has_alert;
    doc["alert_messages"] = data.alert_messages;

    String jsonString;
    serializeJson(doc, jsonString);

    HTTPClient http;
    http.begin(server_url);
    http.addHeader("Content-Type", "application/json");
    int httpCode = http.POST(jsonString);
    if (httpCode > 0 && httpCode == HTTP_CODE_OK)
    {
        Serial.println("[HTTP] 数据上报成功");
    }
    else
    {
        Serial.printf("[HTTP] 上报失败, code=%d\n", httpCode);
    }
    http.end();
}

// ==================== RTOS 任务1: 传感器采集 ====================
void sensorTask(void *pvParameters)
{
    TickType_t xLastWakeTime = xTaskGetTickCount();
    const TickType_t xFrequency = pdMS_TO_TICKS(3000);

    while (1)
    {
        vTaskDelayUntil(&xLastWakeTime, xFrequency);

        SensorData data;
        data.temperature = dht.readTemperature();
        data.humidity = dht.readHumidity();
        if (isnan(data.temperature))
            data.temperature = 0;
        if (isnan(data.humidity))
            data.humidity = 0;

        data.sound = analogRead(SOUND_PIN);
        readPMS(data.pm1_0, data.pm2_5, data.pm10);
        data.mq135_voltage = readMQ135Voltage();
        data.mq135_ppm = calculateMQ135PPM(data.mq135_voltage);

        data.has_alert = false;
        data.alert_messages = "";
        if (data.temperature >= TEMP_HIGH_THRESHOLD || data.temperature <= TEMP_LOW_THRESHOLD)
        {
            data.has_alert = true;
            data.alert_messages += "温度报警 ";
        }
        if (data.pm2_5 >= PM25_THRESHOLD)
        {
            data.has_alert = true;
            data.alert_messages += "PM2.5报警 ";
        }
        if (data.pm10 >= PM10_THRESHOLD)
        {
            data.has_alert = true;
            data.alert_messages += "PM10报警 ";
        }
        if (data.sound >= SOUND_THRESHOLD)
        {
            data.has_alert = true;
            data.alert_messages += "噪声报警 ";
        }
        if (data.mq135_ppm >= MQ135_THRESHOLD)
        {
            data.has_alert = true;
            data.alert_messages += "气体报警 ";
        }

        if (xSemaphoreTake(xMutex, portMAX_DELAY) == pdTRUE)
        {
            g_sensorData = data;
            xSemaphoreGive(xMutex);
        }
        xQueueSend(xSensorDataQueue, &data, 0);

        Serial.printf("[Sensor] Temp: %.1f°C, PM2.5: %d\n", data.temperature, data.pm2_5);
    }
}

// ==================== RTOS 任务2: HTTP上报 ====================
void httpTask(void *pvParameters)
{
    TickType_t xLastWakeTime = xTaskGetTickCount();
    const TickType_t xFrequency = pdMS_TO_TICKS(10000);

    while (1)
    {
        vTaskDelayUntil(&xLastWakeTime, xFrequency);

        if (WiFi.status() != WL_CONNECTED)
        {
            Serial.println("[HTTP] WiFi断开，重连...");
            WiFi.reconnect();
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }

        SensorData data;
        if (xQueueReceive(xSensorDataQueue, &data, 0) == pdTRUE)
        {
            sendDataToServer(data);
        }
    }
}

// ==================== RTOS 任务3: 报警处理 ====================
void alertTask(void *pvParameters)
{
    TickType_t xLastWakeTime = xTaskGetTickCount();
    const TickType_t xFrequency = pdMS_TO_TICKS(2000);
    bool lastAlert = false;

    while (1)
    {
        vTaskDelayUntil(&xLastWakeTime, xFrequency);

        bool currentAlert = false;
        if (xSemaphoreTake(xMutex, portMAX_DELAY) == pdTRUE)
        {
            currentAlert = g_sensorData.has_alert;
            xSemaphoreGive(xMutex);
        }

        if (currentAlert && !lastAlert)
        {
            for (int i = 0; i < 3; i++)
            {
                tone(BUZZER_PIN, 2000);
                digitalWrite(ALERT_LED_PIN, HIGH);
                vTaskDelay(pdMS_TO_TICKS(500));
                noTone(BUZZER_PIN);
                digitalWrite(ALERT_LED_PIN, LOW);
                vTaskDelay(pdMS_TO_TICKS(500));
            }
            Serial.println("[Alert] 报警触发！");
        }
        lastAlert = currentAlert;
    }
}

// ==================== RTOS 任务4: LED指示 ====================
void ledTask(void *pvParameters)
{
    TickType_t xLastWakeTime = xTaskGetTickCount();
    bool state = false;

    while (1)
    {
        vTaskDelayUntil(&xLastWakeTime, pdMS_TO_TICKS(1000));
        state = !state;
        digitalWrite(ALERT_LED_PIN, state ? HIGH : LOW);
    }
}

// ==================== 系统初始化 ====================
void setup()
{
    Serial.begin(115200);
    delay(2000);

    Serial.println("\n=================================");
    Serial.println("工地环境检测 - RTOS版");
    Serial.println("HTTP协议 + FreeRTOS");
    Serial.println("=================================\n");

    dht.begin();
    analogReadResolution(12);
    Serial2.begin(9600, SERIAL_8N1, PMS_RX_PIN, PMS_TX_PIN);
    pinMode(MQ135_PIN, INPUT);
    pinMode(BUZZER_PIN, OUTPUT);
    pinMode(ALERT_LED_PIN, OUTPUT);
    digitalWrite(BUZZER_PIN, LOW);
    digitalWrite(ALERT_LED_PIN, LOW);

    Serial.println("✓ 传感器初始化完成");

    Serial.println("\n⏳ PMS7003 预热 (30秒)...");
    for (int i = 30; i > 0; i--)
    {
        Serial.printf("   剩余 %d 秒\r", i);
        delay(1000);
    }
    Serial.println("\n✓ PMS7003 预热完成");

    connectWiFi();

    xMutex = xSemaphoreCreateMutex();
    xSensorDataQueue = xQueueCreate(10, sizeof(SensorData));

    xTaskCreatePinnedToCore(sensorTask, "Sensor", 4096, NULL, 2, NULL, 0);
    xTaskCreatePinnedToCore(httpTask, "HTTP", 4096, NULL, 1, NULL, 0);
    xTaskCreatePinnedToCore(alertTask, "Alert", 2048, NULL, 2, NULL, 1);
    xTaskCreatePinnedToCore(ledTask, "LED", 1024, NULL, 0, NULL, 1);

    Serial.println("✓ RTOS任务已启动\n");
    vTaskDelete(NULL);
}

void loop()
{
    vTaskDelay(portMAX_DELAY);
}