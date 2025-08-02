#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>

// Configuration structure
struct DeviceConfig
{
  char wifi_ssid[32];
  char wifi_password[64];
  int relay_pin;
  char device_name[32];
  int relay_trigger_duration_ms;
  bool serial_config_enabled;
};

// Global objects
WebServer server(80);
Preferences preferences;

// Default configuration
DeviceConfig config = {
    "",           // wifi_ssid
    "",           // wifi_password
    13,           // relay_pin
    "GateOpener", // device_name
    1000,         // relay_trigger_duration_ms
    true          // serial_config_enabled
};

// Serial configuration state
String input_buffer = "";
bool config_mode = false;

// Function declarations
void setupWiFi();
void setupServer();
void handleSerial();
void handleRoot();
void handleOpen();
void handleNotFound();
void triggerRelay();
void loadConfiguration();
void saveConfiguration();
void showSerialMenu();
void processSerialCommand(String command);
void showHelp();
void setWifiCredentials(String ssid, String password);
void setRelayPin(int pin);
void setDeviceName(String name);
void setRelayTriggerDuration(int duration);
void showCurrentConfig();
void resetToDefaults();
void showStatus();

void setup()
{
  // Initialize serial communication
  Serial.begin(115200);
  Serial.println("Gate Opener Configuration System Starting...");

  // Initialize preferences for persistent storage
  preferences.begin("gateopener", false);

  // Load saved configuration
  loadConfiguration();

  // Initialize relay pin
  pinMode(config.relay_pin, OUTPUT);
  digitalWrite(config.relay_pin, HIGH); // Relay off initially

  Serial.println("Relay initialized on pin " + String(config.relay_pin));

  // Setup WiFi connection
  setupWiFi();

  // Setup HTTP server
  setupServer();

  Serial.println("Gate Opener System Ready!");
  if (WiFi.status() == WL_CONNECTED)
  {
    Serial.println("HTTP Server: http://" + WiFi.localIP().toString());
  }
  Serial.println("Serial Configuration: Type 'config' to enter configuration mode");
}

void loop()
{
  // Handle incoming HTTP requests
  server.handleClient();

  // Handle serial communication
  if (config.serial_config_enabled)
  {
    handleSerial();
  }

  // Small delay to prevent watchdog issues
  delay(10);
}

/**
 * Load configuration from persistent storage
 */
void loadConfiguration()
{
  Serial.println("Loading configuration from storage...");

  // Load WiFi credentials
  String saved_ssid = preferences.getString("wifi_ssid", "");
  String saved_password = preferences.getString("wifi_password", "");
  strncpy(config.wifi_ssid, saved_ssid.c_str(), sizeof(config.wifi_ssid) - 1);
  strncpy(config.wifi_password, saved_password.c_str(), sizeof(config.wifi_password) - 1);

  // Load other settings
  config.relay_pin = preferences.getInt("relay_pin", 13);
  config.relay_trigger_duration_ms = preferences.getInt("relay_duration", 1000);
  config.serial_config_enabled = preferences.getBool("serial_config_enabled", true);

  String saved_name = preferences.getString("device_name", "GateOpener");
  strncpy(config.device_name, saved_name.c_str(), sizeof(config.device_name) - 1);

  Serial.println("Configuration loaded successfully");
}

/**
 * Save configuration to persistent storage
 */
void saveConfiguration()
{
  Serial.println("Saving configuration to storage...");

  preferences.putString("wifi_ssid", config.wifi_ssid);
  preferences.putString("wifi_password", config.wifi_password);
  preferences.putInt("relay_pin", config.relay_pin);
  preferences.putInt("relay_duration", config.relay_trigger_duration_ms);
  preferences.putBool("serial_config_enabled", config.serial_config_enabled);
  preferences.putString("device_name", config.device_name);

  Serial.println("Configuration saved successfully");
}

/**
 * Handle serial communication
 */
void handleSerial()
{
  if (Serial.available())
  {
    char c = Serial.read();

    if (c == '\n' || c == '\r')
    {
      if (input_buffer.length() > 0)
      {
        processSerialCommand(input_buffer);
        input_buffer = "";
      }
    }
    else
    {
      input_buffer += c;
    }
  }
}

/**
 * Show the main serial configuration menu
 */
void showSerialMenu()
{
  String menu = "\n";
  menu += "╔══════════════════════════════════════════╗\n";
  menu += "║           GATE OPENER CONFIGURATION       ║\n";
  menu += "╠══════════════════════════════════════════╣\n";
  menu += "║ Available Commands:                      ║\n";
  menu += "║                                          ║\n";
  menu += "║  wifi <ssid> <password>    - Set WiFi    ║\n";
  menu += "║  relay_pin <pin>           - Set relay   ║\n";
  menu += "║  device_name <name>        - Set name    ║\n";
  menu += "║  duration <ms>             - Set trigger ║\n";
  menu += "║  config                    - Show config ║\n";
  menu += "║  test                      - Test relay  ║\n";
  menu += "║  reset                     - Reset to    ║\n";
  menu += "║                              defaults    ║\n";
  menu += "║  help                      - Show help   ║\n";
  menu += "║  status                    - Show status ║\n";
  menu += "║  exit                      - Exit menu   ║\n";
  menu += "║                                          ║\n";
  menu += "╚══════════════════════════════════════════╝\n";
  menu += "\nEnter command: ";

  Serial.print(menu);
}

/**
 * Process serial commands
 */
void processSerialCommand(String command)
{
  command.trim();
  command.toLowerCase();

  Serial.println("> " + command);

  if (command.startsWith("wifi "))
  {
    // Parse: wifi <ssid> <password>
    int firstSpace = command.indexOf(' ', 5);
    if (firstSpace > 0)
    {
      String ssid = command.substring(5, firstSpace);
      String password = command.substring(firstSpace + 1);
      setWifiCredentials(ssid, password);
    }
    else
    {
      Serial.println("ERROR: Usage: wifi <ssid> <password>");
    }
  }
  else if (command.startsWith("relay_pin "))
  {
    // Parse: relay_pin <pin>
    String pinStr = command.substring(10);
    int pin = pinStr.toInt();
    if (pin > 0 && pin <= 40)
    {
      setRelayPin(pin);
    }
    else
    {
      Serial.println("ERROR: Pin must be between 1-40");
    }
  }
  else if (command.startsWith("device_name "))
  {
    // Parse: device_name <name>
    String name = command.substring(12);
    if (name.length() > 0 && name.length() <= 31)
    {
      setDeviceName(name);
    }
    else
    {
      Serial.println("ERROR: Device name must be 1-31 characters");
    }
  }
  else if (command.startsWith("duration "))
  {
    // Parse: duration <ms>
    String durationStr = command.substring(9);
    int duration = durationStr.toInt();
    if (duration > 0 && duration <= 10000)
    {
      setRelayTriggerDuration(duration);
    }
    else
    {
      Serial.println("ERROR: Duration must be between 1-10000ms");
    }
  }
  else if (command == "config")
  {
    showCurrentConfig();
  }
  else if (command == "test")
  {
    Serial.println("Testing relay...");
    triggerRelay();
    Serial.println("Relay test completed");
  }
  else if (command == "reset")
  {
    resetToDefaults();
  }
  else if (command == "help")
  {
    showHelp();
  }
  else if (command == "status")
  {
    showStatus();
  }
  else if (command == "exit")
  {
    Serial.println("Configuration session ended");
    Serial.println("Device will continue running with current settings");
  }
  else if (command == "menu")
  {
    showSerialMenu();
  }
  else if (command.length() > 0)
  {
    Serial.println("ERROR: Unknown command. Type 'help' for available commands");
  }

  if (command != "exit" && command != "menu")
  {
    Serial.print("\nEnter command (or 'menu' for options): ");
  }
}

/**
 * Show detailed help for all commands
 */
void showHelp()
{
  String help = "\n";
  help += "═══════════════════════════════════════════════════════════════\n";
  help += "                    COMMAND REFERENCE\n";
  help += "═══════════════════════════════════════════════════════════════\n\n";

  help += "🔧 CONFIGURATION COMMANDS:\n";
  help += "───────────────────────────────────────────────────────────────\n";
  help += "wifi <ssid> <password>\n";
  help += "  Sets WiFi network credentials\n";
  help += "  Example: wifi MyNetwork MyPassword123\n\n";

  help += "relay_pin <pin>\n";
  help += "  Sets the GPIO pin for the relay (1-40)\n";
  help += "  Example: relay_pin 13\n\n";

  help += "device_name <name>\n";
  help += "  Sets the device name (1-31 characters)\n";
  help += "  Example: device_name MyGateOpener\n\n";

  help += "duration <milliseconds>\n";
  help += "  Sets relay trigger duration (1-10000ms)\n";
  help += "  Example: duration 1500\n\n";

  help += "📊 INFORMATION COMMANDS:\n";
  help += "───────────────────────────────────────────────────────────────\n";
  help += "config\n";
  help += "  Shows current configuration settings\n\n";

  help += "status\n";
  help += "  Shows system status (WiFi, IP, etc.)\n\n";

  help += "help\n";
  help += "  Shows this help information\n\n";

  help += "🧪 TESTING COMMANDS:\n";
  help += "───────────────────────────────────────────────────────────────\n";
  help += "test\n";
  help += "  Tests the relay by triggering it once\n\n";

  help += "🔄 SYSTEM COMMANDS:\n";
  help += "───────────────────────────────────────────────────────────────\n";
  help += "reset\n";
  help += "  Resets all settings to factory defaults\n\n";

  help += "menu\n";
  help += "  Shows the main menu\n\n";

  help += "exit\n";
  help += "  Exits configuration mode (device continues running)\n\n";

  help += "═══════════════════════════════════════════════════════════════\n";

  Serial.print(help);
}

/**
 * Show current configuration
 */
void showCurrentConfig()
{
  String config_info = "\n";
  config_info += "═══════════════════════════════════════════════════════════════\n";
  config_info += "                    CURRENT CONFIGURATION\n";
  config_info += "═══════════════════════════════════════════════════════════════\n\n";

  config_info += "📶 WiFi Settings:\n";
  config_info += "  SSID: " + String(config.wifi_ssid) + "\n";
  config_info += "  Password: " + String(strlen(config.wifi_password) > 0 ? "***SET***" : "NOT SET") + "\n";
  config_info += "  Status: " + String(WiFi.status() == WL_CONNECTED ? "CONNECTED" : "DISCONNECTED") + "\n";
  if (WiFi.status() == WL_CONNECTED)
  {
    config_info += "  IP Address: " + WiFi.localIP().toString() + "\n";
  }
  config_info += "\n";

  config_info += "🔌 Relay Settings:\n";
  config_info += "  Pin: " + String(config.relay_pin) + "\n";
  config_info += "  Trigger Duration: " + String(config.relay_trigger_duration_ms) + "ms\n\n";

  config_info += "📱 Device Settings:\n";
  config_info += "  Name: " + String(config.device_name) + "\n";
  config_info += "  Serial Config: " + String(config.serial_config_enabled ? "ENABLED" : "DISABLED") + "\n";
  config_info += "\n";

  config_info += "═══════════════════════════════════════════════════════════════\n";

  Serial.print(config_info);
}

/**
 * Show system status
 */
void showStatus()
{
  String status = "\n";
  status += "═══════════════════════════════════════════════════════════════\n";
  status += "                      SYSTEM STATUS\n";
  status += "═══════════════════════════════════════════════════════════════\n\n";

  status += "🖥️  System Info:\n";
  status += "  Uptime: " + String(millis() / 1000) + " seconds\n";
  status += "  Free Memory: " + String(ESP.getFreeHeap()) + " bytes\n\n";

  status += "📶 Network Status:\n";
  if (WiFi.status() == WL_CONNECTED)
  {
    status += "  WiFi: CONNECTED\n";
    status += "  SSID: " + WiFi.SSID() + "\n";
    status += "  IP: " + WiFi.localIP().toString() + "\n";
    status += "  Signal Strength: " + String(WiFi.RSSI()) + " dBm\n";
    status += "  HTTP Server: http://" + WiFi.localIP().toString() + "\n";
  }
  else
  {
    status += "  WiFi: DISCONNECTED\n";
  }
  status += "\n";

  status += "🔌 Hardware Status:\n";
  status += "  Relay Pin: " + String(config.relay_pin) + " (READY)\n";
  status += "  Serial Config: " + String(config.serial_config_enabled ? "ENABLED" : "DISABLED") + "\n";
  status += "\n";

  status += "═══════════════════════════════════════════════════════════════\n";

  Serial.print(status);
}

/**
 * Set WiFi credentials
 */
void setWifiCredentials(String ssid, String password)
{
  strncpy(config.wifi_ssid, ssid.c_str(), sizeof(config.wifi_ssid) - 1);
  strncpy(config.wifi_password, password.c_str(), sizeof(config.wifi_password) - 1);

  saveConfiguration();

  Serial.println("✅ WiFi credentials updated:");
  Serial.println("  SSID: " + String(config.wifi_ssid));
  Serial.println("  Password: ***SET***");
  Serial.println("  Reconnecting to WiFi...");

  // Reconnect to WiFi with new credentials
  WiFi.disconnect();
  delay(1000);
  setupWiFi();
}

/**
 * Set relay pin
 */
void setRelayPin(int pin)
{
  // Deactivate current relay pin
  digitalWrite(config.relay_pin, HIGH);

  config.relay_pin = pin;
  saveConfiguration();

  // Initialize new relay pin
  pinMode(config.relay_pin, OUTPUT);
  digitalWrite(config.relay_pin, HIGH);

  Serial.println("✅ Relay pin updated to: " + String(config.relay_pin));
}

/**
 * Set device name
 */
void setDeviceName(String name)
{
  strncpy(config.device_name, name.c_str(), sizeof(config.device_name) - 1);
  saveConfiguration();

  Serial.println("✅ Device name updated to: " + String(config.device_name));
}

/**
 * Set relay trigger duration
 */
void setRelayTriggerDuration(int duration)
{
  config.relay_trigger_duration_ms = duration;
  saveConfiguration();

  Serial.println("✅ Relay trigger duration updated to: " + String(duration) + "ms");
}

/**
 * Reset to factory defaults
 */
void resetToDefaults()
{
  Serial.println("⚠️  WARNING: This will reset all settings to factory defaults!");
  Serial.println("Type 'confirm' to proceed or any other command to cancel:");

  // Wait for confirmation
  unsigned long startTime = millis();
  String confirmation = "";

  while (millis() - startTime < 10000)
  { // 10 second timeout
    if (Serial.available())
    {
      char c = Serial.read();
      if (c == '\n' || c == '\r')
      {
        break;
      }
      confirmation += c;
    }
    delay(10);
  }

  confirmation.trim();
  if (confirmation == "confirm")
  {
    // Clear preferences
    preferences.clear();

    // Reset config to defaults
    strcpy(config.wifi_ssid, "");
    strcpy(config.wifi_password, "");
    config.relay_pin = 13;
    strcpy(config.device_name, "GateOpener");
    config.relay_trigger_duration_ms = 1000;
    config.serial_config_enabled = true;

    // Reinitialize relay pin
    pinMode(config.relay_pin, OUTPUT);
    digitalWrite(config.relay_pin, HIGH);

    Serial.println("✅ Factory reset completed!");
    Serial.println("All settings restored to defaults");
  }
  else
  {
    Serial.println("❌ Reset cancelled");
  }
}

/**
 * Setup WiFi connection with retry logic
 */
void setupWiFi()
{
  if (strlen(config.wifi_ssid) == 0)
  {
    Serial.println("No WiFi credentials configured");
    return;
  }

  Serial.println("Connecting to WiFi...");
  Serial.println("SSID: " + String(config.wifi_ssid));

  WiFi.begin(config.wifi_ssid, config.wifi_password);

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
    Serial.println("WiFi connection failed!");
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
  Serial.println("HTTP Server started on port 80");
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
  html += "<p><strong>Device Name:</strong> " + String(config.device_name) + "</p>";
  if (WiFi.status() == WL_CONNECTED)
  {
    html += "<p><strong>IP Address:</strong> " + WiFi.localIP().toString() + "</p>";
  }
  html += "<p><strong>Relay Pin:</strong> " + String(config.relay_pin) + "</p>";
  html += "<p><strong>Trigger Duration:</strong> " + String(config.relay_trigger_duration_ms) + "ms</p>";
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
  String jsonResponse = "{\"status\":\"success\",\"message\":\"Gate opening triggered\",\"duration_ms\":" + String(config.relay_trigger_duration_ms) + "}";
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
  Serial.println("Activating relay for " + String(config.relay_trigger_duration_ms) + "ms");

  // Activate relay (LOW = on for most relays)
  digitalWrite(config.relay_pin, LOW);

  // Wait for the specified duration
  delay(config.relay_trigger_duration_ms);

  // Deactivate relay (HIGH = off for most relays)
  digitalWrite(config.relay_pin, HIGH);

  Serial.println("Relay deactivated");
}