#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <NimBLEDevice.h>

// Test-friendly time wrappers. In unit tests, define UNIT_TESTING to provide overrides.
#ifndef UNIT_TESTING
static inline void sleepMs(uint32_t ms)
{
  delay(ms);
}
#endif

// Configuration structure
struct DeviceConfig
{
  char wifi_ssid[32];
  char wifi_password[64];
  int relay_pin;
  char device_name[32];
  int relay_trigger_duration_ms;
  bool serial_config_enabled;
  // Pedestrian mode configuration
  int pedestrian_open_time_ms;
  int pedestrian_close_time_ms;
};

// Global objects
WebServer server(80);
Preferences preferences;

// BLE objects/state
NimBLEServer *bleServer = nullptr;
NimBLEService *bleService = nullptr;
NimBLECharacteristic *bleControlCharacteristic = nullptr;
NimBLECharacteristic *bleStatusCharacteristic = nullptr;
bool bleAdvertisingStarted = false;
unsigned long lastBleStatusUpdateMs = 0;

// Time helpers for testability and overflow-safe comparisons
// getMillis indirection for overflow-safe math and testability
#ifndef UNIT_TESTING
static inline unsigned long getMillis()
{
  return millis();
}
#endif

static inline bool timeReached(unsigned long now, unsigned long target)
{
  return (long)(now - target) >= 0;
}

// BLE UUIDs (custom)
static const char *BLE_SERVICE_UUID = "d8b4a2d0-8c54-4f77-9a12-3c7f6b1b8a10";
static const char *BLE_CONTROL_CHAR_UUID = "d8b4a2d1-8c54-4f77-9a12-3c7f6b1b8a10";
static const char *BLE_STATUS_CHAR_UUID = "d8b4a2d2-8c54-4f77-9a12-3c7f6b1b8a10";

// Nordic UART Service (BLE UART) UUIDs
static const char *NUS_SERVICE_UUID = "6E400001-B5A3-F393-E0A9-E50E24DCCA9E";
static const char *NUS_RX_CHAR_UUID = "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"; // central -> peripheral
static const char *NUS_TX_CHAR_UUID = "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"; // peripheral -> central

// BLE UART objects
NimBLEService *nusService = nullptr;
NimBLECharacteristic *nusRxCharacteristic = nullptr;
NimBLECharacteristic *nusTxCharacteristic = nullptr;
String bleUartRxBuffer;

// Pending actions requested via BLE (avoid doing work in callback threads)
volatile bool pendingOpenRequest = false;
volatile bool pendingPedestrianRequest = false;
volatile bool pendingCancelPedRequest = false;

// Default configuration
DeviceConfig config = {
    "",           // wifi_ssid
    "",           // wifi_password
    13,           // relay_pin
    "GateOpener", // device_name
    1000,         // relay_trigger_duration_ms
    true,         // serial_config_enabled
    10000,        // pedestrian_open_time_ms (10 seconds)
    15000         // pedestrian_close_time_ms (15 seconds)
};

// Relay helpers for polarity-safe control
static inline int relayOnLevel()
{
  return HIGH; // Active-high: HIGH energizes relay
}

static inline int relayOffLevel()
{
  return LOW; // Active-high: LOW is idle
}

// Serial configuration state
String input_buffer = "";
bool config_mode = false;

// Pedestrian mode state management
bool pedestrian_mode_active = false;
unsigned long pedestrian_start_time = 0;
unsigned long pedestrian_stage2_time = 0;
unsigned long pedestrian_stage3_time = 0;

// Networking/server lifecycle state
bool http_server_started = false;
unsigned long last_wifi_reconnect_attempt_ms = 0;
const unsigned long WIFI_RECONNECT_INTERVAL_MS = 30000; // 30 seconds

// Function declarations
void setupWiFi();
void setupServer();
void handleSerial();
void handleRoot();
void handleOpen();
void handlePedestrian();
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
void setPedestrianOpenTime(int seconds);
void setPedestrianCloseTime(int seconds);
void showCurrentConfig();
void resetToDefaults();
void showStatus();
void updatePedestrianMode();
void startPedestrianMode();
void cancelPedestrianMode();
void setupBLE();
void updateBLEStatus();
void bleSendText(const String &text);
void bleSendPrompt();
// Unified CLI
enum CliChannel
{
  CLI_SERIAL = 0,
  CLI_BLE = 1
};
void handleCliCommand(String command, CliChannel channel);
void cliSend(const String &text, CliChannel channel);
void cliPrompt(CliChannel channel);
String cliBuildHelp();
String cliBuildStatus();
String cliBuildConfig();
String cliBuildMenu();
void resetToDefaultsImmediate();
// Verbose builders (shared by Serial and BLE)
String buildFullHelpText();
String buildFullStatusText();
String buildFullConfigText();

class GateServerCallbacks : public NimBLEServerCallbacks
{
  void onConnect(NimBLEServer *server) override
  {
    // Keep advertising to allow multiple centrals to see us (optional)
    NimBLEDevice::startAdvertising();
    // Send a brief welcome message and prompt over BLE UART
    cliSend("Welcome to Gate Opener CLI (" + String(config.device_name) + ")\nType 'help' for commands.\n", CLI_BLE);
    cliPrompt(CLI_BLE);
  }

  void onDisconnect(NimBLEServer *server) override
  {
    NimBLEDevice::startAdvertising();
  }
};

class ControlCharCallbacks : public NimBLECharacteristicCallbacks
{
  void onWrite(NimBLECharacteristic *characteristic) override
  {
    std::string value = characteristic->getValue();
    if (value.empty())
    {
      return;
    }
    String command = String(value.c_str());
    command.trim();
    command.toLowerCase();

    if (command == "open")
    {
      pendingOpenRequest = true;
    }
    else if (command == "pedestrian")
    {
      pendingPedestrianRequest = true;
    }
    else if (command == "cancel")
    {
      pendingCancelPedRequest = true;
    }
    else if (command == "status")
    {
      // Force immediate status update
      lastBleStatusUpdateMs = 0;
    }
  }
};

class NusRxCallbacks : public NimBLECharacteristicCallbacks
{
  void onWrite(NimBLECharacteristic *characteristic) override
  {
    std::string value = characteristic->getValue();
    if (value.empty())
    {
      return;
    }
    // Accumulate into a line-buffer; accept both \n and \r as terminators
    for (char c : value)
    {
      if (c == '\n' || c == '\r')
      {
        String line = bleUartRxBuffer;
        bleUartRxBuffer = "";
        line.trim();
        if (line.length() == 0)
        {
          continue;
        }
        // Always use unified CLI handler
        handleCliCommand(line, CLI_BLE);
        cliPrompt(CLI_BLE);
      }
      else
      {
        bleUartRxBuffer += c;
      }
    }
  }
};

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
  digitalWrite(config.relay_pin, relayOffLevel()); // Relay off initially

  Serial.println("Relay initialized on pin " + String(config.relay_pin));

  // Start BLE advertising for configuration/control discovery
  setupBLE();

  // Setup WiFi connection
  setupWiFi();

  // Setup HTTP server
  if (WiFi.status() == WL_CONNECTED)
  {
    setupServer();
    http_server_started = true;
  }

  Serial.println("Gate Opener System Ready!");
  if (WiFi.status() == WL_CONNECTED)
  {
    Serial.println("HTTP Server: http://" + WiFi.localIP().toString());
  }
  Serial.println("Serial Configuration: Type 'config' to enter configuration mode");
}

void loop()
{
  // Handle incoming HTTP requests only when server is running
  if (http_server_started)
  {
    server.handleClient();
  }

  // Manage WiFi/server lifecycle
  if (WiFi.status() == WL_CONNECTED)
  {
    if (!http_server_started)
    {
      setupServer();
      http_server_started = true;
      Serial.println("HTTP Server started after WiFi connected");
    }
  }
  else
  {
    if (http_server_started)
    {
      server.stop();
      http_server_started = false;
      Serial.println("HTTP Server stopped (WiFi disconnected)");
    }

    // Attempt reconnect if credentials exist
    if (strlen(config.wifi_ssid) > 0)
    {
      unsigned long now = getMillis();
      if (now - last_wifi_reconnect_attempt_ms >= WIFI_RECONNECT_INTERVAL_MS)
      {
        last_wifi_reconnect_attempt_ms = now;
        Serial.println("WiFi disconnected; attempting reconnect...");
        WiFi.disconnect();
        WiFi.mode(WIFI_STA);
        WiFi.begin(config.wifi_ssid, config.wifi_password);
      }
    }
  }

  // Handle serial communication
  if (config.serial_config_enabled)
  {
    handleSerial();
  }

  // Update pedestrian mode timers
  if (pedestrian_mode_active)
  {
    updatePedestrianMode();
  }

  // Periodically update BLE status characteristic
  updateBLEStatus();

  // Service pending BLE requests in the main loop context
  if (pendingOpenRequest)
  {
    pendingOpenRequest = false;
    if (pedestrian_mode_active)
    {
      cancelPedestrianMode();
    }
    triggerRelay();
  }

  if (pendingPedestrianRequest)
  {
    pendingPedestrianRequest = false;
    if (pedestrian_mode_active)
    {
      cancelPedestrianMode();
    }
    startPedestrianMode();
  }

  if (pendingCancelPedRequest)
  {
    pendingCancelPedRequest = false;
    cancelPedestrianMode();
  }

  // Small delay to prevent watchdog issues
  sleepMs(10);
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
  config.wifi_ssid[sizeof(config.wifi_ssid) - 1] = '\0';
  config.wifi_password[sizeof(config.wifi_password) - 1] = '\0';

  // Load other settings
  config.relay_pin = preferences.getInt("relay_pin", 13);
  config.relay_trigger_duration_ms = preferences.getInt("relay_duration", 1000);
  config.serial_config_enabled = preferences.getBool("serial_config_enabled", true);

  String saved_name = preferences.getString("device_name", "GateOpener");
  strncpy(config.device_name, saved_name.c_str(), sizeof(config.device_name) - 1);
  config.device_name[sizeof(config.device_name) - 1] = '\0';

  // Load pedestrian mode settings
  config.pedestrian_open_time_ms = preferences.getInt("pedestrian_open_time", 10000);
  config.pedestrian_close_time_ms = preferences.getInt("pedestrian_close_time", 15000);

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

  // Save pedestrian mode settings
  preferences.putInt("pedestrian_open_time", config.pedestrian_open_time_ms);
  preferences.putInt("pedestrian_close_time", config.pedestrian_close_time_ms);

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
        handleCliCommand(input_buffer, CLI_SERIAL);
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
  Serial.print(cliBuildMenu());
}

/**
 * Process serial commands
 */
void processSerialCommand(String command)
{
  command.trim();
  command.toLowerCase();

  Serial.println("> " + command);
  handleCliCommand(command, CLI_SERIAL);
  Serial.print("\nEnter command (or 'menu' for options): ");
}

/**
 * Show detailed help for all commands
 */
void showHelp()
{
  Serial.print(buildFullHelpText());
}

/**
 * Show current configuration
 */
void showCurrentConfig()
{
  Serial.print(buildFullConfigText());
}

/**
 * Show system status
 */
void showStatus()
{
  Serial.print(buildFullStatusText());
}

/**
 * Set WiFi credentials
 */
void setWifiCredentials(String ssid, String password)
{
  strncpy(config.wifi_ssid, ssid.c_str(), sizeof(config.wifi_ssid) - 1);
  config.wifi_ssid[sizeof(config.wifi_ssid) - 1] = '\0';
  strncpy(config.wifi_password, password.c_str(), sizeof(config.wifi_password) - 1);
  config.wifi_password[sizeof(config.wifi_password) - 1] = '\0';

  saveConfiguration();

  Serial.println("✅ WiFi credentials updated:");
  Serial.println("  SSID: " + String(config.wifi_ssid));
  Serial.println("  Password: ***SET***");
  Serial.println("  Reconnecting to WiFi...");

  // Reconnect to WiFi with new credentials
  WiFi.disconnect();
  sleepMs(1000);
  setupWiFi();
}

/**
 * Set relay pin
 */
void setRelayPin(int pin)
{
  // Deactivate current relay pin
  digitalWrite(config.relay_pin, relayOffLevel());

  config.relay_pin = pin;
  saveConfiguration();

  // Initialize new relay pin
  pinMode(config.relay_pin, OUTPUT);
  digitalWrite(config.relay_pin, relayOffLevel());

  Serial.println("✅ Relay pin updated to: " + String(config.relay_pin));
}

/**
 * Set device name
 */
void setDeviceName(String name)
{
  strncpy(config.device_name, name.c_str(), sizeof(config.device_name) - 1);
  config.device_name[sizeof(config.device_name) - 1] = '\0';
  saveConfiguration();

  Serial.println("✅ Device name updated to: " + String(config.device_name));

  // Update BLE device name and restart advertising with new name
  if (bleServer != nullptr)
  {
    NimBLEDevice::setDeviceName(config.device_name);
    if (NimBLEDevice::getAdvertising()->isAdvertising())
    {
      NimBLEDevice::getAdvertising()->stop();
    }
    NimBLEDevice::getAdvertising()->start();
  }

  // Update WiFi hostname (applies on next WiFi init or reconnect)
  if (WiFi.getMode() != WIFI_OFF)
  {
    // If connected, reapply hostname and reconnect to take effect
    WiFi.setHostname(config.device_name);
    if (WiFi.status() == WL_CONNECTED)
    {
      WiFi.disconnect();
      sleepMs(500);
      setupWiFi();
    }
  }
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
 * Set pedestrian mode open time
 */
void setPedestrianOpenTime(int seconds)
{
  config.pedestrian_open_time_ms = seconds * 1000; // Convert to milliseconds
  saveConfiguration();

  Serial.println("✅ Pedestrian open time updated to: " + String(seconds) + " seconds");
}

/**
 * Set pedestrian mode close time
 */
void setPedestrianCloseTime(int seconds)
{
  config.pedestrian_close_time_ms = seconds * 1000; // Convert to milliseconds
  saveConfiguration();

  Serial.println("✅ Pedestrian close time updated to: " + String(seconds) + " seconds");
}

/**
 * Reset to factory defaults
 */
void resetToDefaults()
{
  Serial.println("⚠️  WARNING: This will reset all settings to factory defaults!");
  Serial.println("Type 'confirm' to proceed or any other command to cancel:");

  // Wait for confirmation
  unsigned long startTime = getMillis();
  String confirmation = "";

  while (getMillis() - startTime < 10000)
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
    sleepMs(10);
  }

  confirmation.trim();
  if (confirmation == "confirm")
  {
    // Cancel any active pedestrian mode
    if (pedestrian_mode_active)
    {
      cancelPedestrianMode();
    }

    // Clear preferences
    preferences.clear();

    // Reset config to defaults
    strcpy(config.wifi_ssid, "");
    strcpy(config.wifi_password, "");
    config.relay_pin = 13;
    strcpy(config.device_name, "GateOpener");
    config.relay_trigger_duration_ms = 1000;
    config.serial_config_enabled = true;
    config.pedestrian_open_time_ms = 10000;  // 10 seconds
    config.pedestrian_close_time_ms = 15000; // 15 seconds

    // Reinitialize relay pin
    pinMode(config.relay_pin, OUTPUT);
    digitalWrite(config.relay_pin, relayOffLevel());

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
    // Ensure WiFi stack is off to avoid LWIP usage without a netif
    WiFi.mode(WIFI_OFF);
    return;
  }

  Serial.println("Connecting to WiFi...");
  Serial.println("SSID: " + String(config.wifi_ssid));
  WiFi.mode(WIFI_STA);
  // Ensure WiFi hostname follows current device name
  WiFi.setHostname(config.device_name);
  WiFi.begin(config.wifi_ssid, config.wifi_password);

  int attempts = 0;
  const int MAX_ATTEMPTS = 20;

  while (WiFi.status() != WL_CONNECTED && attempts < MAX_ATTEMPTS)
  {
    sleepMs(1000);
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
 * Initialize BLE, create service and characteristics, and start advertising
 */
void setupBLE()
{
  // Initialize BLE with the current device name
  NimBLEDevice::init(config.device_name);
  NimBLEDevice::setDeviceName(config.device_name);
  NimBLEDevice::setPower(ESP_PWR_LVL_P3); // Moderate TX power

  bleServer = NimBLEDevice::createServer();
  bleServer->setCallbacks(new GateServerCallbacks());

  bleService = bleServer->createService(BLE_SERVICE_UUID);

  bleControlCharacteristic = bleService->createCharacteristic(
      BLE_CONTROL_CHAR_UUID,
      NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  bleControlCharacteristic->setCallbacks(new ControlCharCallbacks());

  bleStatusCharacteristic = bleService->createCharacteristic(
      BLE_STATUS_CHAR_UUID,
      NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);

  // Initial status value
  bleStatusCharacteristic->setValue("{\"status\":\"boot\"}");

  bleService->start();

  // Setup Nordic UART Service (NUS)
  nusService = bleServer->createService(NUS_SERVICE_UUID);
  nusRxCharacteristic = nusService->createCharacteristic(
      NUS_RX_CHAR_UUID,
      NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  nusRxCharacteristic->setCallbacks(new NusRxCallbacks());
  nusTxCharacteristic = nusService->createCharacteristic(
      NUS_TX_CHAR_UUID,
      NIMBLE_PROPERTY::NOTIFY | NIMBLE_PROPERTY::READ);
  nusService->start();

  NimBLEAdvertising *advertising = NimBLEDevice::getAdvertising();
  advertising->addServiceUUID(BLE_SERVICE_UUID);
  advertising->addServiceUUID(NUS_SERVICE_UUID);
  advertising->setScanResponse(true);
  advertising->setName(config.device_name);
  advertising->start();
  bleAdvertisingStarted = true;

  Serial.println("BLE advertising started as '" + String(config.device_name) + "'");
}

/**
 * Update BLE status characteristic periodically and notify subscribers
 */
void updateBLEStatus()
{
  if (!bleStatusCharacteristic)
  {
    return;
  }

  const unsigned long STATUS_INTERVAL_MS = 2000;
  unsigned long now = getMillis();
  if (now - lastBleStatusUpdateMs < STATUS_INTERVAL_MS)
  {
    return;
  }
  lastBleStatusUpdateMs = now;

  // Build a small JSON status payload
  String json = "{";
  json += "\"uptime_s\":" + String(now / 1000) + ",";
  bool wifiConnected = (WiFi.status() == WL_CONNECTED);
  json += "\"wifi\":\"" + String(wifiConnected ? "CONNECTED" : "DISCONNECTED") + "\",";
  if (wifiConnected)
  {
    json += "\"ip\":\"" + WiFi.localIP().toString() + "\",";
    json += "\"rssi\":" + String(WiFi.RSSI()) + ",";
  }
  json += "\"pedestrian\":\"" + String(pedestrian_mode_active ? "ACTIVE" : "INACTIVE") + "\",";
  json += "\"relay_pin\":" + String(config.relay_pin) + ",";
  json += "\"name\":\"" + String(config.device_name) + "\"";
  json += "}";

  bleStatusCharacteristic->setValue(json.c_str());
  bleStatusCharacteristic->notify();
}
// Unified CLI helpers and handler
void cliSend(const String &text, CliChannel channel)
{
  if (channel == CLI_SERIAL)
  {
    Serial.print(text);
  }
  else
  {
    bleSendText(text);
  }
}

void cliPrompt(CliChannel channel)
{
  if (channel == CLI_SERIAL)
  {
    Serial.print("> ");
  }
  else
  {
    bleSendPrompt();
  }
}

void handleCliCommand(String command, CliChannel channel)
{
  String cmd = command;
  cmd.trim();
  String lower = cmd;
  lower.toLowerCase();

  if (lower.startsWith("set_wifi ") || lower.startsWith("wifi "))
  {
    // Support colon-delimited form to allow spaces in SSID: set_wifi <ssid>:<password>
    // Also keep legacy space-delimited form: set_wifi <ssid> <password>
    int cmdLen = lower.startsWith("set_wifi ") ? 9 : 5;
    String args = cmd.substring(cmdLen);
    args.trim();
    int colonPos = args.indexOf(':');
    if (colonPos >= 0)
    {
      String ssid = args.substring(0, colonPos);
      String password = args.substring(colonPos + 1);
      setWifiCredentials(ssid, password);
      cliSend("OK: set_wifi\n", channel);
    }
    else
    {
      int firstSpace = args.indexOf(' ');
      if (firstSpace > 0)
      {
        String ssid = args.substring(0, firstSpace);
        String password = args.substring(firstSpace + 1);
        setWifiCredentials(ssid, password);
        cliSend("OK: set_wifi\n", channel);
      }
      else
      {
        cliSend("Usage: set_wifi <ssid>:<password>  or  set_wifi <ssid> <password>\n", channel);
      }
    }
  }
  else if (lower.startsWith("set_relay_pin ") || lower.startsWith("relay_pin "))
  {
    int cmdLen = lower.startsWith("set_relay_pin ") ? 14 : 10;
    int pin = cmd.substring(cmdLen).toInt();
    if (pin > 0 && pin <= 40)
    {
      setRelayPin(pin);
      cliSend("OK: set_relay_pin\n", channel);
    }
    else
    {
      cliSend("ERROR: Pin must be between 1-40\n", channel);
    }
  }
  else if (lower.startsWith("set_device_name ") || lower.startsWith("device_name "))
  {
    int cmdLen = lower.startsWith("set_device_name ") ? 16 : 12;
    String name = cmd.substring(cmdLen);
    if (name.length() > 0 && name.length() <= 31)
    {
      setDeviceName(name);
      cliSend("OK: set_device_name\n", channel);
    }
    else
    {
      cliSend("ERROR: Device name must be 1-31 characters\n", channel);
    }
  }
  // relay_active_high is fixed; no CLI for polarity
  else if (lower.startsWith("set_duration ") || lower.startsWith("duration "))
  {
    int cmdLen = lower.startsWith("set_duration ") ? 13 : 9;
    int duration = cmd.substring(cmdLen).toInt();
    if (duration > 0 && duration <= 10000)
    {
      setRelayTriggerDuration(duration);
      cliSend("OK: set_duration\n", channel);
    }
    else
    {
      cliSend("ERROR: Duration must be between 1-10000ms\n", channel);
    }
  }
  else if (lower.startsWith("set_pedestrian_open ") || lower.startsWith("pedestrian_open "))
  {
    int cmdLen = lower.startsWith("set_pedestrian_open ") ? 21 : 16;
    int seconds = cmd.substring(cmdLen).toInt();
    if (seconds > 0)
    {
      setPedestrianOpenTime(seconds);
      cliSend("OK: set_pedestrian_open\n", channel);
    }
    else
    {
      cliSend("ERROR: Open time must be > 0s\n", channel);
    }
  }
  else if (lower.startsWith("set_pedestrian_close ") || lower.startsWith("pedestrian_close "))
  {
    int cmdLen = lower.startsWith("set_pedestrian_close ") ? 22 : 17;
    int seconds = cmd.substring(cmdLen).toInt();
    if (seconds > 0)
    {
      setPedestrianCloseTime(seconds);
      cliSend("OK: set_pedestrian_close\n", channel);
    }
    else
    {
      cliSend("ERROR: Close time must be > 0s\n", channel);
    }
  }
  else if (lower == "test")
  {
    pendingOpenRequest = true;
    cliSend("Testing relay...\n", channel);
  }
  else if (lower == "pedestrian_test")
  {
    pendingPedestrianRequest = true;
    cliSend("Testing pedestrian mode...\n", channel);
  }
  else if (lower == "reset")
  {
    if (channel == CLI_SERIAL)
    {
      resetToDefaults();
    }
    else
    {
      resetToDefaultsImmediate();
      cliSend("Factory defaults restored.\n", channel);
    }
  }
  else if (lower == "open")
  {
    pendingOpenRequest = true;
    cliSend("OK: open\n", channel);
  }
  else if (lower == "pedestrian")
  {
    pendingPedestrianRequest = true;
    cliSend("OK: pedestrian\n", channel);
  }
  else if (lower == "cancel")
  {
    pendingCancelPedRequest = true;
    cliSend("OK: cancel\n", channel);
  }
  else if (lower == "status")
  {
    lastBleStatusUpdateMs = 0; // for BLE JSON
    cliSend(buildFullStatusText(), channel);
  }
  else if (lower == "config")
  {
    cliSend(buildFullConfigText(), channel);
  }
  else if (lower == "help")
  {
    cliSend(buildFullHelpText(), channel);
  }
  else if (lower == "menu")
  {
    cliSend(cliBuildMenu(), channel);
  }
  else if (lower == "exit" && channel == CLI_SERIAL)
  {
    Serial.println("Configuration session ended");
    Serial.println("Device will continue running with current settings");
  }
  else if (cmd.length() > 0)
  {
    cliSend("Unknown command.\n", channel);
    cliSend(cliBuildHelp(), channel);
  }
}

/**
 * Helper: send text over BLE UART (TX characteristic), chunked to 180 bytes
 */
void bleSendText(const String &text)
{
  if (!nusTxCharacteristic)
  {
    return;
  }
  const size_t mtuLimit = 180; // safe chunk size for most centrals
  size_t offset = 0;
  while (offset < text.length())
  {
    size_t len = std::min(mtuLimit, text.length() - offset);
    std::string chunk(text.c_str() + offset, text.c_str() + offset + len);
    nusTxCharacteristic->setValue(chunk);
    nusTxCharacteristic->notify();
    offset += len;
    sleepMs(2);
  }
}

/**
 * Helper: send a shell-like prompt over BLE UART
 */
void bleSendPrompt()
{
  bleSendText("> ");
}

/** Build help text for CLI */
String cliBuildHelp()
{
  // Keep the short variant for quick reference
  String s;
  s += "\nCommands:\n";
  s += "  help|menu         Show this help\n";
  s += "  status            Show system status\n";
  s += "  config            Show current config\n";
  s += "  open              Trigger gate open\n";
  s += "  pedestrian        Start pedestrian mode\n";
  s += "  cancel            Cancel pedestrian mode\n\n";
  // Polarity is fixed to ACTIVE_HIGH
  return s;
}

/** Build status text similar to serial showStatus() */
String cliBuildStatus()
{
  // Keep a compact status for quick checks if needed elsewhere
  String s;
  s += "\nStatus:\n";
  s += "  Uptime: " + String(getMillis() / 1000) + " s\n";
  if (WiFi.status() == WL_CONNECTED)
  {
    s += "  WiFi: CONNECTED\n";
    s += "  SSID: " + WiFi.SSID() + "\n";
    s += "  IP: " + WiFi.localIP().toString() + "\n";
    s += "  RSSI: " + String(WiFi.RSSI()) + " dBm\n";
  }
  else
  {
    s += "  WiFi: DISCONNECTED\n";
  }
  s += "  Relay Pin: " + String(config.relay_pin) + "\n";
  s += "  Relay Polarity: ACTIVE_HIGH\n";
  s += "  Pedestrian: " + String(pedestrian_mode_active ? "ACTIVE" : "INACTIVE") + "\n\n";
  return s;
}

/** Build config text similar to serial showCurrentConfig() */
String cliBuildConfig()
{
  // Keep a compact config for quick checks if needed elsewhere
  String s;
  s += "\nConfiguration:\n";
  s += "  Name: " + String(config.device_name) + "\n";
  s += "  WiFi SSID: " + String(config.wifi_ssid) + "\n";
  s += "  WiFi Password: " + String(strlen(config.wifi_password) ? "***SET***" : "NOT SET") + "\n";
  s += "  Relay Pin: " + String(config.relay_pin) + "\n";
  s += "  Relay Polarity: ACTIVE_HIGH\n";
  s += "  Trigger Duration: " + String(config.relay_trigger_duration_ms) + " ms\n";
  s += "  Ped Open: " + String(config.pedestrian_open_time_ms / 1000) + " s\n";
  s += "  Ped Close: " + String(config.pedestrian_close_time_ms / 1000) + " s\n\n";
  return s;
}

/** Build menu text mirroring showSerialMenu() */
String cliBuildMenu()
{
  String menu;
  menu += "\n";
  menu += "GATE OPENER CONFIGURATION\n";
  menu += "========================================\n";
  menu += "Available Commands:\n";
  menu += "  set_wifi <ssid> <password>    - Set WiFi\n";
  menu += "  set_relay_pin <pin>           - Set relay pin\n";
  // Polarity is fixed to ACTIVE_HIGH
  menu += "  set_device_name <name>        - Set name\n";
  menu += "  set_duration <ms>             - Set trigger duration\n";
  menu += "  set_pedestrian_open <s>       - Set open time\n";
  menu += "  set_pedestrian_close <s>      - Set close time\n";
  menu += "  config                    - Show config\n";
  menu += "  test                      - Test relay\n";
  menu += "  pedestrian_test           - Test ped. mode\n";
  menu += "  reset                     - Reset to defaults\n";
  menu += "  help                      - Show help\n";
  menu += "  status                    - Show status\n\n";
  return menu;
}

/** Immediate reset to defaults (non-interactive) for BLE CLI */
void resetToDefaultsImmediate()
{
  // Cancel any active pedestrian mode
  if (pedestrian_mode_active)
  {
    cancelPedestrianMode();
  }

  // Clear preferences
  preferences.clear();

  // Reset config to defaults
  strcpy(config.wifi_ssid, "");
  strcpy(config.wifi_password, "");
  config.relay_pin = 13;
  strcpy(config.device_name, "GateOpener");
  config.relay_trigger_duration_ms = 1000;
  config.serial_config_enabled = true;
  config.pedestrian_open_time_ms = 10000;  // 10 seconds
  config.pedestrian_close_time_ms = 15000; // 15 seconds

  // Reinitialize relay pin
  pinMode(config.relay_pin, OUTPUT);
  digitalWrite(config.relay_pin, relayOffLevel());

  saveConfiguration();
}

// =========================
// Shared full-text builders
// =========================
String buildFullHelpText()
{
  String help = "\n";
  help += "═══════════════════════════════════════════════════════════════\n";
  help += "                    COMMAND REFERENCE\n";
  help += "═══════════════════════════════════════════════════════════════\n\n";

  help += "🔧 CONFIGURATION COMMANDS:\n";
  help += "───────────────────────────────────────────────────────────────\n";
  help += "set_wifi <ssid> <password>\n";
  help += "  Sets WiFi network credentials. Supports spaces in SSID using colon delimiter.\n";
  help += "  Examples:\n";
  help += "    set_wifi MyNetwork MyPassword123\n";
  help += "    set_wifi My Home WiFi:SuperSecretPass\n\n";

  help += "set_relay_pin <pin>\n";
  help += "  Sets the GPIO pin for the relay (1-40)\n";
  help += "  Example: set_relay_pin 13\n\n";

  // Polarity is fixed to ACTIVE_HIGH

  help += "set_device_name <name>\n";
  help += "  Sets the device name (1-31 characters)\n";
  help += "  Example: set_device_name MyGateOpener\n\n";

  help += "set_duration <milliseconds>\n";
  help += "  Sets relay trigger duration (1-10000ms)\n";
  help += "  Example: set_duration 1500\n\n";

  help += "🚶 PEDESTRIAN MODE COMMANDS:\n";
  help += "───────────────────────────────────────────────────────────────\n";
  help += "set_pedestrian_open <seconds>\n";
  help += "  Sets pedestrian mode open time (seconds)\n";
  help += "  Example: set_pedestrian_open 10\n\n";

  help += "set_pedestrian_close <seconds>\n";
  help += "  Sets pedestrian mode close time (seconds)\n";
  help += "  Example: set_pedestrian_close 15\n\n";

  help += "📊 INFORMATION COMMANDS:\n";
  help += "───────────────────────────────────────────────────────────────\n";
  help += "config\n";
  help += "  Shows current configuration settings\n\n";

  help += "status\n";
  help += "  Shows system status (WiFi, IP, etc.)\n\n";
  help += "open\n";
  help += "  Trigger gate open\n\n";

  help += "help\n";
  help += "  Shows this help information\n\n";

  help += "🧪 TESTING COMMANDS:\n";
  help += "───────────────────────────────────────────────────────────────\n";
  help += "test\n";
  help += "  Tests the relay by triggering it once\n\n";

  help += "pedestrian_test\n";
  help += "  Tests the pedestrian mode sequence\n\n";

  help += "🔄 SYSTEM COMMANDS:\n";
  help += "───────────────────────────────────────────────────────────────\n";
  help += "reset\n";
  help += "  Resets all settings to factory defaults\n\n";

  help += "menu\n";
  help += "  Shows the main menu\n\n";

  help += "exit\n";
  help += "  Exits configuration mode (device continues running)\n\n";

  help += "═══════════════════════════════════════════════════════════════\n";
  return help;
}

String buildFullConfigText()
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
  config_info += "  Polarity: ACTIVE_HIGH\n";
  config_info += "  Trigger Duration: " + String(config.relay_trigger_duration_ms) + "ms\n\n";

  config_info += "🚶 Pedestrian Mode Settings:\n";
  config_info += "  Open Time: " + String(config.pedestrian_open_time_ms / 1000) + " seconds\n";
  config_info += "  Close Time: " + String(config.pedestrian_close_time_ms / 1000) + " seconds\n";
  config_info += "  Status: " + String(pedestrian_mode_active ? "ACTIVE" : "INACTIVE") + "\n";
  if (pedestrian_mode_active)
  {
    unsigned long elapsed = (getMillis() - pedestrian_start_time) / 1000;
    config_info += "  Elapsed Time: " + String(elapsed) + " seconds\n";
  }
  config_info += "\n";

  config_info += "📱 Device Settings:\n";
  config_info += "  Name: " + String(config.device_name) + "\n";
  config_info += "  Serial Config: " + String(config.serial_config_enabled ? "ENABLED" : "DISABLED") + "\n";
  config_info += "\n";

  config_info += "═══════════════════════════════════════════════════════════════\n";
  return config_info;
}

String buildFullStatusText()
{
  String status = "\n";
  status += "═══════════════════════════════════════════════════════════════\n";
  status += "                      SYSTEM STATUS\n";
  status += "═══════════════════════════════════════════════════════════════\n\n";

  status += "🖥️  System Info:\n";
  status += "  Uptime: " + String(getMillis() / 1000) + " seconds\n";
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
  status += "  Relay Polarity: ACTIVE_HIGH\n";
  status += "  Serial Config: " + String(config.serial_config_enabled ? "ENABLED" : "DISABLED") + "\n";
  status += "\n";

  status += "🚶 Pedestrian Mode Status:\n";
  status += "  Status: " + String(pedestrian_mode_active ? "ACTIVE" : "INACTIVE") + "\n";
  if (pedestrian_mode_active)
  {
    unsigned long elapsed = (getMillis() - pedestrian_start_time) / 1000;
    status += "  Elapsed Time: " + String(elapsed) + " seconds\n";
    status += "  Open Time: " + String(config.pedestrian_open_time_ms / 1000) + "s\n";
    status += "  Close Time: " + String(config.pedestrian_close_time_ms / 1000) + "s\n";

    // Show next stage info
    if (pedestrian_stage2_time > 0)
    {
      unsigned long timeToStage2 = (pedestrian_stage2_time - getMillis()) / 1000;
      status += "  Next Stage: Stop opening in " + String(timeToStage2) + "s\n";
    }
    else if (pedestrian_stage3_time > 0)
    {
      unsigned long timeToStage3 = (pedestrian_stage3_time - getMillis()) / 1000;
      status += "  Next Stage: Close garage in " + String(timeToStage3) + "s\n";
    }
  }
  status += "\n";

  status += "═══════════════════════════════════════════════════════════════\n";
  return status;
}

/**
 * Setup HTTP server routes and handlers
 */
void setupServer()
{
  // Define server routes
  server.on("/", HTTP_GET, handleRoot);
  server.on("/open", HTTP_GET, handleOpen);
  server.on("/pedestrian", HTTP_GET, handlePedestrian);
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
  server.sendHeader("Connection", "close");
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/html", "");

  server.sendContent("<!DOCTYPE html><html><head>");
  server.sendContent("<title>Gate Opener Control</title>");
  server.sendContent("<meta name='viewport' content='width=device-width, initial-scale=1'>");
  server.sendContent("<style>");
  server.sendContent("body { font-family: Arial, sans-serif; margin: 40px; text-align: center; }");
  server.sendContent(".button { background-color: #4CAF50; color: white; padding: 15px 32px; text-decoration: none; font-size: 16px; margin: 4px 2px; cursor: pointer; border: none; border-radius: 4px; }");
  server.sendContent(".button:hover { background-color: #45a049; }");
  server.sendContent(".button:disabled { background-color: #cccccc; cursor: not-allowed; }");
  server.sendContent(".pedestrian-button { background-color: #2196F3; }");
  server.sendContent(".pedestrian-button:hover { background-color: #1976D2; }");
  server.sendContent(".pedestrian-button:disabled { background-color: #cccccc; }");
  server.sendContent(".status { margin: 20px 0; padding: 10px; background-color: #f0f0f0; border-radius: 4px; }");
  server.sendContent(".pedestrian-status { margin: 10px 0; padding: 10px; background-color: #e3f2fd; border-radius: 4px; }");
  server.sendContent(".notice { margin: 10px 0; padding: 10px; background-color: #e8f5e9; border: 1px solid #c8e6c9; color: #2e7d32; border-radius: 4px; opacity: 0; transition: opacity 0.4s ease; }");
  server.sendContent(".notice.show { opacity: 1; }");
  server.sendContent("</style></head><body>");

  server.sendContent("<h1>Gate Opener Control</h1>");
  server.sendContent("<div class='status'>");
  server.sendContent("<p><strong>Status:</strong> Ready</p>");
  server.sendContent("<p><strong>Device Name:</strong> ");
  server.sendContent(String(config.device_name));
  server.sendContent("</p>");
  if (WiFi.status() == WL_CONNECTED)
  {
    server.sendContent("<p><strong>IP Address:</strong> ");
    server.sendContent(WiFi.localIP().toString());
    server.sendContent("</p>");
  }
  server.sendContent("<p><strong>Relay Pin:</strong> ");
  server.sendContent(String(config.relay_pin));
  server.sendContent("</p>");
  server.sendContent("<p><strong>Trigger Duration:</strong> ");
  server.sendContent(String(config.relay_trigger_duration_ms));
  server.sendContent("ms</p>");
  server.sendContent("</div>");

  // Confirmation notice container
  server.sendContent("<div id='notice' class='notice' style='display:none'></div>");

  // Pedestrian mode status
  if (pedestrian_mode_active)
  {
    unsigned long elapsed = (getMillis() - pedestrian_start_time) / 1000;
    server.sendContent("<div class='pedestrian-status'>");
    server.sendContent("<p><strong>🚶 Pedestrian Mode:</strong> ACTIVE</p>");
    server.sendContent("<p><strong>Elapsed Time:</strong> ");
    server.sendContent(String(elapsed));
    server.sendContent(" seconds</p>");
    server.sendContent("<p><strong>Open Time:</strong> ");
    server.sendContent(String(config.pedestrian_open_time_ms / 1000));
    server.sendContent("s</p>");
    server.sendContent("<p><strong>Close Time:</strong> ");
    server.sendContent(String(config.pedestrian_close_time_ms / 1000));
    server.sendContent("s</p>");
    server.sendContent("</div>");
  }

  {
    String btn;
    btn.reserve(128);
    btn = "<button class='button' onclick='openGate()'";
    if (pedestrian_mode_active)
      btn += " disabled";
    btn += ">Open Gate</button>\n";
    server.sendContent(btn);
  }
  {
    String btn;
    btn.reserve(160);
    btn = "<button class='button pedestrian-button' onclick='pedestrianMode()'";
    if (pedestrian_mode_active)
      btn += " disabled";
    btn += ">Pedestrian Mode</button>\n";
    server.sendContent(btn);
  }

  server.sendContent("<script>");
  server.sendContent("function showNotice(msg) { var n = document.getElementById('notice'); n.textContent = msg; n.style.display = 'block'; n.classList.add('show'); setTimeout(function(){ n.classList.remove('show'); setTimeout(function(){ n.style.display='none'; n.textContent=''; }, 400); }, 10000); }");
  server.sendContent("function openGate() { fetch('/open').then(function(){ showNotice('Gate opening triggered!'); }).catch(function(error){ showNotice('Error: ' + error); }); }");
  server.sendContent("function pedestrianMode() { fetch('/pedestrian').then(function(){ showNotice('Pedestrian mode activated!'); }).catch(function(error){ showNotice('Error: ' + error); }); }");
  if (pedestrian_mode_active)
  {
    server.sendContent("setTimeout(function() { location.reload(); }, 2000);");
  }
  server.sendContent("</script></body></html>");

  // Finalize chunked response
  server.sendContent("");
}

/**
 * Handle /open endpoint - triggers the relay
 */
void handleOpen()
{
  Serial.println("Gate open request received!");

  // Cancel any active pedestrian mode
  if (pedestrian_mode_active)
  {
    cancelPedestrianMode();
  }

  // Trigger the relay
  triggerRelay();

  // Send JSON response
  String jsonResponse = "{\"status\":\"success\",\"message\":\"Gate opening triggered\",\"duration_ms\":" + String(config.relay_trigger_duration_ms) + "}";
  server.send(200, "application/json", jsonResponse);
}

/**
 * Handle /pedestrian endpoint - triggers the 3-stage pedestrian sequence
 */
void handlePedestrian()
{
  Serial.println("Pedestrian mode request received!");

  // Cancel any active pedestrian mode or open command
  if (pedestrian_mode_active)
  {
    cancelPedestrianMode();
  }

  // Start pedestrian mode
  startPedestrianMode();

  // Send JSON response
  String jsonResponse = "{\"status\":\"success\",\"message\":\"Pedestrian mode activated\",\"open_time_ms\":" + String(config.pedestrian_open_time_ms) + ",\"close_time_ms\":" + String(config.pedestrian_close_time_ms) + "}";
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

  // Activate relay (respect polarity)
  digitalWrite(config.relay_pin, relayOnLevel());

  // Wait for the specified duration
  sleepMs((uint32_t)config.relay_trigger_duration_ms);

  // Deactivate relay (respect polarity)
  digitalWrite(config.relay_pin, relayOffLevel());

  Serial.println("Relay deactivated");
}

/**
 * Start pedestrian mode sequence
 */
void startPedestrianMode()
{
  Serial.println("🚶 Starting pedestrian mode sequence");

  // Set initial state
  pedestrian_mode_active = true;
  pedestrian_start_time = millis();
  pedestrian_stage2_time = pedestrian_start_time + config.pedestrian_open_time_ms;
  pedestrian_stage3_time = pedestrian_start_time + config.pedestrian_open_time_ms + config.pedestrian_close_time_ms;

  // Stage 1: Trigger relay to open garage
  Serial.println("Stage 1: Opening garage...");
  triggerRelay();

  Serial.println("Pedestrian mode active - Stage 2 in " + String(config.pedestrian_open_time_ms / 1000) + "s, Stage 3 in " + String((config.pedestrian_open_time_ms + config.pedestrian_close_time_ms) / 1000) + "s");
}

/**
 * Cancel pedestrian mode sequence
 */
void cancelPedestrianMode()
{
  if (pedestrian_mode_active)
  {
    Serial.println("🚫 Cancelling pedestrian mode sequence");
    pedestrian_mode_active = false;
    pedestrian_start_time = 0;
    pedestrian_stage2_time = 0;
    pedestrian_stage3_time = 0;
  }
}

/**
 * Update pedestrian mode timers and execute stages
 */
void updatePedestrianMode()
{
  unsigned long current_time = millis();

  // Check for stage 2 (stop opening mid-way)
  if (pedestrian_stage2_time > 0 && current_time >= pedestrian_stage2_time)
  {
    Serial.println("Stage 2: Stopping garage opening...");
    triggerRelay();
    pedestrian_stage2_time = 0; // Mark as completed
  }

  // Check for stage 3 (close garage)
  if (pedestrian_stage3_time > 0 && current_time >= pedestrian_stage3_time)
  {
    Serial.println("Stage 3: Closing garage...");
    triggerRelay();
    pedestrian_stage3_time = 0; // Mark as completed

    // Complete the sequence
    Serial.println("✅ Pedestrian mode sequence completed");
    pedestrian_mode_active = false;
    pedestrian_start_time = 0;
  }
}