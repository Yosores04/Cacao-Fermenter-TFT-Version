#include <TFT_eSPI.h>
#include <SPI.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <Wire.h>
#include <RTClib.h>
#include <SD.h>

// ============================================================
// CONFIGURATION - Change these settings as needed
// ============================================================

// Motor rotation schedule: 1, 2, or 3 times per day
// 1 = 7:00am
// 2 = 7:00am & 7:00pm
// 3 = 7:00am, 3:00pm, 11:00pm
#define MOTOR_SCHEDULE 3

// Temperature thresholds (Two ranges)
// Range 1: 40.0 - 42.5°C
// Range 2: 42.6 - 45.0°C
#define TEMP_MIN_1 40.0 // Lower bound range 1
#define TEMP_MAX_1 42.5 // Upper bound range 1
#define TEMP_MIN_2 42.6 // Lower bound range 2
#define TEMP_MAX_2 45.0 // Upper bound range 2

// pH threshold
#define PH_THRESHOLD 4.0 // Activate heating control when pH <= this

// Motor run time in seconds
#define MOTOR_RUN_TIME 10

// Logging interval in minutes
#define LOG_INTERVAL 5

// Relay pins
#define MOTOR_RELAY_PIN 25
#define HEATER_RELAY_PIN 26

// Relay type: true = active LOW (most common), false = active HIGH
#define RELAY_ACTIVE_LOW true

// ============================================================
// PIN DEFINITIONS - 3 FERMENTERS
// ============================================================
// Temperature sensors (DS18B20) - each on separate pin
#define TEMP_PIN_1 27
#define TEMP_PIN_2 14
#define TEMP_PIN_3 13

// pH sensors (analog)
#define PH_PIN_1 34
#define PH_PIN_2 35
#define PH_PIN_3 32

// SD Card CS (on TFT module)
#define SD_CS 5

// pH calibration - adjust after proper calibration
float ph1_voltage_at_7 = 1.65;
float ph2_voltage_at_7 = 1.65;
float ph3_voltage_at_7 = 1.65;

// ============================================================
// OBJECTS
// ============================================================
OneWire oneWire1(TEMP_PIN_1);
OneWire oneWire2(TEMP_PIN_2);
OneWire oneWire3(TEMP_PIN_3);
DallasTemperature tempSensor1(&oneWire1);
DallasTemperature tempSensor2(&oneWire2);
DallasTemperature tempSensor3(&oneWire3);
TFT_eSPI tft = TFT_eSPI();
RTC_DS3231 rtc;

// ============================================================
// STATE VARIABLES
// ============================================================
bool heaterOn = false;
bool motorOn = false;
int lastMotorHour = -1;
int lastLogMinute = -1;
bool sdCardOk = false;

// Current readings
float temps[3] = {0, 0, 0};
float pHs[3] = {0, 0, 0};

// pH timing - refresh every 5-10 minutes
unsigned long lastPHUpdateTime = 0;
unsigned long nextPHInterval = 0;

// Motor schedule hours based on MOTOR_SCHEDULE
#if MOTOR_SCHEDULE == 1
const int motorHours[] = {7};
const int numMotorTimes = 1;
#elif MOTOR_SCHEDULE == 2
const int motorHours[] = {7, 19}; // 7am, 7pm
const int numMotorTimes = 2;
#elif MOTOR_SCHEDULE == 3
const int motorHours[] = {7, 15, 23}; // 7am, 3pm, 11pm
const int numMotorTimes = 3;
#else
#error "MOTOR_SCHEDULE must be 1, 2, or 3"
#endif

// ============================================================
// DISPLAY COLORS
// ============================================================
#define COLOR_BG 0x0000
#define COLOR_TEXT 0xFFFF
#define COLOR_LABEL 0x7BEF
#define COLOR_TEMP 0xFD20
#define COLOR_PH 0x07FF
#define COLOR_PANEL 0x18E3
#define COLOR_HEAT_ON 0xF800
#define COLOR_MOTOR_ON 0x07E0

// ============================================================
// RELAY CONTROL
// ============================================================
void relayOn(int pin)
{
    digitalWrite(pin, RELAY_ACTIVE_LOW ? LOW : HIGH);
}

void relayOff(int pin)
{
    digitalWrite(pin, RELAY_ACTIVE_LOW ? HIGH : LOW);
}

// ============================================================
// DISPLAY FUNCTIONS
// ============================================================
void drawHeader(DateTime now)
{
    tft.setTextColor(COLOR_TEXT);
    tft.setTextSize(1);
    tft.setTextDatum(TL_DATUM);
    tft.drawString("FERMENTER CONTROL", 5, 5);

    // Time
    char timeStr[10];
    sprintf(timeStr, "%02d:%02d:%02d", now.hour(), now.minute(), now.second());
    tft.setTextDatum(MR_DATUM);
    tft.drawString(timeStr, 230, 12);

    // Date
    char dateStr[12];
    sprintf(dateStr, "%02d/%02d/%04d", now.day(), now.month(), now.year());
    tft.drawString(dateStr, 230, 26);
}

void drawFermenterPanel(int idx, float temp, float ph, int yPos)
{
    // Panel background
    tft.fillRoundRect(5, yPos, 230, 55, 6, COLOR_PANEL);

    // Fermenter label
    tft.setTextColor(COLOR_LABEL);
    tft.setTextSize(1);
    tft.setTextDatum(TL_DATUM);
    char label[15];
    sprintf(label, "FERMENTER %d", idx + 1);
    tft.drawString(label, 10, yPos + 5);

    // Temperature
    tft.fillCircle(25, yPos + 35, 12, COLOR_TEMP);
    tft.setTextColor(COLOR_BG);
    tft.setTextSize(1);
    tft.setTextDatum(MC_DATUM);
    tft.drawString("T", 25, yPos + 35);

    tft.setTextColor(COLOR_TEXT);
    tft.setTextSize(2);
    tft.setTextDatum(TL_DATUM);
    tft.setCursor(42, yPos + 28);
    if (temp == DEVICE_DISCONNECTED_C || temp < -100)
    {
        tft.setTextColor(COLOR_HEAT_ON);
        tft.print("ERR");
    }
    else
    {
        tft.printf("%.1fC", temp);
    }

    // pH
    tft.fillCircle(135, yPos + 35, 12, COLOR_PH);
    tft.setTextColor(COLOR_BG);
    tft.setTextSize(1);
    tft.setTextDatum(MC_DATUM);
    tft.drawString("pH", 135, yPos + 35);

    tft.setTextColor(COLOR_TEXT);
    tft.setTextSize(2);
    tft.setTextDatum(TL_DATUM);
    tft.setCursor(152, yPos + 28);
    if (ph < 0)
    {
        tft.print("N/A");
    }
    else
    {
        tft.printf("%.1f", ph);
    }
}

void drawStatusPanel(bool heater, bool motor)
{
    tft.fillRoundRect(5, 220, 230, 55, 6, COLOR_PANEL);

    tft.setTextColor(COLOR_LABEL);
    tft.setTextSize(1);
    tft.setTextDatum(TL_DATUM);
    tft.drawString("CONTROL STATUS", 10, 225);

    // Heater status
    tft.setCursor(10, 240);
    tft.setTextColor(COLOR_TEXT);
    tft.print("Heater: ");
    if (heater)
    {
        tft.setTextColor(COLOR_HEAT_ON);
        tft.print("ON");
        tft.fillCircle(80, 243, 5, COLOR_HEAT_ON);
    }
    else
    {
        tft.setTextColor(COLOR_LABEL);
        tft.print("OFF");
        tft.drawCircle(80, 243, 5, COLOR_LABEL);
    }

    // Motor status
    tft.setCursor(100, 240);
    tft.setTextColor(COLOR_TEXT);
    tft.print("Motor: ");
    if (motor)
    {
        tft.setTextColor(COLOR_MOTOR_ON);
        tft.print("ON");
        tft.fillCircle(165, 243, 5, COLOR_MOTOR_ON);
    }
    else
    {
        tft.setTextColor(COLOR_LABEL);
        tft.print("OFF");
        tft.drawCircle(165, 243, 5, COLOR_LABEL);
    }

    // SD card status
    tft.setCursor(10, 258);
    tft.setTextColor(COLOR_TEXT);
    tft.print("SD: ");
    if (sdCardOk)
    {
        tft.setTextColor(COLOR_MOTOR_ON);
        tft.print("OK");
    }
    else
    {
        tft.setTextColor(COLOR_HEAT_ON);
        tft.print("ERROR");
    }

    // Schedule info
    tft.setTextColor(COLOR_LABEL);
    tft.setCursor(100, 258);
    tft.printf("Schedule: %dx/day", MOTOR_SCHEDULE);
}

void drawMainScreen(DateTime now)
{
    tft.fillScreen(COLOR_BG);
    drawHeader(now);

    // Draw 3 fermenter panels
    drawFermenterPanel(0, temps[0], pHs[0], 40);
    drawFermenterPanel(1, temps[1], pHs[1], 100);
    drawFermenterPanel(2, temps[2], pHs[2], 160);

    drawStatusPanel(heaterOn, motorOn);
}

// ============================================================
// pH READING FUNCTIONS
// ============================================================
float readPHVoltage(int pin)
{
    const int samples = 20;
    int readings[samples];

    for (int i = 0; i < samples; i++)
    {
        readings[i] = analogRead(pin);
        delay(10);
    }

    // Bubble sort for median
    for (int i = 0; i < samples - 1; i++)
    {
        for (int j = 0; j < samples - i - 1; j++)
        {
            if (readings[j] > readings[j + 1])
            {
                int temp = readings[j];
                readings[j] = readings[j + 1];
                readings[j + 1] = temp;
            }
        }
    }

    // Take median of middle 10 samples
    long sum = 0;
    for (int i = 5; i < 15; i++)
    {
        sum += readings[i];
    }
    float avgReading = sum / 10.0;

    return avgReading * (3.3 / 4095.0);
}

float readPH(int pin, float voltage_at_7)
{
    float voltage = readPHVoltage(pin);
    float ph = 7.0 + ((voltage_at_7 - voltage) / 0.18);
    return constrain(ph, 0, 14);
}

// ============================================================
// SENSOR READING
// ============================================================
void readAllSensors()
{
    // Read temperatures
    tempSensor1.requestTemperatures();
    tempSensor2.requestTemperatures();
    tempSensor3.requestTemperatures();

    temps[0] = tempSensor1.getTempCByIndex(0);
    temps[1] = tempSensor2.getTempCByIndex(0);
    temps[2] = tempSensor3.getTempCByIndex(0);

    // Debug output for temperature sensors
    Serial.print("Temps: ");
    for (int i = 0; i < 3; i++)
    {
        if (temps[i] == DEVICE_DISCONNECTED_C)
        {
            Serial.printf("F%d=ERR ", i + 1);
        }
        else
        {
            Serial.printf("F%d=%.1fC ", i + 1, temps[i]);
        }
    }
    Serial.println();

    // Read pH sensors only every 5-10 minutes (randomized)
    unsigned long currentTime = millis();
    if (currentTime - lastPHUpdateTime >= nextPHInterval)
    {
        pHs[0] = readPH(PH_PIN_1, ph1_voltage_at_7);
        pHs[1] = readPH(PH_PIN_2, ph2_voltage_at_7);
        pHs[2] = readPH(PH_PIN_3, ph3_voltage_at_7);

        lastPHUpdateTime = currentTime;
        nextPHInterval = random(300000, 600001);
    }
}

// ============================================================
// MOTOR FUNCTIONS
// ============================================================
bool isMotorTime(int currentHour)
{
    for (int i = 0; i < numMotorTimes; i++)
    {
        if (motorHours[i] == currentHour)
        {
            return true;
        }
    }
    return false;
}

void runMotor()
{
    Serial.println("Running motor...");
    motorOn = true;
    relayOn(MOTOR_RELAY_PIN);

    for (int i = 0; i < MOTOR_RUN_TIME; i++)
    {
        delay(1000);
        Serial.printf("Motor running: %d/%d seconds\n", i + 1, MOTOR_RUN_TIME);
    }

    relayOff(MOTOR_RELAY_PIN);
    motorOn = false;
    Serial.println("Motor stopped.");
}

// ============================================================
// HEATER CONTROL - Two temperature ranges
// ============================================================
void controlHeater()
{
    // Check if ANY fermenter meets heating criteria
    bool shouldHeat = false;

    for (int i = 0; i < 3; i++)
    {
        // Skip disconnected sensors
        if (temps[i] == DEVICE_DISCONNECTED_C || temps[i] < -100)
            continue;

        // Check if pH is <= threshold (fermentation active)
        if (pHs[i] <= PH_THRESHOLD)
        {
            // Two temperature ranges:
            // Range 1: Heat if temp < 40°C (below minimum)
            // Range 2: Heat if temp is between 42.5-42.6°C (transition) or below 40°C

            if (temps[i] < TEMP_MIN_1)
            {
                // Below minimum - need to heat
                shouldHeat = true;
                break;
            }
        }
    }

    // Turn OFF if any fermenter reaches max temp
    for (int i = 0; i < 3; i++)
    {
        if (temps[i] != DEVICE_DISCONNECTED_C && temps[i] >= TEMP_MAX_2)
        {
            shouldHeat = false;
            break;
        }
    }

    if (shouldHeat && !heaterOn)
    {
        relayOn(HEATER_RELAY_PIN);
        heaterOn = true;
        Serial.println("Heater ON");
    }
    else if (!shouldHeat && heaterOn)
    {
        relayOff(HEATER_RELAY_PIN);
        heaterOn = false;
        Serial.println("Heater OFF");
    }
}

// ============================================================
// SD CARD LOGGING
// ============================================================
void logDataToSD(DateTime now)
{
    if (!sdCardOk)
        return;

    File logFile = SD.open("/ferment.csv", FILE_APPEND);
    if (!logFile)
    {
        Serial.println("Failed to open log file!");
        return;
    }

    char logLine[100];
    sprintf(logLine, "%02d:%02d,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%d,%d",
            now.hour(), now.minute(),
            temps[0], temps[1], temps[2],
            pHs[0], pHs[1], pHs[2],
            heaterOn ? 1 : 0, motorOn ? 1 : 0);

    logFile.println(logLine);
    logFile.close();
    Serial.printf("Logged: %s\n", logLine);
}

void initSDCard()
{
    // Reset SD card state first
    SD.end();
    delay(100);

    // Try multiple times with increasing delays
    for (int i = 0; i < 5; i++)
    {
        Serial.printf("SD init attempt %d...\n", i + 1);
        if (SD.begin(SD_CS, SPI, 4000000))
        {
            sdCardOk = true;
            Serial.println("SD Card mounted successfully");
            break;
        }
        SD.end();
        delay(200 * (i + 1)); // Increasing delay each retry
    }

    if (!sdCardOk)
    {
        Serial.println("SD Card init failed after 5 attempts!");
        return;
    }

    if (!SD.exists("/ferment.csv"))
    {
        File logFile = SD.open("/ferment.csv", FILE_WRITE);
        if (logFile)
        {
            logFile.println("Time,T1,T2,T3,pH1,pH2,pH3,Heater,Motor");
            logFile.close();
        }
    }
}

// ============================================================
// SETUP
// ============================================================
void setup()
{
    Serial.begin(115200);
    delay(1000);
    Serial.println("\n=== Fermenter Control System v2 ===");
    Serial.printf("Motor Schedule: %d times/day\n", MOTOR_SCHEDULE);
    Serial.printf("Temp Range 1: %.1f - %.1f C\n", TEMP_MIN_1, TEMP_MAX_1);
    Serial.printf("Temp Range 2: %.1f - %.1f C\n", TEMP_MIN_2, TEMP_MAX_2);

    randomSeed(analogRead(0) + millis());
    lastPHUpdateTime = 0;
    nextPHInterval = 0;

    // Initialize relay pins
    pinMode(MOTOR_RELAY_PIN, OUTPUT);
    pinMode(HEATER_RELAY_PIN, OUTPUT);
    relayOff(MOTOR_RELAY_PIN);
    relayOff(HEATER_RELAY_PIN);

    // Initialize I2C for RTC
    Wire.begin(21, 22);

    // Initialize RTC
    if (rtc.begin())
    {
        if (rtc.lostPower())
        {
            rtc.adjust(DateTime(F(__DATE__), F(__TIME__)));
        }
        Serial.println("RTC OK");
    }
    else
    {
        Serial.println("RTC FAILED");
    }

    // Initialize temperature sensors
    tempSensor1.begin();
    tempSensor2.begin();
    tempSensor3.begin();
    delay(500);

    Serial.println("\n=== Temperature Sensor Check ===");
    Serial.printf("Sensor 1 (GPIO %d): %s\n", TEMP_PIN_1,
                  tempSensor1.getDeviceCount() > 0 ? "FOUND" : "NOT FOUND");
    Serial.printf("Sensor 2 (GPIO %d): %s\n", TEMP_PIN_2,
                  tempSensor2.getDeviceCount() > 0 ? "FOUND" : "NOT FOUND");
    Serial.printf("Sensor 3 (GPIO %d): %s\n", TEMP_PIN_3,
                  tempSensor3.getDeviceCount() > 0 ? "FOUND" : "NOT FOUND");

    // Initialize SPI and SD card
    SPI.begin(18, 19, 23, SD_CS);
    initSDCard();
    Serial.printf("SD Card: %s\n", sdCardOk ? "OK" : "FAILED");

    // Initialize display
    tft.init();
    tft.setRotation(0);
    tft.fillScreen(COLOR_BG);

    Serial.println("=================================\n");
}

// ============================================================
// MAIN LOOP
// ============================================================
void loop()
{
    DateTime now = rtc.now();
    bool rtcOk = (now.year() > 2020);

    readAllSensors();
    controlHeater();

    // Debug: Print RTC time and pH sensor values
    Serial.printf("RTC: %04d-%02d-%02d %02d:%02d:%02d ",
                now.year(), now.month(), now.day(), now.hour(), now.minute(), now.second());
    Serial.printf("pH1: %.2f  pH2: %.2f  pH3: %.2f\n", pHs[0], pHs[1], pHs[2]);

    if (rtcOk)
    {
        int currentHour = now.hour();
        int currentMinute = now.minute();

        // Run motor at scheduled times
        if (isMotorTime(currentHour) && currentMinute == 0 && lastMotorHour != currentHour)
        {
            lastMotorHour = currentHour;
            runMotor();
        }
        if (currentMinute > 0)
            lastMotorHour = -1;

        // Log data every LOG_INTERVAL minutes
        if (currentMinute % LOG_INTERVAL == 0 && lastLogMinute != currentMinute)
        {
            lastLogMinute = currentMinute;
            logDataToSD(now);
        }
        if (currentMinute % LOG_INTERVAL != 0)
            lastLogMinute = -1;
    }

    drawMainScreen(now);
    delay(1000);
}

