# Gate Opener (ESP32) with Serial, BLE UART, and HTTP Control

A comprehensive ESP32-based gate opener system with serial monitor configuration interface, BLE UART CLI, and HTTP web control.

## 🏆 Features

- **🔧 Serial Configuration Interface**: Terminal-like menu system for easy device configuration via serial monitor
- **🌐 HTTP Web Control**: Web interface for remote gate control
- **📶 BLE UART CLI**: Nordic UART Service (NUS) for wireless CLI over BLE
- **💾 Persistent Configuration**: Settings saved to ESP32's non-volatile storage
- **📱 Configurable Parameters**: WiFi credentials, relay settings, device name, and more
- **🧪 Built-in Testing**: Relay testing and system diagnostics
- **🔄 Factory Reset**: Easy restoration to default settings
- **🔌 Universal Compatibility**: Works on all ESP32 variants including ESP32-S3

## 🚀 Quick Start

### Hardware Requirements
- ESP32-S3 development board (or any ESP32 variant)
- Relay module (connected to GPIO pin 13 by default)
- Power supply for ESP32 and relay

### Software Setup
1. Install PlatformIO
2. Clone this repository
3. Connect your ESP32-S3 board
4. Build and upload the code

```bash
pio run --target upload
```

### Optional: Run tests

```bash
pio test
```

## 📱 Serial Configuration

### Connecting via Serial Monitor
1. Power on the device
2. Open the serial monitor at 115200 baud rate
3. Type `config` to enter configuration mode
4. The configuration menu will appear with available commands

### Available Commands

#### 🔧 Configuration Commands
- `wifi <ssid> <password>` - Set WiFi network credentials
- `relay_pin <pin>` - Set the GPIO pin for the relay (1-40)
- `device_name <name>` - Set the device name (1-31 characters)
- `duration <milliseconds>` - Set relay trigger duration (1-10000ms)

#### 📊 Information Commands
- `config` - Show current configuration settings
- `status` - Show system status (WiFi, IP, etc.)
- `help` - Show detailed help information

#### 🧪 Testing Commands
- `test` - Test the relay by triggering it once

#### 🔄 System Commands
- `reset` - Reset all settings to factory defaults
- `menu` - Show the main menu
- `exit` - Exit configuration mode

### Example Configuration Session

```
Gate Opener Configuration System Starting...
Loading configuration from storage...
Configuration loaded successfully
Relay initialized on pin 13
Connecting to WiFi...
No WiFi credentials configured
HTTP Server started on port 80
Gate Opener System Ready!
Serial Configuration: Type 'config' to enter configuration mode

> config
> config
═══════════════════════════════════════════════════════════════
                    CURRENT CONFIGURATION
═══════════════════════════════════════════════════════════════

📶 WiFi Settings:
  SSID: 
  Password: NOT SET
  Status: DISCONNECTED

🔌 Relay Settings:
  Pin: 13
  Trigger Duration: 1000ms

📱 Device Settings:
  Name: GateOpener
  Serial Config: ENABLED

═══════════════════════════════════════════════════════════════

Enter command (or 'menu' for options): wifi MyNetwork MyPassword123
> wifi MyNetwork MyPassword123
✅ WiFi credentials updated:
  SSID: MyNetwork
  Password: ***SET***
  Reconnecting to WiFi...
Connecting to WiFi...
SSID: MyNetwork
....................
WiFi connected successfully!
IP Address: 192.168.1.100

Enter command (or 'menu' for options): relay_pin 15
> relay_pin 15
✅ Relay pin updated to: 15

Enter command (or 'menu' for options): duration 1500
> duration 1500
✅ Relay trigger duration updated to: 1500ms

Enter command (or 'menu' for options): config
> config
═══════════════════════════════════════════════════════════════
                    CURRENT CONFIGURATION
═══════════════════════════════════════════════════════════════

📶 WiFi Settings:
  SSID: MyNetwork
  Password: ***SET***
  Status: CONNECTED
  IP Address: 192.168.1.100

🔌 Relay Settings:
  Pin: 15
  Trigger Duration: 1500ms

📱 Device Settings:
  Name: GateOpener
  Serial Config: ENABLED

═══════════════════════════════════════════════════════════════
```

## 🌐 HTTP Web Interface

Once WiFi is configured, the device provides a web interface at `http://[device-ip]`:

- **Status Display**: Shows current configuration and system status
- **Gate Control**: One-click button to trigger the gate
- **Responsive Design**: Works on mobile and desktop browsers

### API Endpoints
- `GET /` - Main web interface
- `GET /open` - Trigger gate opening (JSON)
- `GET /pedestrian` - Start pedestrian 3-stage sequence (JSON)

## ⚙️ Configuration Parameters

| Parameter | Default | Range | Description |
|-----------|---------|-------|-------------|
| WiFi SSID | (empty) | 1-32 chars | WiFi network name |
| WiFi Password | (empty) | 1-64 chars | WiFi network password |
| Relay Pin | 13 | 1-40 | GPIO pin for relay control |
| Device Name | "GateOpener" | 1-31 chars | Device name for identification |
| Trigger Duration | 1000ms | 1-10000ms | Relay activation time |

## 🔧 Advanced Configuration

### Persistent Storage
All configuration is stored in ESP32's non-volatile memory using the Preferences library. Settings persist across power cycles and resets.

### Factory Reset
Use the `reset` command to restore all settings to factory defaults. This requires confirmation by typing "confirm".

### Relay Testing
Use the `test` command to verify relay functionality without affecting the gate.

## 🛠️ Troubleshooting

### Serial Connection Issues
- Ensure correct baud rate (115200)
- Check USB cable connection
- Verify correct COM port selection

### WiFi Connection Issues
- Verify SSID and password are correct
- Check WiFi signal strength
- Use `status` command to view connection details

### Relay Not Working
- Verify relay is properly connected to the configured pin
- Use `test` command to verify relay functionality
- Check power supply to relay module

## 📋 System Requirements

- **Hardware**: ESP32-S3 development board (or any ESP32 variant)
- **Framework**: Arduino (via PlatformIO)
- **Libraries**: 
  - WiFi
  - WebServer
  - Preferences

## 🏗️ Architecture

### Core Components
1. **Configuration Manager**: Handles persistent storage and parameter management
2. **Serial Interface**: Terminal-style configuration interface
3. **HTTP Server**: Web-based control interface
4. **Relay Controller**: Hardware control for gate mechanism

### Data Flow
1. Configuration commands received via serial monitor
2. Parameters validated and stored in non-volatile memory
3. Settings applied immediately where possible
4. Web interface reflects current configuration
5. Relay control uses configured parameters

## 🔒 Security Considerations

- WiFi passwords are stored in plain text (ESP32 limitations)
- Serial connection is unencrypted
- BLE UART and HTTP control have no authentication; anyone on the local network or within BLE range can issue commands
- No authentication required for configuration changes
- Consider network security for production deployments

## 📻 BLE UART CLI

- Service: Nordic UART Service (NUS)
- Characteristics:
  - RX: `6E400002-B5A3-F393-E0A9-E50E24DCCA9E` (central → device)
  - TX: `6E400003-B5A3-F393-E0A9-E50E24DCCA9E` (device → central)
- Also exposes a small custom service for status/control JSON
- Connect with any NUS-capable app (e.g., nRF Connect) and send the same CLI commands as serial

## 📝 License

Released under the 0BSD license. See `LICENSE`.

You may use, copy, modify, and distribute this software for any purpose without attribution. Provided as-is, without warranty. You are solely responsible for any use and outcomes.

## 🤝 Contributing

Contributions are welcome! Please ensure all code follows the existing style and includes appropriate documentation. 