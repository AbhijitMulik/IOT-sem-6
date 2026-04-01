// NodeMCU Code for Warehouse Management System (ThingSpeak integrated)
// Keep all previous functionality; adds ThingSpeak upload every 15s (free plan rate limit).
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClient.h>
#include <WebSocketsServer.h>
#include <ArduinoJson.h>
#include <SoftwareSerial.h>
#include <LittleFS.h>

// -- ThingSpeak credentials (set to your API key & URL) --
const char* THINGSPEAK_API_KEY = "ODUBAKBAQ0UT23CI";             // <<-- your Write API key
const char* THINGSPEAK_URL = "http://api.thingspeak.com/update"; // base endpoint

// Network credentials
const char* ssid = "Paridhi";
const char* password = "12345678";

// Communication with Arduino
SoftwareSerial arduinoSerial(D2, D1); // RX (D2/GPIO4), TX (D1/GPIO5)

// Web server and WebSocket
ESP8266WebServer server(80);
WebSocketsServer webSocket = WebSocketsServer(81);

// Pin definitions for alerts
#define TEMP_LED D5
#define STOCK_LED D6
#define BUZZER D7

// Variables for sensor data
float temperature = 0;
float humidity = 0;
bool productPresent[3] = {false, false, false};
String productNames[3] = {"Product A", "Product B", "Product C"};  // Legacy tracking for prod A and B
int productQuantities[3] = {0, 0, 0};  // Legacy tracking for first two products

// Maximum number of products to track
#define MAX_PRODUCTS 4

// Product inventory data structure
struct Product {
  String name;
  int quantity;
  String rfidTag;
  bool present;
};
Product inventory[MAX_PRODUCTS];

// Threshold values (runtime-configurable)
float tempThreshold = 30.0;
float humidityThreshold = 70.0;
int lowStockThreshold = 1;

// Config persistence path
const char* CONFIG_PATH = "/config.json";

// String to store incoming data from Arduino
String inputString = "";
boolean stringComplete = false;

// Timers for WebSocket updates and file save
unsigned long lastWebSocketUpdate = 0;
const long webSocketInterval = 100; // 100 ms
unsigned long lastSaveTime = 0;
const long saveInterval = 60000; // Save every 60 seconds

// ThingSpeak upload timer (respect free-tier 15s limit)
unsigned long lastThingSpeakMillis = 0;
const unsigned long THINGSPEAK_INTERVAL_MS = 15000UL; // 15 seconds minimum

// Global RFID event flag and storage for last event product details.
bool newRFIDEvent = false;
String lastRFIDTag = "";
String lastProductName = "";

void setup() {
  // Initialize serial communications (keep your original 9600)
  Serial.begin(9600);
  arduinoSerial.begin(9600);
  
  // Initialize pins
  pinMode(TEMP_LED, OUTPUT);
  pinMode(STOCK_LED, OUTPUT);
  pinMode(BUZZER, OUTPUT);
  
  // Initialize LittleFS
  if (!LittleFS.begin()) {
    Serial.println("An error occurred while mounting LittleFS");
    // continue (do not return) so UI still runs for debugging; but you can choose to return if you prefer
  } else {
    Serial.println("LittleFS mounted successfully");
  }
  
  // Load persisted config (thresholds) and inventory data from LittleFS
  loadConfig();
  loadInventoryData();
  
  // Connect to WiFi (blocking as before)
  WiFi.begin(ssid, password);
  Serial.print("Connecting to WiFi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("");
  Serial.print("Connected to WiFi. IP address: ");
  Serial.println(WiFi.localIP());
  
  // Setup web server routes
  server.on("/", handleRoot);
  server.on("/index.html", handleRoot);
  server.on("/styles.css", handleCSS);
  server.on("/index.js", handleJS);
  server.onNotFound(handleNotFound);
  server.begin();
  
  // Start WebSocket server
  webSocket.begin();
  webSocket.onEvent(webSocketEvent);
  
  Serial.println("HTTP server and WebSocket server started");
}

void loop() {
  // Handle web server and WebSocket clients
  server.handleClient();
  webSocket.loop();
  
  // Read data from Arduino
  while (arduinoSerial.available()) {
    char inChar = (char)arduinoSerial.read();
    inputString += inChar;
    if (inChar == '\n') {
      stringComplete = true;
    }
  }
  
  // Process complete message from Arduino
  if (stringComplete) {
    processArduinoData(inputString);
    inputString = "";
    stringComplete = false;
  }
  
  // Check sensor thresholds and trigger alerts
  checkThresholds();
  
  // Send periodic WebSocket updates
  unsigned long currentMillis = millis();
  if (currentMillis - lastWebSocketUpdate >= webSocketInterval) {
    lastWebSocketUpdate = currentMillis;
    sendWebSocketUpdate();
  }
  
  // Send to ThingSpeak respecting rate limit
  if ((currentMillis - lastThingSpeakMillis) >= THINGSPEAK_INTERVAL_MS) {
    lastThingSpeakMillis = currentMillis;
    sendToThingSpeak();
  }
  
  // Save inventory data periodically
  if (currentMillis - lastSaveTime >= saveInterval) {
    lastSaveTime = currentMillis;
    saveInventoryData();
  }
  
  delay(1000);
}

void loadInventoryData() {
  if (LittleFS.exists("/inventory.json")) {
    File file = LittleFS.open("/inventory.json", "r");
    if (file) {
      StaticJsonDocument<1024> doc;
      DeserializationError error = deserializeJson(doc, file);
      
      if (error) {
        Serial.println("Failed to read inventory file");
      } else {
        JsonArray products = doc["products"];
        // Clear existing inventory
        for (int i = 0; i < MAX_PRODUCTS; i++) {
          inventory[i].name = "";
          inventory[i].quantity = 0;
          inventory[i].rfidTag = "";
          inventory[i].present = false;
        }
        // Load inventory from file
        int index = 0;
        for (JsonObject product : products) {
          if (index < MAX_PRODUCTS) {
            inventory[index].name = product["name"].as<String>();
            inventory[index].quantity = product["quantity"].as<int>();
            inventory[index].rfidTag = product["rfidTag"].as<String>();
            inventory[index].present = product["present"].as<bool>();
            // Update legacy arrays for first two products
            if (index < 2) {
              productNames[index] = inventory[index].name;
              productQuantities[index] = inventory[index].quantity;
              productPresent[index] = inventory[index].present;
            }
            index++;
          }
        }
        Serial.println("Inventory data loaded successfully");
      }
      file.close();
    }
  } else {
    // No file exists — initialize with default values.
    inventory[0] = {"Product A", 15, "A1B2C3D4", false};
    inventory[1] = {"Product B", 8, "E5F6G7H8", false};
    inventory[2] = {"Product C", 23, "I9J0K1L2", false};
    inventory[3] = {"Product D", 5, "M3N4O5P6", false};
    for (int i = 0; i < 2; i++) {
      productNames[i] = inventory[i].name;
      productQuantities[i] = inventory[i].quantity;
      productPresent[i] = inventory[i].present;
    }
    saveInventoryData();
    Serial.println("Created default inventory data");
  }
}

void saveInventoryData() {
  File file = LittleFS.open("/inventory.json", "w");
  if (!file) {
    Serial.println("Failed to open inventory file for writing");
    return;
  }
  StaticJsonDocument<1024> doc;
  JsonArray products = doc.createNestedArray("products");
  for (int i = 0; i < MAX_PRODUCTS; i++) {
    if (inventory[i].name != "") {
      JsonObject product = products.createNestedObject();
      product["name"] = inventory[i].name;
      product["quantity"] = inventory[i].quantity;
      product["rfidTag"] = inventory[i].rfidTag;
      product["present"] = inventory[i].present;
    }
  }
  if (serializeJson(doc, file) == 0) {
    Serial.println("Failed to write to inventory file");
  } else {
    Serial.println("Inventory data saved successfully");
  }
  file.close();
}

void processArduinoData(String data) {
  // Remove newline and whitespace.
  data.trim();
  
  if (data.startsWith("DHT:")) {
    // Expected format: DHT:temperature:humidity
    int firstColon = data.indexOf(':');
    int secondColon = data.indexOf(':', firstColon + 1);
    temperature = data.substring(firstColon + 1, secondColon).toFloat();
    humidity = data.substring(secondColon + 1).toFloat();
    Serial.print("Received from Arduino - Temperature: ");
    Serial.print(temperature);
    Serial.print("°C, Humidity: ");
    Serial.print(humidity);
    Serial.println("%");
    sendWebSocketUpdate();
  }
    else if (data.startsWith("RFID:")) {
    // Expected format: RFID:productIndex:status  (status: 1=add, 0=remove)
    int firstColon = data.indexOf(':');
    int secondColon = data.indexOf(':', firstColon + 1);
    int productIndex = data.substring(firstColon + 1, secondColon).toInt();
    int status = data.substring(secondColon + 1).toInt();

    if (productIndex >= 0 && productIndex < MAX_PRODUCTS) {
      Serial.print("RFID Event for Product: ");
      Serial.println(inventory[productIndex].name);

      // ---- Auto-update quantity logic ----
      if (status == 1) {
        inventory[productIndex].quantity += 1;   // one item added
        Serial.print("Auto-increment quantity for ");
        Serial.print(inventory[productIndex].name);
        Serial.print(" -> ");
        Serial.println(inventory[productIndex].quantity);
      } else {
        inventory[productIndex].quantity = max(0, inventory[productIndex].quantity - 1);
        Serial.print("Auto-decrement quantity for ");
        Serial.print(inventory[productIndex].name);
        Serial.print(" -> ");
        Serial.println(inventory[productIndex].quantity);
      }

      // Persist and notify clients
      saveInventoryData();
      sendWebSocketUpdate();

      // Optionally try an immediate ThingSpeak upload if allowed by rate limit
      unsigned long now = millis();
      if (now - lastThingSpeakMillis >= THINGSPEAK_INTERVAL_MS) {
        lastThingSpeakMillis = now;
        sendToThingSpeak();
      } else {
        Serial.println("ThingSpeak upload deferred to respect rate limit");
      }

      // keep the existing RFID client-popup flow too (if you still want it)
      newRFIDEvent = true;
      lastRFIDTag = inventory[productIndex].rfidTag;
      lastProductName = (inventory[productIndex].name == "") ? "Unknown Product" : inventory[productIndex].name;
    }
  }

  else if (data.startsWith("INV:")) {
    // Expected format: INV:status1,status2,...
    String statusString = data.substring(4);
    int nextComma = 0;
    int index = 0;
    while (nextComma >= 0 && index < MAX_PRODUCTS) {
      int currentComma = nextComma;
      nextComma = statusString.indexOf(',', currentComma + 1);
      String value;
      if (nextComma >= 0) {
        value = statusString.substring(currentComma == 0 ? 0 : currentComma + 1, nextComma);
      } else {
        value = statusString.substring(currentComma == 0 ? 0 : currentComma + 1);
      }
      bool present = (value == "1");
      if (index < 2) {
        productPresent[index] = present;
      }
      inventory[index].present = present;
      index++;
    }
    sendWebSocketUpdate();
  }
}

void checkThresholds() {
  // Temperature and humidity alerts
  bool tempAlert = (temperature > tempThreshold);
  bool humidityAlert = (humidity > humidityThreshold);
  digitalWrite(TEMP_LED, tempAlert ? HIGH : LOW);

  // Stock alert: count products below low stock threshold.
  int lowStockCount = 0;
  for (int i = 0; i < MAX_PRODUCTS; i++) {
    if (inventory[i].quantity < lowStockThreshold) {
      lowStockCount++;
    }
  }
  bool stockAlert = (lowStockCount > 0);
  digitalWrite(STOCK_LED, stockAlert ? HIGH : LOW);

  // Drive buzzer continuously (non-blocking) while any alert is active
  bool buzzerActive = (tempAlert || humidityAlert || stockAlert);
  digitalWrite(BUZZER, buzzerActive ? HIGH : LOW);
}

void sendWebSocketUpdate() {
  StaticJsonDocument<1024> jsonDoc;
  jsonDoc["temperature"] = temperature;
  jsonDoc["humidity"] = humidity;
  jsonDoc["tempAlert"] = (temperature > tempThreshold);
  jsonDoc["humidityAlert"] = (humidity > humidityThreshold);
  
  if (newRFIDEvent) {
    jsonDoc["action"] = "rfid_detected";
    jsonDoc["rfidTag"] = lastRFIDTag;
    jsonDoc["productName"] = lastProductName;
    newRFIDEvent = false;
  }
  
  JsonArray productsArray = jsonDoc.createNestedArray("products");
  for (int i = 0; i < MAX_PRODUCTS; i++) {
    if (inventory[i].name != "") {
      JsonObject product = productsArray.createNestedObject();
      product["name"] = inventory[i].name;
      product["quantity"] = inventory[i].quantity;
      product["present"] = inventory[i].present;
    }
  }

  // include low stock count and buzzer state
  int lowStockCount = 0;
  for (int i = 0; i < MAX_PRODUCTS; i++) {
    if (inventory[i].quantity < lowStockThreshold) lowStockCount++;
  }
  jsonDoc["lowStockCount"] = lowStockCount;
  jsonDoc["buzzerActive"] = ( (temperature > tempThreshold) || (humidity > humidityThreshold) || (lowStockCount > 0) );
  
  String jsonString;
  serializeJson(jsonDoc, jsonString);
  webSocket.broadcastTXT(jsonString);
}

// ----------------- ThingSpeak upload function -----------------
void sendToThingSpeak() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("ThingSpeak: WiFi not connected, skipping upload");
    return;
  }

  // Prepare aggregated values
  int lowStockCount = 0;
  for (int i = 0; i < MAX_PRODUCTS; i++) {
    if (inventory[i].quantity < lowStockThreshold) lowStockCount++;
  }

  // present bitmask string (for fields <= 8)
  String presentMask = "";
  for (int i = 0; i < MAX_PRODUCTS; i++) {
    presentMask += (inventory[i].present ? "1" : "0");
  }

  // Prepare ThingSpeak GET URL with fields mapping (8 fields allowed)
  // field1=temp, field2=hum, field3..6 = quantities of 4 products, field7=lowStockCount, field8=presentMask
  String url = String(THINGSPEAK_URL) + "?api_key=" + THINGSPEAK_API_KEY;
  url += "&field1=" + String(temperature, 2);
  url += "&field2=" + String(humidity, 2);
  url += "&field3=" + String(inventory[0].quantity);
  url += "&field4=" + String(inventory[1].quantity);
  url += "&field5=" + String(inventory[2].quantity);
  url += "&field6=" + String(inventory[3].quantity);
  url += "&field7=" + String(lowStockCount);
  url += "&field8=" + presentMask;

  Serial.print("ThingSpeak upload URL: ");
  Serial.println(url); // short debug (can remove later)

  WiFiClient client;
  HTTPClient http;
  if (http.begin(client, url)) {
    int httpCode = http.GET();
    if (httpCode > 0) {
      String payload = http.getString();
      Serial.print("ThingSpeak HTTP code: ");
      Serial.print(httpCode);
      Serial.print(" response: ");
      Serial.println(payload);
      // payload is the update id (numeric) on success, 0 on fail
    } else {
      Serial.print("ThingSpeak upload failed, httpCode=");
      Serial.println(httpCode);
    }
    http.end();
  } else {
    Serial.println("ThingSpeak: http.begin failed");
  }
}

// ----------------- Web server handlers (unchanged) -----------------
void handleRoot() {
  if (LittleFS.exists("/index.html")) {
    File file = LittleFS.open("/index.html", "r");
    server.streamFile(file, "text/html");
    file.close();
  } else {
    server.send(404, "text/plain", "Index file not found!");
  }
}

void handleCSS() {
  if (LittleFS.exists("/styles.css")) {
    File file = LittleFS.open("/styles.css", "r");
    server.streamFile(file, "text/css");
    file.close();
  } else {
    server.send(404, "text/plain", "CSS file not found!");
  }
}

void handleJS() {
  if (LittleFS.exists("/index.js")) {
    File file = LittleFS.open("/index.js", "r");
    server.streamFile(file, "application/javascript");
    file.close();
  } else {
    server.send(404, "text/plain", "JavaScript file not found!");
  }
}

void handleNotFound() {
  String path = server.uri();
  Serial.println("File not found: " + path);
  if (path.endsWith("/")) path += "index.html";
  String contentType = "text/plain";
  if (path.endsWith(".html")) contentType = "text/html";
  else if (path.endsWith(".css")) contentType = "text/css";
  else if (path.endsWith(".js")) contentType = "application/javascript";
  
  if (LittleFS.exists(path)) {
    File file = LittleFS.open(path, "r");
    server.streamFile(file, contentType);
    file.close();
    return;
  }
  server.send(404, "text/plain", "File Not Found");
}

void webSocketEvent(uint8_t num, WStype_t type, uint8_t * payload, size_t length) {
  switch (type) {
    case WStype_DISCONNECTED:
      Serial.printf("[%u] Disconnected!\n", num);
      break;
    case WStype_CONNECTED: {
        IPAddress ip = webSocket.remoteIP(num);
        Serial.printf("[%u] Connected from %d.%d.%d.%d\n", num, ip[0], ip[1], ip[2], ip[3]);
        sendWebSocketUpdate();
      }
      break;
    case WStype_TEXT: {
        Serial.printf("[%u] Received text: %s\n", num, payload);
        String message = String((char*)payload);
        if(message == "update") {
          sendWebSocketUpdate();
        }
        else if(message.startsWith("update_inventory:")) {
          StaticJsonDocument<512> doc;
          DeserializationError error = deserializeJson(doc, message.substring(16));
          if (!error) {
            String productName = doc["name"];
            int quantity = doc["quantity"];
            int action = doc["action"]; // 1 = add, 0 = remove
            for (int i = 0; i < MAX_PRODUCTS; i++) {
              if (inventory[i].name == productName) {
                if (action == 1) {
                  inventory[i].quantity += quantity;
                } else {
                  inventory[i].quantity = max(0, inventory[i].quantity - quantity);
                }
                if (i < 2) {
                  productQuantities[i] = inventory[i].quantity;
                }
                saveInventoryData();
                sendWebSocketUpdate();
                break;
              }
            }
          }
        }
        else {
          // Try to parse JSON commands for threshold updates (support nested data or top-level)
          StaticJsonDocument<256> doc;
          DeserializationError err = deserializeJson(doc, message);
          if (!err) {
            const char* action = doc["action"];
            if (action && String(action) == "update_threshold") {
              // Support both { action:'update_threshold', type:'temp', value:... }
              // and { action:'update_threshold', data: { type:'temp', value: ... } }
              const char* type = nullptr;
              float fvalue = 0.0;
              int ivalue = 0;
              if (doc.containsKey("type")) {
                type = doc["type"];
                if (doc.containsKey("value")) fvalue = doc["value"].as<float>();
              } else if (doc.containsKey("data")) {
                JsonObject d = doc["data"].as<JsonObject>();
                if (d.containsKey("type")) type = d["type"];
                if (d.containsKey("value")) fvalue = d["value"].as<float>();
              }
              if (type) {
                String t = String(type);
                if (t == "temp") {
                  tempThreshold = fvalue;
                  Serial.print("Updated tempThreshold -> ");
                  Serial.println(tempThreshold);
                } else if (t == "humidity") {
                  humidityThreshold = fvalue;
                  Serial.print("Updated humidityThreshold -> ");
                  Serial.println(humidityThreshold);
                } else if (t == "lowStock") {
                  ivalue = (int)fvalue;
                  lowStockThreshold = ivalue;
                  Serial.print("Updated lowStockThreshold -> ");
                  Serial.println(lowStockThreshold);
                }
                // Persist config
                saveConfig();
                sendWebSocketUpdate();
              }
            }
          }
        }
      }
      break;
  }
}

// ----------------- Configuration persistence -----------------
void saveConfig() {
  StaticJsonDocument<256> doc;
  doc["tempThreshold"] = tempThreshold;
  doc["humidityThreshold"] = humidityThreshold;
  doc["lowStockThreshold"] = lowStockThreshold;

  File file = LittleFS.open(CONFIG_PATH, "w");
  if (!file) {
    Serial.println("Failed to open config file for writing");
    return;
  }
  if (serializeJson(doc, file) == 0) {
    Serial.println("Failed to write config");
  } else {
    Serial.println("Config saved");
  }
  file.close();
}

void loadConfig() {
  if (!LittleFS.exists(CONFIG_PATH)) return;
  File file = LittleFS.open(CONFIG_PATH, "r");
  if (!file) return;
  StaticJsonDocument<256> doc;
  DeserializationError err = deserializeJson(doc, file);
  file.close();
  if (err) {
    Serial.println("Failed to parse config file");
    return;
  }
  if (doc.containsKey("tempThreshold")) tempThreshold = doc["tempThreshold"].as<float>();
  if (doc.containsKey("humidityThreshold")) humidityThreshold = doc["humidityThreshold"].as<float>();
  if (doc.containsKey("lowStockThreshold")) lowStockThreshold = doc["lowStockThreshold"].as<int>();
  Serial.print("Loaded config: temp="); Serial.print(tempThreshold);
  Serial.print(" humidity="); Serial.print(humidityThreshold);
  Serial.print(" lowStock="); Serial.println(lowStockThreshold);
}
