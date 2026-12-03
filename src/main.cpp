#include <Arduino.h>
#include <stdio.h>
#include <Wire.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <HTTPClient.h>
#include <ESPmDNS.h>
#include <U8g2lib.h>
#include <Adafruit_Sensor.h>
#include <Adafruit_BME280.h>
#include <Adafruit_BMP280.h>
#include <ArduinoJson.h>
#include <math.h>

// =========================================================================
// ТЕСТОВИЙ РЕЖИМ (СИМУЛЯТОР ДАТЧИКА BME280)
// =========================================================================
// Встановіть 'true', якщо датчик BME280 ще не підключений.
// Програма генеруватиме динамічні реалістичні показники температури,
// вологості та тиску, що дозволить повністю перевірити:
//   1. Роботу Wi-Fi (підключення до роутера або запуск Точки доступу AP).
//   2. Веб-інтерфейс та збереження параметрів у незалежну пам'ять (Preferences).
//   3. REST API /api/data (JSON формат для віддалених запитів).
//   4. Push-відправку на "Світовий годинник".
//   5. Роботу 0.42" OLED екрана (якщо дисплей підключено).
//
// Коли датчик BME280 буде встановлено — просто змініть true на false!
#define DEMO_SIMULATION_MODE true

// ==========================================
// КОНФІГУРАЦІЯ ПІНІВ I2C
// ==========================================
// Для плат ESP32-C3 з вбудованим 0.42" OLED або зовнішніми датчиками:
#define I2C_SDA 5
#define I2C_SCL 6

// ==========================================
// ДИСПЛЕЙ 0.42" OLED (SSD1306 72x40)
// ==========================================
U8G2_SSD1306_72X40_ER_F_HW_I2C u8g2(U8G2_R0, /* reset=*/ U8X8_PIN_NONE, /* clock=*/ I2C_SCL, /* data=*/ I2C_SDA);

// ==========================================
// СЕНСОРИ
// ==========================================
enum SensorType {
    SENSOR_NONE = 0,
    SENSOR_BMP280,
    SENSOR_BME280
};

SensorType detectedSensor = SENSOR_NONE;
uint8_t sensorI2CAddr = 0x76;

Adafruit_BME280 bme;
Adafruit_BMP280 bmp;

// Поточні вимірювання
float currentTemp = 0.0;
float currentHumidity = 0.0;
float currentPressureHPa = 0.0;
float currentPressureMmHg = 0.0;
bool sensorReadSuccess = false;

// Калібрувальні поправки (зберігаються у Preferences)
float temperatureCorrection = 0.0f; // °C
float humidityCorrection = 0.0f;    // %
float pressureCorrection = 0.0f;    // hPa

// ==========================================
// НАЛАШТУВАННЯ МЕРЕЖІ ТА ВЕБ-СЕРВЕРА
// ==========================================
Preferences prefs;
WebServer server(80);

String wifiSSID = "";
String wifiPassword = "";
String worldClockURL = ""; // Наприклад: http://192.168.1.150/api/weather
int pushIntervalSec = 30;  // Інтервал надсилання на Світовий годинник (секунди)

bool isAPMode = false;
unsigned long lastSensorReadTime = 0;
unsigned long lastSerialLogTime = 0;
unsigned long lastPushTime = 0;
unsigned long oledFlipTime = 0;
bool oledPage = false; // Для чергування показу вологості та тиску на екрані 72x40

// Допоміжна функція для безпечного екранування значень в HTML-атрибутах
String htmlEscape(const String &src) {
    String res = src;
    res.replace("&", "&amp;");
    res.replace("\"", "&quot;");
    res.replace("<", "&lt;");
    res.replace(">", "&gt;");
    return res;
}

// ==========================================
// ФУНКЦІЇ ДАТЧИКА / СИМУЛЯЦІЇ
// ==========================================
uint8_t readChipId(uint8_t addr) {
    Wire.beginTransmission(addr);
    Wire.write(0xD0); // Регістр chip_id
    if (Wire.endTransmission(false) != 0) {
        return 0xFF; // Пристрій не відповідає
    }
    if (Wire.requestFrom(addr, (uint8_t)1) == 1) {
        return Wire.read();
    }
    return 0xFF;
}

void detectAndInitSensor() {
#if DEMO_SIMULATION_MODE
    detectedSensor = SENSOR_BME280;
    sensorReadSuccess = true;
    Serial.println("\n*******************************************************");
    Serial.println("* [УВАГА] АКТИВОВАНО ТЕСТОВИЙ РЕЖИМ (СИМУЛЯЦІЯ BME280) *");
    Serial.println("* Значення температури, вологості та тиску генеруються  *");
    Serial.println("* програмно для перевірки мережі, налаштувань та OLED. *");
    Serial.println("*******************************************************\n");
    return;
#else
    uint8_t addresses[] = {0x76, 0x77};
    for (uint8_t addr : addresses) {
        uint8_t id = readChipId(addr);
        Serial.printf("Перевірка I2C 0x%02X: Chip ID = 0x%02X\n", addr, id);

        if (id == 0x60) {
            sensorI2CAddr = addr;
            if (bme.begin(addr, &Wire)) {
                detectedSensor = SENSOR_BME280;
                Serial.printf("Знайдено BME280 за адресою 0x%02X!\n", addr);
                return;
            }
        } else if (id == 0x58 || id == 0x56 || id == 0x57) {
            sensorI2CAddr = addr;
            if (bmp.begin(addr, id)) {
                detectedSensor = SENSOR_BMP280;
                Serial.printf("Знайдено BMP280 за адресою 0x%02X!\n", addr);
                return;
            }
        }
    }
    detectedSensor = SENSOR_NONE;
    Serial.println("УВАГА: Датчик BME280/BMP280 не виявлено на шині I2C.");
#endif
}

void updateSensorData() {
#if DEMO_SIMULATION_MODE
    // Симуляція плавної динаміки реальних вимірювань за допомогою тригонометричних функцій і шуму
    static float simStep = 0.0f;
    simStep += 0.05f;
    if (simStep > 6.283185f) simStep -= 6.283185f;

    // Температура: коливається біля ~23.5 °C (від 21.5 до 25.5 °C)
    currentTemp = 23.5f + 1.8f * sinf(simStep) + ((random(-15, 16)) / 100.0f);
    
    // Відносна вологість: коливається біля ~54 % (від 45% до 63%)
    currentHumidity = 54.0f + 8.5f * cosf(simStep) + ((random(-20, 21)) / 100.0f);

    // Атмосферний тиск: плавно змінюється біля 752 мм рт. ст. (1002.5 гПа)
    currentPressureMmHg = 752.0f + 3.0f * sinf(simStep * 0.7f) + ((random(-10, 11)) / 100.0f);
    currentPressureHPa = currentPressureMmHg / 0.750062f;

    sensorReadSuccess = true;
    detectedSensor = SENSOR_BME280;
#else
    if (detectedSensor == SENSOR_BME280) {
        currentTemp = bme.readTemperature();
        currentHumidity = bme.readHumidity();
        currentPressureHPa = bme.readPressure() / 100.0F;
        currentPressureMmHg = currentPressureHPa * 0.750062F;
        sensorReadSuccess = !isnan(currentTemp) && !isnan(currentHumidity);
    } else if (detectedSensor == SENSOR_BMP280) {
        currentTemp = bmp.readTemperature();
        currentHumidity = 0.0;
        currentPressureHPa = bmp.readPressure() / 100.0F;
        currentPressureMmHg = currentPressureHPa * 0.750062F;
        sensorReadSuccess = !isnan(currentTemp);
    } else {
        sensorReadSuccess = false;
    }
#endif

    // Поправки застосовуються до кожного нового вимірювання.
    // current* перед цим щоразу заповнюються сирими даними датчика.
    if (sensorReadSuccess) {
        currentTemp += temperatureCorrection;
        if (detectedSensor == SENSOR_BME280) {
            currentHumidity = constrain(currentHumidity + humidityCorrection, 0.0f, 100.0f);
        }
        currentPressureHPa += pressureCorrection;
        currentPressureMmHg = currentPressureHPa * 0.750062f;
    }
}

// ==========================================
// ВІДОБРАЖЕННЯ НА ДИСПЛЕЇ 0.42" OLED (72x40)
// ==========================================
void updateOLED() {
    u8g2.clearBuffer();

    // Верхній рядок: Статус зв'язку (IP або AP)
    u8g2.setFont(u8g2_font_4x6_tr);
    if (isAPMode) {
        u8g2.drawStr(0, 6, "AP: 192.168.4.1");
    } else if (WiFi.status() == WL_CONNECTED) {
        String ipStr = WiFi.localIP().toString();
        u8g2.drawStr(0, 6, ipStr.c_str());
    } else {
        u8g2.drawStr(0, 6, "Wi-Fi: Disconnect");
    }

    // Розділова лінія
    u8g2.drawHLine(0, 8, 72);

    if (!sensorReadSuccess) {
        u8g2.setFont(u8g2_font_5x8_tr);
        u8g2.drawStr(4, 25, "No Sensor");
        u8g2.drawStr(4, 37, "Check I2C");
        u8g2.sendBuffer();
        return;
    }

    // Середній рядок: Температура великим шрифтом
    u8g2.setFont(u8g2_font_logisoso16_tf);
    char tempBuf[12];
    snprintf(tempBuf, sizeof(tempBuf), "%.1f\xb0", currentTemp);
    u8g2.drawStr(2, 27, tempBuf);

#if DEMO_SIMULATION_MODE
    // Маленька позначка "SIM" праворуч від температури, щоб видно було режим
    u8g2.setFont(u8g2_font_4x6_tr);
    u8g2.drawStr(56, 18, "SIM");
#endif

    // Нижній рядок: Вологість або Тиск (чергуються кожні 2 секунди)
    u8g2.setFont(u8g2_font_5x8_tr);
    char extraBuf[18];
    if (detectedSensor == SENSOR_BME280) {
        if (!oledPage) {
            snprintf(extraBuf, sizeof(extraBuf), "H: %.0f%%", currentHumidity);
        } else {
            snprintf(extraBuf, sizeof(extraBuf), "P:%.0f mm", currentPressureMmHg);
        }
    } else {
        snprintf(extraBuf, sizeof(extraBuf), "P:%.0f mm", currentPressureMmHg);
    }
    u8g2.drawStr(2, 38, extraBuf);

    u8g2.sendBuffer();
}

// ==========================================
// ПЕРЕДАЧА ДАНИХ НА "СВІТОВИЙ ГОДИННИК" (PUSH)
// ==========================================
void pushDataToWorldClock() {
    if (worldClockURL.length() == 0 || WiFi.status() != WL_CONNECTED || !sensorReadSuccess) {
        return;
    }

    HTTPClient http;
    http.setTimeout(2000);
    http.begin(worldClockURL);
    http.addHeader("Content-Type", "application/json");

    JsonDocument doc;
    doc["sensor"] = (detectedSensor == SENSOR_BME280) ? "BME280" : "BMP280";
#if DEMO_SIMULATION_MODE
    doc["simulated"] = true;
#endif
    doc["temperature"] = round(currentTemp * 10.0) / 10.0;
    if (detectedSensor == SENSOR_BME280) {
        doc["humidity"] = round(currentHumidity * 10.0) / 10.0;
    }
    doc["pressure_hpa"] = round(currentPressureHPa * 10.0) / 10.0;
    doc["pressure_mmhg"] = round(currentPressureMmHg * 10.0) / 10.0;
    doc["rssi"] = WiFi.RSSI();

    String requestBody;
    serializeJson(doc, requestBody);

    int httpCode = http.POST(requestBody);
    if (httpCode > 0) {
        Serial.printf("[PUSH] Дані передано на Світовий годинник: HTTP %d\n", httpCode);
    } else {
        Serial.printf("[PUSH] Помилка надсилання: %s\n", http.errorToString(httpCode).c_str());
    }
    http.end();
}

// ==========================================
// ОБРОБНИКИ ВЕБ-СЕРВЕРА
// ==========================================
void handleRoot() {
    String html = R"rawliteral(<!DOCTYPE html>
<html lang="uk">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>ESP32 Термометр</title>
    <style>
        :root {
            --bg: #12161f;
            --card: #1c2230;
            --text: #e6edf3;
            --accent: #38bdf8;
            --border: #30363d;
            --btn: #0284c7;
        }
        body {
            font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
            background: var(--bg);
            color: var(--text);
            margin: 0;
            padding: 20px;
            display: flex;
            justify-content: center;
        }
        .container {
            width: 100%;
            max-width: 480px;
        }
        .header {
            text-align: center;
            margin-bottom: 20px;
        }
        .header h1 {
            margin: 0;
            font-size: 1.6rem;
            color: var(--accent);
        }
        .badge {
            display: inline-block;
            background: #238636;
            font-size: 0.75rem;
            padding: 4px 10px;
            border-radius: 12px;
            margin-top: 6px;
            font-weight: 600;
        }
        .card {
            background: var(--card);
            border: 1px solid var(--border);
            border-radius: 12px;
            padding: 18px;
            margin-bottom: 16px;
            box-shadow: 0 4px 12px rgba(0,0,0,0.3);
        }
        .grid {
            display: grid;
            grid-template-columns: 1fr 1fr;
            gap: 12px;
        }
        .val-box {
            text-align: center;
            padding: 14px;
            background: #161b26;
            border-radius: 8px;
            border: 1px solid #232a3b;
        }
        .val-num {
            font-size: 1.9rem;
            font-weight: bold;
            color: #38bdf8;
        }
        .val-label {
            font-size: 0.8rem;
            color: #8b949e;
            margin-top: 4px;
        }
        .notice {
            background: rgba(217, 119, 6, 0.15);
            border: 1px solid #d97706;
            color: #fbbf24;
            padding: 10px;
            border-radius: 8px;
            font-size: 0.85rem;
            margin-bottom: 14px;
            text-align: center;
        }
        label {
            display: block;
            margin-top: 10px;
            font-size: 0.85rem;
            color: #8b949e;
        }
        input[type="text"], input[type="password"], input[type="number"] {
            width: 100%;
            padding: 10px;
            margin-top: 4px;
            border-radius: 6px;
            background: #0d1117;
            border: 1px solid var(--border);
            color: #fff;
            box-sizing: border-box;
            font-size: 0.95rem;
        }
        button {
            margin-top: 16px;
            width: 100%;
            padding: 12px;
            background: var(--btn);
            color: #fff;
            border: none;
            border-radius: 6px;
            font-weight: bold;
            font-size: 1rem;
            cursor: pointer;
            transition: background 0.2s;
        }
        button:hover { background: #0369a1; }
        .footer {
            font-size: 0.75rem;
            text-align: center;
            color: #8b949e;
            margin-top: 10px;
        }
    </style>
</head>
<body>
<div class="container">
    <div class="header">
        <h1>Зовнішній Термометр</h1>
        <span class="badge" id="sensorBadge">Ініціалізація...</span>
    </div>

    {{SIMULATION_NOTICE}}

    <div class="card">
        <div class="grid">
            <div class="val-box" style="grid-column: span 2;">
                <div class="val-num" id="temp">-- °C</div>
                <div class="val-label">Температура повітря</div>
            </div>
            <div class="val-box" id="humBox">
                <div class="val-num" id="hum">-- %</div>
                <div class="val-label">Відносна вологість</div>
            </div>
            <div class="val-box" id="pressBox">
                <div class="val-num" id="press">-- мм</div>
                <div class="val-label">Атмосферний тиск</div>
            </div>
        </div>
    </div>

    <div class="card">
        <h3 style="margin-top:0;">Налаштування Wi-Fi та зв'язку</h3>
        <form action="/save" method="POST">
            <label>Назва Wi-Fi мережі (SSID):</label>
            <input type="text" name="ssid" value="{{SSID}}" required placeholder="Наприклад: MyHomeWiFi">

            <label>Пароль Wi-Fi:</label>
            <input type="password" name="pass" value="{{PASS}}" placeholder="Введіть пароль від вашого Wi-Fi">

            <label>URL Світового годинника (Push-режим):</label>
            <input type="text" name="clock_url" value="{{CLOCK_URL}}" placeholder="http://192.168.1.150/api/weather">

            <label>Період оновлення (секунди):</label>
            <input type="number" name="interval" value="{{INTERVAL}}" min="5" max="3600">

            <h3 style="margin:22px 0 6px;">Корекція показників датчика</h3>
            <p style="font-size:0.8rem;color:#8b949e;margin-top:0;">
                Введіть поправку, яка додається до виміряного значення. Для зменшення показника використовуйте від'ємне число.
            </p>
            <label>Температура (°C):</label>
            <input type="number" name="temp_corr" value="{{TEMP_CORR}}" step="0.1" min="-50" max="50">
            <label>Вологість (%):</label>
            <input type="number" name="hum_corr" value="{{HUM_CORR}}" step="0.1" min="-100" max="100">
            <label>Тиск (гПа):</label>
            <input type="number" name="press_corr" value="{{PRESS_CORR}}" step="0.1" min="-200" max="200">

            <button type="submit">Зберегти налаштування</button>
        </form>
    </div>

    <div class="footer">
        IP: <span id="localIp">)rawliteral" + (isAPMode ? "192.168.4.1 (Точка доступу)" : WiFi.localIP().toString()) + R"rawliteral(</span> | RSSI: <span id="wifiRssi">)rawliteral" + String(WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0) + R"rawliteral( dBm</span>
    </div>
</div>

<script>
    async function refreshData() {
        try {
            const res = await fetch('/api/data');
            const data = await res.json();
            
            document.getElementById('temp').innerText = (data.temperature !== null ? data.temperature.toFixed(1) : '--') + ' °C';
            
            const badge = document.getElementById('sensorBadge');
            if (data.simulated) {
                badge.innerText = 'BME280 (Симуляція / Тест)';
                badge.style.background = '#d97706';
            } else {
                badge.innerText = data.sensor;
                badge.style.background = '#238636';
            }
            
            if (data.sensor === 'BME280') {
                document.getElementById('humBox').style.display = 'block';
                document.getElementById('hum').innerText = (data.humidity !== null ? data.humidity.toFixed(1) : '--') + ' %';
                document.getElementById('pressBox').style.gridColumn = 'span 1';
            } else {
                document.getElementById('humBox').style.display = 'none';
                document.getElementById('pressBox').style.gridColumn = 'span 2';
            }
            document.getElementById('press').innerText = (data.pressure_mmhg !== null ? data.pressure_mmhg.toFixed(0) : '--') + ' мм';
            
            const rssiEl = document.getElementById('wifiRssi');
            if (rssiEl && data.rssi !== undefined) {
                rssiEl.innerText = data.rssi + ' dBm';
            }
        } catch (e) {
            console.error('Помилка оновлення даних:', e);
        }
    }
    setInterval(refreshData, 2000);
    refreshData();
</script>
</body>
</html>)rawliteral";

#if DEMO_SIMULATION_MODE
    html.replace("{{SIMULATION_NOTICE}}", "<div class=\"notice\"><strong>Тестовий режим:</strong> дані генеруються автоматично для тестування мережі та веб-панелі (BME280 не потрібен).</div>");
#else
    html.replace("{{SIMULATION_NOTICE}}", "");
#endif

    html.replace("{{SSID}}", htmlEscape(wifiSSID));
    html.replace("{{PASS}}", htmlEscape(wifiPassword));
    html.replace("{{CLOCK_URL}}", htmlEscape(worldClockURL));
    html.replace("{{INTERVAL}}", String(pushIntervalSec));
    html.replace("{{TEMP_CORR}}", String(temperatureCorrection, 1));
    html.replace("{{HUM_CORR}}", String(humidityCorrection, 1));
    html.replace("{{PRESS_CORR}}", String(pressureCorrection, 1));

    server.send(200, "text/html", html);
}

// REST API для зовнішніх систем / "Світового годинника" (Pull-режим)
void handleApiData() {
    JsonDocument doc;
#if DEMO_SIMULATION_MODE
    doc["sensor"] = "BME280";
    doc["simulated"] = true;
#else
    doc["sensor"] = (detectedSensor == SENSOR_BME280) ? "BME280" : (detectedSensor == SENSOR_BMP280 ? "BMP280" : "NONE");
    doc["simulated"] = false;
#endif
    
    if (sensorReadSuccess) {
        doc["temperature"] = round(currentTemp * 10.0) / 10.0;
        doc["humidity"] = round(currentHumidity * 10.0) / 10.0;
        doc["pressure_hpa"] = round(currentPressureHPa * 10.0) / 10.0;
        doc["pressure_mmhg"] = round(currentPressureMmHg * 10.0) / 10.0;
    } else {
        doc["temperature"] = nullptr;
        doc["humidity"] = nullptr;
        doc["pressure_hpa"] = nullptr;
        doc["pressure_mmhg"] = nullptr;
    }

    doc["rssi"] = (WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : 0;
    doc["uptime"] = millis() / 1000;

    String jsonResponse;
    serializeJson(doc, jsonResponse);

    server.sendHeader("Access-Control-Allow-Origin", "*");
    server.send(200, "application/json", jsonResponse);
}

void handleSave() {
    prefs.begin("thermo", false);
    if (server.hasArg("ssid")) {
        wifiSSID = server.arg("ssid");
        prefs.putString("ssid", wifiSSID);
    }
    if (server.hasArg("pass")) {
        wifiPassword = server.arg("pass");
        prefs.putString("pass", wifiPassword);
    }
    if (server.hasArg("clock_url")) {
        worldClockURL = server.arg("clock_url");
        prefs.putString("clock_url", worldClockURL);
    }
    if (server.hasArg("interval")) {
        pushIntervalSec = server.arg("interval").toInt();
        if (pushIntervalSec < 5) pushIntervalSec = 5;
        prefs.putInt("interval", pushIntervalSec);
    }
    if (server.hasArg("temp_corr")) {
        temperatureCorrection = server.arg("temp_corr").toFloat();
        temperatureCorrection = constrain(temperatureCorrection, -50.0f, 50.0f);
        prefs.putFloat("temp_corr", temperatureCorrection);
    }
    if (server.hasArg("hum_corr")) {
        humidityCorrection = server.arg("hum_corr").toFloat();
        humidityCorrection = constrain(humidityCorrection, -100.0f, 100.0f);
        prefs.putFloat("hum_corr", humidityCorrection);
    }
    if (server.hasArg("press_corr")) {
        pressureCorrection = server.arg("press_corr").toFloat();
        pressureCorrection = constrain(pressureCorrection, -200.0f, 200.0f);
        prefs.putFloat("press_corr", pressureCorrection);
    }
    prefs.end();

    String response = "<html><head><meta charset='UTF-8'><meta http-equiv='refresh' content='5;url=/'></head>"
                      "<body style='background:#12161f;color:#fff;text-align:center;padding-top:50px;font-family:sans-serif;'>"
                      "<h2>Налаштування збережено!</h2><p>ESP32 перезавантажується для застосування змін...</p>"
                      "</body></html>";
    server.send(200, "text/html", response);
    delay(1000);
    ESP.restart();
}

// ==========================================
// НАЛАШТУВАННЯ WI-FI
// ==========================================
void setupWiFi() {
    prefs.begin("thermo", true);
    wifiSSID = prefs.getString("ssid", "");
    wifiPassword = prefs.getString("pass", "");
    worldClockURL = prefs.getString("clock_url", "");
    pushIntervalSec = prefs.getInt("interval", 30);
    temperatureCorrection = prefs.getFloat("temp_corr", 0.0f);
    humidityCorrection = prefs.getFloat("hum_corr", 0.0f);
    pressureCorrection = prefs.getFloat("press_corr", 0.0f);
    prefs.end();

    WiFi.setAutoReconnect(true);
    WiFi.persistent(true);

    if (wifiSSID.length() > 0) {
        Serial.printf("Підключення до Wi-Fi: %s\n", wifiSSID.c_str());
        WiFi.mode(WIFI_STA);
        WiFi.begin(wifiSSID.c_str(), wifiPassword.c_str());

        // Очікуємо підключення до 15 секунд (30 * 500мс)
        int attempts = 0;
        while (WiFi.status() != WL_CONNECTED && attempts < 30) {
            delay(500);
            Serial.print(".");
            attempts++;
        }
        Serial.println();
    }

    if (WiFi.status() == WL_CONNECTED) {
        isAPMode = false;
        Serial.print("Wi-Fi підключено успішно! Локальний IP: ");
        Serial.println(WiFi.localIP());

        // Запуск mDNS: http://esp-thermometer.local
        if (MDNS.begin("esp-thermometer")) {
            Serial.println("mDNS працює: доступ за адресою http://esp-thermometer.local");
        }
    } else {
        // Якщо не вдалося підключитися або налаштування порожні — запускаємо точку доступу
        isAPMode = true;
        Serial.println("УВАГА: Запуск режиму Точки Доступу (AP)...");
        WiFi.mode(WIFI_AP);
        WiFi.softAP("ESP32-Thermometer-AP", "12345678");
        Serial.print("Точка доступу створена. Підключіться до Wi-Fi 'ESP32-Thermometer-AP' (пароль 12345678) та відкрийте: http://");
        Serial.println(WiFi.softAPIP());
    }
}

// ==========================================
// SETUP & LOOP
// ==========================================
void setup() {
    Serial.begin(115200);
    delay(500);
    Serial.println("\n--- Запуск ESP32-C3 Зовнішній Термометр ---");

    // Ініціалізація I2C з таймаутом, щоб не блокуватись у разі відсутності фізичних пристроїв
    Wire.begin(I2C_SDA, I2C_SCL);
    Wire.setTimeOut(20);

    // Ініціалізація OLED 0.42"
    u8g2.begin();
    u8g2.clearBuffer();
    u8g2.setFont(u8g2_font_5x8_tr);
    u8g2.drawStr(2, 16, "Thermometer");
#if DEMO_SIMULATION_MODE
    u8g2.drawStr(2, 30, "TEST / DEMO");
#else
    u8g2.drawStr(2, 30, "Booting...");
#endif
    u8g2.sendBuffer();

    // Автовизначення сенсора або активація тестового генератора
    detectAndInitSensor();

    // Первинна генерація / зчитування даних
    updateSensorData();

    // Підключення до Wi-Fi
    setupWiFi();

    // Маршрути Веб-сервера
    server.on("/", HTTP_GET, handleRoot);
    server.on("/api/data", HTTP_GET, handleApiData);
    server.on("/save", HTTP_POST, handleSave);
    server.begin();
    Serial.println("HTTP WebServer запущено.");

    updateOLED();
}

void loop() {
    server.handleClient();

    unsigned long currentMillis = millis();

    // 1. Оновлення даних (щосекунди)
#if DEMO_SIMULATION_MODE
    if (currentMillis - lastSensorReadTime >= 1000) {
        lastSensorReadTime = currentMillis;
        updateSensorData();
    }
#else
    if (detectedSensor == SENSOR_NONE) {
        if (currentMillis - lastSensorReadTime >= 5000) {
            lastSensorReadTime = currentMillis;
            detectAndInitSensor();
            if (detectedSensor != SENSOR_NONE) {
                updateSensorData();
                updateOLED();
            }
        }
    } else if (currentMillis - lastSensorReadTime >= 1000) {
        lastSensorReadTime = currentMillis;
        updateSensorData();
    }
#endif

    // Періодичний вивід у Serial Monitor (кожні 3 секунди) для зручного контролю через кабель
    if (currentMillis - lastSerialLogTime >= 3000) {
        lastSerialLogTime = currentMillis;
        Serial.printf("[ТЕСТ ДАНІ] T: %.1f °C | H: %.1f %% | P: %.1f mmHg (%.1f hPa) | WiFi: %s\n",
                      currentTemp, currentHumidity, currentPressureMmHg, currentPressureHPa,
                      isAPMode ? "AP (192.168.4.1)" : (WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString().c_str() : "Disconnect"));
    }

    // 2. Оновлення дисплея 0.42" OLED (чергування H/P кожні 2 секунди)
    if (currentMillis - oledFlipTime >= 2000) {
        oledFlipTime = currentMillis;
        oledPage = !oledPage;
        updateOLED();
    }

    // 3. Відправка даних на "Світовий годинник" (Push-режим)
    if (!isAPMode && (currentMillis - lastPushTime >= (unsigned long)pushIntervalSec * 1000)) {
        lastPushTime = currentMillis;
        pushDataToWorldClock();
    }
}
