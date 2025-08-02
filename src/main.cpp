#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>

// Configuration constants
const int RELAY_PIN = 13;
const int RELAY_TRIGGER_DURATION_MS = 1000; // 1 second trigger duration
const int HTTP_PORT = 80;
const char *WIFI_SSID = "";     // Configure your WiFi credentials
const char *WIFI_PASSWORD = ""; // Configure your WiFi credentials

// Global objects
WebServer server(HTTP_PORT);

// Function declarations
void setupWiFi();
void setupServer();
void handleRoot();
void handleOpen();
void handleNotFound();
void triggerRelay();

void setup()
{
  // Initialize serial communication
  Serial.begin(115200);
  Serial.println("Gate Opener HTTP Server Starting...");

  // Initialize relay pin
  pinMode(RELAY_PIN, OUTPUT);
  digitalWrite(RELAY_PIN, HIGH); // Relay off initially (HIGH = off for most relays)
  Serial.println("Relay initialized on pin " + String(RELAY_PIN));

  // Setup WiFi connection
  setupWiFi();

  // Setup HTTP server
  setupServer();

  Serial.println("Gate Opener HTTP Server Ready!");
  Serial.println("Server running on: http://" + WiFi.localIP().toString());
}

void loop()
{
  // Handle incoming HTTP requests
  server.handleClient();

  // Small delay to prevent watchdog issues
  delay(10);
}

/**
 * Setup WiFi connection with retry logic
 */
void setupWiFi()
{
  Serial.println("Connecting to WiFi...");
  Serial.println("SSID: " + String(WIFI_SSID));

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  int attempts = 0;
  const int MAX_ATTEMPTS = 20;

  while (WiFi.status() != WL_CONNECTED && attempts < MAX_ATTEMPTS)
  {
    delay(1000);
    Serial.print(".");
    attempts++;
  }

  if (WiFi.status() == WL_CONNECTED)
  {
    Serial.println();
    Serial.println("WiFi connected successfully!");
    Serial.println("IP Address: " + WiFi.localIP().toString());
  }
  else
  {
    Serial.println();
    Serial.println("WiFi connection failed! Starting in AP mode...");

    // Fallback to Access Point mode
    WiFi.mode(WIFI_AP);
    WiFi.softAP("GateOpener", "12345678");
    Serial.println("AP Mode - SSID: GateOpener, Password: 12345678");
    Serial.println("AP IP Address: " + WiFi.softAPIP().toString());
  }
}

/**
 * Setup HTTP server routes and handlers
 */
void setupServer()
{
  // Define server routes
  server.on("/", HTTP_GET, handleRoot);
  server.on("/open", HTTP_GET, handleOpen);
  server.onNotFound(handleNotFound);

  // Start server
  server.begin();
  Serial.println("HTTP Server started on port " + String(HTTP_PORT));
}

/**
 * Handle root endpoint - provides status and usage information
 */
void handleRoot()
{
  String html = "<!DOCTYPE html><html><head>";
  html += "<title>Gate Opener Control</title>";
  html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
  html += "<style>";
  html += "body { font-family: Arial, sans-serif; margin: 40px; text-align: center; }";
  html += ".button { background-color: #4CAF50; color: white; padding: 15px 32px; ";
  html += "text-decoration: none; font-size: 16px; margin: 4px 2px; ";
  html += "cursor: pointer; border: none; border-radius: 4px; }";
  html += ".button:hover { background-color: #45a049; }";
  html += ".status { margin: 20px 0; padding: 10px; background-color: #f0f0f0; border-radius: 4px; }";
  html += "</style></head><body>";
  html += "<h1>Gate Opener Control</h1>";
  html += "<div class='status'>";
  html += "<p><strong>Status:</strong> Ready</p>";
  html += "<p><strong>IP Address:</strong> " + WiFi.localIP().toString() + "</p>";
  html += "<p><strong>Relay Pin:</strong> " + String(RELAY_PIN) + "</p>";
  html += "</div>";
  html += "<button class='button' onclick='openGate()'>Open Gate</button>";
  html += "<script>";
  html += "function openGate() {";
  html += "  fetch('/open')";
  html += "    .then(response => response.text())";
  html += "    .then(data => {";
  html += "      alert('Gate opening triggered!');";
  html += "    })";
  html += "    .catch(error => {";
  html += "      alert('Error: ' + error);";
  html += "    });";
  html += "}";
  html += "</script></body></html>";

  server.send(200, "text/html", html);
}

/**
 * Handle /open endpoint - triggers the relay
 */
void handleOpen()
{
  Serial.println("Gate open request received!");

  // Trigger the relay
  triggerRelay();

  // Send JSON response
  String jsonResponse = "{\"status\":\"success\",\"message\":\"Gate opening triggered\",\"duration_ms\":" + String(RELAY_TRIGGER_DURATION_MS) + "}";
  server.send(200, "application/json", jsonResponse);
}

/**
 * Handle 404 - endpoint not found
 */
void handleNotFound()
{
  String message = "Endpoint not found: " + server.uri();
  Serial.println("Error: " + message);
  server.send(404, "text/plain", message);
}

/**
 * Trigger the relay for the specified duration
 */
void triggerRelay()
{
  Serial.println("Activating relay for " + String(RELAY_TRIGGER_DURATION_MS) + "ms");

  // Activate relay (LOW = on for most relays)
  digitalWrite(RELAY_PIN, LOW);

  // Wait for the specified duration
  delay(RELAY_TRIGGER_DURATION_MS);

  // Deactivate relay (HIGH = off for most relays)
  digitalWrite(RELAY_PIN, HIGH);

  Serial.println("Relay deactivated");
}