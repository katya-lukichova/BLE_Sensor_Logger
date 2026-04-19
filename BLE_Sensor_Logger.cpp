#include <Arduino.h>             // Core Arduino library
#include <Wire.h>                // Library for I2C
#include <Adafruit_BMP280.h>     // Library for BMP280
#include <OneWire.h>             // Library for 1-Wire
#include <DallasTemperature.h>   // Library for DS18B20
#include "SPIFFS.h"              // Library for SPIFFS file system
#include <BLEDevice.h>           // Library for BLE device
#include <BLEServer.h>           // Library for BLE server
#include <BLEUtils.h>            // Library for BLE utilities
#include <BLE2902.h>             // Library for BLE descriptor

#define ONE_WIRE_BUS 15          // DS18B20 data pin
#define LDR_PIN 32               // Photoresistor ADC pin
#define SDA_PIN 21               // BMP280 SDA pin
#define SCL_PIN 22               // BMP280 SCL pin

#define SERVICE_UUID     "12345678-1234-1234-1234-1234567890ab"
#define CHAR_DS_UUID     "12345678-1234-1234-1234-1234567890ac"
#define CHAR_BMP_UUID    "12345678-1234-1234-1234-1234567890ad"
#define CHAR_PRESS_UUID  "12345678-1234-1234-1234-1234567890ae"
#define CHAR_LDR_UUID    "12345678-1234-1234-1234-1234567890af"
#define CHAR_LINE_UUID   "12345678-1234-1234-1234-1234567890b0"

OneWire oneWire(ONE_WIRE_BUS);   // 1-Wire bus object
DallasTemperature ds18b20(&oneWire);
Adafruit_BMP280 bmp;             // BMP280 sensor object

BLEServer *server = nullptr;     // BLE server object
BLEService *service = nullptr;   // BLE service object
BLECharacteristic *charDs = nullptr;
BLECharacteristic *charBmp = nullptr;
BLECharacteristic *charPress = nullptr;
BLECharacteristic *charLdr = nullptr;
BLECharacteristic *charLine = nullptr;

bool deviceConnected = false;    // Current BLE connection state
bool oldDeviceConnected = false; // Previous BLE connection state

unsigned long lastReadMs = 0;    // Last sensor read time
const unsigned long intervalMs = 2000; // Read interval

const char *fileName = "/sensor_data.csv"; // Log file name

// BLE server callbacks
class MyServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer *pServer) override {
    deviceConnected = true;
  }

  void onDisconnect(BLEServer *pServer) override {
    deviceConnected = false;
  }
};

// Create CSV header if file does not exist
void writeHeaderIfNeeded() {
  if (!SPIFFS.exists(fileName)) {
    File file = SPIFFS.open(fileName, FILE_WRITE);

    if (file) {
      file.println("Sample,DS18B20_Temp_C,BMP280_Temp_C,Pressure_hPa,LDR_ADC");
      file.close();
    }
  }
}

// Append one sensor record to file
void appendData(int sample, float tDs, float tBmp, float p, int adc) {
  File file = SPIFFS.open(fileName, FILE_APPEND);

  if (file) {
    file.print(sample);
    file.print(",");
    file.print(tDs, 2);
    file.print(",");
    file.print(tBmp, 2);
    file.print(",");
    file.print(p, 2);
    file.print(",");
    file.println(adc);
    file.close();
  } else {
    Serial.println("File write error");
  }
}

// Read last non-empty line from CSV file
String readLastLine() {
  File file = SPIFFS.open(fileName, FILE_READ);

  if (!file) {
    return "file_error";
  }

  String lastLine = "";

  while (file.available()) {
    String line = file.readStringUntil('\n');
    line.trim();

    if (line.length() > 0) {
      lastLine = line;
    }
  }

  file.close();
  return lastLine;
}

// Print full file content to Serial
void printFile() {
  File file = SPIFFS.open(fileName, FILE_READ);

  if (file) {
    while (file.available()) {
      Serial.write(file.read());
    }
    file.close();
  } else {
    Serial.println("File read error");
  }
}

// Update BLE characteristics with latest values
void updateBle(float tDs, float tBmp, float p, int adc, const String &lastLine) {
  char buf[32];

  snprintf(buf, sizeof(buf), "%.2f", tDs);
  charDs->setValue(buf);

  snprintf(buf, sizeof(buf), "%.2f", tBmp);
  charBmp->setValue(buf);

  snprintf(buf, sizeof(buf), "%.2f", p);
  charPress->setValue(buf);

  snprintf(buf, sizeof(buf), "%d", adc);
  charLdr->setValue(buf);

  charLine->setValue(lastLine.c_str());

  // Send notifications if client is connected
  if (deviceConnected) {
    charDs->notify();
    charBmp->notify();
    charPress->notify();
    charLdr->notify();
    charLine->notify();
  }
}

// Initialize BLE service and characteristics
void initBle() {
  BLEDevice::init("ESP32_BLE_SENSORS");

  server = BLEDevice::createServer();
  server->setCallbacks(new MyServerCallbacks());

  service = server->createService(SERVICE_UUID);

  charDs = service->createCharacteristic(
    CHAR_DS_UUID,
    BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY
  );
  charDs->addDescriptor(new BLE2902());

  charBmp = service->createCharacteristic(
    CHAR_BMP_UUID,
    BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY
  );
  charBmp->addDescriptor(new BLE2902());

  charPress = service->createCharacteristic(
    CHAR_PRESS_UUID,
    BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY
  );
  charPress->addDescriptor(new BLE2902());

  charLdr = service->createCharacteristic(
    CHAR_LDR_UUID,
    BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY
  );
  charLdr->addDescriptor(new BLE2902());

  charLine = service->createCharacteristic(
    CHAR_LINE_UUID,
    BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY
  );
  charLine->addDescriptor(new BLE2902());

  // Set default values before first measurement
  charDs->setValue("0.00");
  charBmp->setValue("0.00");
  charPress->setValue("0.00");
  charLdr->setValue("0");
  charLine->setValue("no_data");

  service->start();

  BLEAdvertising *advertising = BLEDevice::getAdvertising();
  advertising->addServiceUUID(SERVICE_UUID);
  advertising->setScanResponse(true);
  BLEDevice::startAdvertising();
}

void setup() {
  Serial.begin(115200);
  delay(1000);

  // Initialize SPIFFS
  if (!SPIFFS.begin(true)) {
    Serial.println("SPIFFS error");
    while (1) delay(100);
  }

  // Initialize BMP280
  Wire.begin(SDA_PIN, SCL_PIN);
  if (!bmp.begin(0x76)) {
    Serial.println("BMP not found");
    while (1) delay(100);
  }

  // Initialize DS18B20
  ds18b20.begin();

  // Create CSV header
  writeHeaderIfNeeded();

  // Initialize BLE service
  initBle();
}

void loop() {
  static int sample = 1;
  unsigned long now = millis();

  // Read sensors by time interval
  if (now - lastReadMs >= intervalMs) {
    lastReadMs = now;

    // Read DS18B20 temperature
    ds18b20.requestTemperatures();
    float tDs = ds18b20.getTempCByIndex(0);

    // Read BMP280 temperature and pressure
    float tBmp = bmp.readTemperature();
    float p = bmp.readPressure() / 100.0F;

    // Read light level
    int adc = analogRead(LDR_PIN);

    // Save one CSV line
    appendData(sample, tDs, tBmp, p, adc);

    // Read last saved line
    String lastLine = readLastLine();

    // Update BLE values
    updateBle(tDs, tBmp, p, adc, lastLine);

    // Print current values
    Serial.print("N: ");
    Serial.print(sample);
    Serial.print(" | DS: ");
    Serial.print(tDs, 2);
    Serial.print(" C | BMP: ");
    Serial.print(tBmp, 2);
    Serial.print(" C | P: ");
    Serial.print(p, 2);
    Serial.print(" hPa | ADC: ");
    Serial.println(adc);

    // Print saved file content
    printFile();
    Serial.println();

    sample++;
  }

  // Restart advertising after disconnect
  if (!deviceConnected && oldDeviceConnected) {
    delay(200);
    server->startAdvertising();
    oldDeviceConnected = deviceConnected;
  }

  if (deviceConnected && !oldDeviceConnected) {
    oldDeviceConnected = deviceConnected;
  }
}
