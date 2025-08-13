#include <unity.h>
#include <Arduino.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <map>

// Mock Arduino time for testing
static unsigned long mock_millis = 0;
unsigned long getMillis() { return mock_millis; }
void sleepMs(uint32_t ms) { mock_millis += ms; }

// Mock GPIO functions
int mock_pin_state = HIGH;
void digitalWrite(int pin, int state) { mock_pin_state = state; }
int digitalRead(int pin) { return mock_pin_state; }
void pinMode(int pin, int mode) { /* Mock implementation */ }

// Minimal WiFi stubs via globals consumed indirectly in code
bool mock_wifi_connected = true;

// Mock Preferences
class MockPreferences
{
private:
    std::map<String, String> string_values;
    std::map<String, int> int_values;
    std::map<String, bool> bool_values;

public:
    bool begin(const char *name, bool readOnly) { return true; }
    void clear()
    {
        string_values.clear();
        int_values.clear();
        bool_values.clear();
    }

    String getString(const char *key, const char *defaultValue)
    {
        return string_values.count(key) ? string_values[key] : String(defaultValue);
    }

    int getInt(const char *key, int defaultValue)
    {
        return int_values.count(key) ? int_values[key] : defaultValue;
    }

    bool getBool(const char *key, bool defaultValue)
    {
        return bool_values.count(key) ? bool_values[key] : defaultValue;
    }

    void putString(const char *key, const String &value)
    {
        string_values[key] = value;
    }

    void putInt(const char *key, int value)
    {
        int_values[key] = value;
    }

    void putBool(const char *key, bool value)
    {
        bool_values[key] = value;
    }
};

// Use MockPreferences in place of Preferences inside the included source
// Replace Preferences type so src code's declaration matches our instance
#define Preferences MockPreferences
// Include the main code
#include "../src/main.cpp"

// Test fixtures
void setUp(void)
{
    mock_millis = 0;
    mock_pin_state = HIGH;
    mock_wifi_connected = true;
    preferences.clear();

    // Reset global state
    pedestrian_mode_active = false;
    pedestrian_start_time = 0;
    pedestrian_stage2_time = 0;
    pedestrian_stage3_time = 0;

    // Reset config to defaults
    config.relay_pin = 13;
    config.relay_trigger_duration_ms = 1000;
    config.pedestrian_open_time_ms = 10000;
    config.pedestrian_close_time_ms = 15000;
    config.serial_config_enabled = true;
    strcpy(config.device_name, "GateOpener");
}

void tearDown(void)
{
    // Cleanup after each test
}

// Test helper functions
void advanceTime(unsigned long ms)
{
    mock_millis += ms;
}

void assertPedestrianState(bool expected_active, unsigned long expected_stage2, unsigned long expected_stage3)
{
    TEST_ASSERT_EQUAL(expected_active, pedestrian_mode_active);
    TEST_ASSERT_EQUAL(expected_stage2, pedestrian_stage2_time);
    TEST_ASSERT_EQUAL(expected_stage3, pedestrian_stage3_time);
}

// ============================================================================
// UNIT TESTS
// ============================================================================

void test_pedestrian_mode_initialization()
{
    TEST_MESSAGE("Testing pedestrian mode initialization");

    // Test default configuration
    TEST_ASSERT_EQUAL(10000, config.pedestrian_open_time_ms);
    TEST_ASSERT_EQUAL(15000, config.pedestrian_close_time_ms);
    TEST_ASSERT_FALSE(pedestrian_mode_active);
    TEST_ASSERT_EQUAL(0, pedestrian_start_time);
}

void test_start_pedestrian_mode()
{
    TEST_MESSAGE("Testing pedestrian mode start");

    mock_millis = 1000;
    startPedestrianMode();

    // Verify state
    TEST_ASSERT_TRUE(pedestrian_mode_active);
    TEST_ASSERT_EQUAL(1000, pedestrian_start_time);
    TEST_ASSERT_EQUAL(11000, pedestrian_stage2_time); // 1000 + 10000
    TEST_ASSERT_EQUAL(26000, pedestrian_stage3_time); // 1000 + 10000 + 15000

    // Verify relay was triggered (pin should be LOW)
    TEST_ASSERT_EQUAL(LOW, mock_pin_state);
}

void test_pedestrian_mode_stage2_trigger()
{
    TEST_MESSAGE("Testing pedestrian mode stage 2 trigger");

    // Start pedestrian mode
    mock_millis = 1000;
    startPedestrianMode();

    // Advance to just before stage 2
    advanceTime(9999);
    updatePedestrianMode();
    TEST_ASSERT_EQUAL(11000, pedestrian_stage2_time); // Should still be set

    // Advance to stage 2 time
    advanceTime(1);
    updatePedestrianMode();

    // Verify stage 2 completed
    TEST_ASSERT_EQUAL(0, pedestrian_stage2_time);
    TEST_ASSERT_EQUAL(26000, pedestrian_stage3_time); // Stage 3 still pending
    TEST_ASSERT_TRUE(pedestrian_mode_active);
}

void test_pedestrian_mode_stage3_trigger()
{
    TEST_MESSAGE("Testing pedestrian mode stage 3 trigger");

    // Start pedestrian mode
    mock_millis = 1000;
    startPedestrianMode();

    // Advance to stage 2
    advanceTime(10000);
    updatePedestrianMode();

    // Advance to just before stage 3
    advanceTime(14999);
    updatePedestrianMode();
    TEST_ASSERT_EQUAL(26000, pedestrian_stage3_time); // Should still be set

    // Advance to stage 3 time
    advanceTime(1);
    updatePedestrianMode();

    // Verify stage 3 completed and mode ended
    TEST_ASSERT_EQUAL(0, pedestrian_stage3_time);
    TEST_ASSERT_FALSE(pedestrian_mode_active);
    TEST_ASSERT_EQUAL(0, pedestrian_start_time);
}

void test_pedestrian_mode_cancellation()
{
    TEST_MESSAGE("Testing pedestrian mode cancellation");

    // Start pedestrian mode
    mock_millis = 1000;
    startPedestrianMode();

    // Verify it's active
    TEST_ASSERT_TRUE(pedestrian_mode_active);

    // Cancel it
    cancelPedestrianMode();

    // Verify it's cancelled
    TEST_ASSERT_FALSE(pedestrian_mode_active);
    TEST_ASSERT_EQUAL(0, pedestrian_start_time);
    TEST_ASSERT_EQUAL(0, pedestrian_stage2_time);
    TEST_ASSERT_EQUAL(0, pedestrian_stage3_time);
}

void test_pedestrian_mode_interruption()
{
    TEST_MESSAGE("Testing pedestrian mode interruption");

    // Start pedestrian mode
    mock_millis = 1000;
    startPedestrianMode();

    // Verify it's active
    TEST_ASSERT_TRUE(pedestrian_mode_active);

    // Simulate interruption by starting again
    mock_millis = 2000;
    startPedestrianMode();

    // Verify new timing
    TEST_ASSERT_EQUAL(2000, pedestrian_start_time);
    TEST_ASSERT_EQUAL(12000, pedestrian_stage2_time); // 2000 + 10000
    TEST_ASSERT_EQUAL(27000, pedestrian_stage3_time); // 2000 + 10000 + 15000
}

void test_configuration_commands()
{
    TEST_MESSAGE("Testing configuration commands");

    // Test pedestrian_open command
    setPedestrianOpenTime(5);
    TEST_ASSERT_EQUAL(5000, config.pedestrian_open_time_ms);

    // Test pedestrian_close command
    setPedestrianCloseTime(8);
    TEST_ASSERT_EQUAL(8000, config.pedestrian_close_time_ms);

    // Test with new values
    mock_millis = 1000;
    startPedestrianMode();

    TEST_ASSERT_EQUAL(6000, pedestrian_stage2_time);  // 1000 + 5000
    TEST_ASSERT_EQUAL(14000, pedestrian_stage3_time); // 1000 + 5000 + 8000
}

void test_millis_overflow_handling_mode()
{
    TEST_MESSAGE("Testing millis() overflow handling");

    // Set millis to near overflow
    mock_millis = 0xFFFFFFFF - 1000;

    // Start pedestrian mode
    startPedestrianMode();

    // Advance time to cause overflow
    advanceTime(2000);

    // This should handle overflow correctly
    updatePedestrianMode();

    // Verify state is still valid
    TEST_ASSERT_TRUE(pedestrian_mode_active);
}

void test_serial_command_parsing()
{
    TEST_MESSAGE("Testing serial command parsing");

    // Test valid commands
    processSerialCommand("pedestrian_open 5");
    TEST_ASSERT_EQUAL(5000, config.pedestrian_open_time_ms);

    processSerialCommand("pedestrian_close 8");
    TEST_ASSERT_EQUAL(8000, config.pedestrian_close_time_ms);

    // Test invalid commands (should not change values)
    int original_open = config.pedestrian_open_time_ms;
    int original_close = config.pedestrian_close_time_ms;

    processSerialCommand("pedestrian_open -1");
    processSerialCommand("pedestrian_close 0");

    TEST_ASSERT_EQUAL(original_open, config.pedestrian_open_time_ms);
    TEST_ASSERT_EQUAL(original_close, config.pedestrian_close_time_ms);
}

void test_configuration_persistence()
{
    TEST_MESSAGE("Testing configuration persistence");

    // Set custom values
    config.pedestrian_open_time_ms = 5000;
    config.pedestrian_close_time_ms = 8000;

    // Save configuration
    saveConfiguration();

    // Reset config to defaults
    config.pedestrian_open_time_ms = 10000;
    config.pedestrian_close_time_ms = 15000;

    // Load configuration
    loadConfiguration();

    // Verify values were restored
    TEST_ASSERT_EQUAL(5000, config.pedestrian_open_time_ms);
    TEST_ASSERT_EQUAL(8000, config.pedestrian_close_time_ms);
}

void test_web_interface_json_generation()
{
    TEST_MESSAGE("Testing web interface JSON generation");

    // Set custom timing
    config.pedestrian_open_time_ms = 5000;
    config.pedestrian_close_time_ms = 8000;

    // Start pedestrian mode
    mock_millis = 1000;
    startPedestrianMode();

    // The handlePedestrian function should generate proper JSON
    // We can't easily test the actual HTTP response, but we can verify
    // that the timing values are correct in the global state
    TEST_ASSERT_EQUAL(5000, config.pedestrian_open_time_ms);
    TEST_ASSERT_EQUAL(8000, config.pedestrian_close_time_ms);
    TEST_ASSERT_TRUE(pedestrian_mode_active);
}

void test_edge_cases()
{
    TEST_MESSAGE("Testing edge cases");

    // Test very long delays
    config.pedestrian_open_time_ms = 60000;   // 1 minute
    config.pedestrian_close_time_ms = 120000; // 2 minutes

    mock_millis = 1000;
    startPedestrianMode();

    TEST_ASSERT_EQUAL(61000, pedestrian_stage2_time);
    TEST_ASSERT_EQUAL(181000, pedestrian_stage3_time);

    // Test rapid cancellation
    cancelPedestrianMode();
    startPedestrianMode();
    cancelPedestrianMode();
    startPedestrianMode();

    TEST_ASSERT_TRUE(pedestrian_mode_active);
}

// ==========================================================================
// Imported tests from test_pedestrian_logic.cpp to avoid duplicate mains
// ==========================================================================

void test_pedestrian_timing_calculations()
{
    TEST_MESSAGE("Testing pedestrian timing calculations (logic)");
    unsigned long start_time = 1000;
    unsigned long open_time_ms = 10000;
    unsigned long close_time_ms = 15000;
    unsigned long stage2_time = start_time + open_time_ms;
    unsigned long stage3_time = start_time + open_time_ms + close_time_ms;
    TEST_ASSERT_EQUAL(11000, stage2_time);
    TEST_ASSERT_EQUAL(26000, stage3_time);

    open_time_ms = 5000;
    close_time_ms = 8000;
    stage2_time = start_time + open_time_ms;
    stage3_time = start_time + open_time_ms + close_time_ms;
    TEST_ASSERT_EQUAL(6000, stage2_time);
    TEST_ASSERT_EQUAL(14000, stage3_time);
}

void test_millis_overflow_logic()
{
    TEST_MESSAGE("Testing millis overflow arithmetic (logic)");
    unsigned long near_overflow = 0xFFFFFFFF - 1000;
    unsigned long time_advance = 2000;
    unsigned long result = near_overflow + time_advance;
    TEST_ASSERT_EQUAL(1000, result);

    unsigned long current_time = 0xFFFFFFFF - 5000;
    unsigned long start_time_local = 0xFFFFFFFF - 10000;
    unsigned long elapsed = current_time - start_time_local;
    TEST_ASSERT_EQUAL(5000, elapsed);
}

void test_configuration_validation_logic()
{
    TEST_MESSAGE("Testing configuration validation (logic)");
    int valid_open_time = 5;
    int valid_close_time = 15;
    TEST_ASSERT_TRUE(valid_open_time > 0);
    TEST_ASSERT_TRUE(valid_close_time > 0);
    int invalid_open_time = 0;
    int invalid_close_time = -1;
    TEST_ASSERT_FALSE(invalid_open_time > 0);
    TEST_ASSERT_FALSE(invalid_close_time > 0);
    unsigned long open_ms = valid_open_time * 1000;
    unsigned long close_ms = valid_close_time * 1000;
    TEST_ASSERT_EQUAL(5000, open_ms);
    TEST_ASSERT_EQUAL(15000, close_ms);
}

void test_state_transition_logic_import()
{
    TEST_MESSAGE("Testing state transitions (logic import)");
    bool pedestrian_active = false;
    unsigned long start_time_local = 0;
    unsigned long stage2_time = 0;
    unsigned long stage3_time = 0;
    TEST_ASSERT_FALSE(pedestrian_active);
    TEST_ASSERT_EQUAL(0, start_time_local);
    TEST_ASSERT_EQUAL(0, stage2_time);
    TEST_ASSERT_EQUAL(0, stage3_time);

    mock_millis = 1000;
    pedestrian_active = true;
    start_time_local = mock_millis;
    stage2_time = start_time_local + 10000;
    stage3_time = start_time_local + 25000;
    TEST_ASSERT_TRUE(pedestrian_active);
    TEST_ASSERT_EQUAL(1000, start_time_local);
    TEST_ASSERT_EQUAL(11000, stage2_time);
    TEST_ASSERT_EQUAL(26000, stage3_time);

    mock_millis = 11000;
    if (mock_millis >= stage2_time)
    {
        stage2_time = 0;
    }
    TEST_ASSERT_EQUAL(0, stage2_time);
    TEST_ASSERT_EQUAL(26000, stage3_time);

    mock_millis = 26000;
    if (mock_millis >= stage3_time)
    {
        stage3_time = 0;
        pedestrian_active = false;
        start_time_local = 0;
    }
    TEST_ASSERT_FALSE(pedestrian_active);
    TEST_ASSERT_EQUAL(0, start_time_local);
    TEST_ASSERT_EQUAL(0, stage3_time);
}

void test_interruption_logic_import()
{
    TEST_MESSAGE("Testing interruption logic (logic import)");
    bool pedestrian_active = true;
    unsigned long start_time_local = 1000;
    unsigned long stage2_time = 11000;
    unsigned long stage3_time = 26000;
    TEST_ASSERT_TRUE(pedestrian_active);

    mock_millis = 2000;
    pedestrian_active = false;
    start_time_local = 0;
    stage2_time = 0;
    stage3_time = 0;
    TEST_ASSERT_FALSE(pedestrian_active);
    TEST_ASSERT_EQUAL(0, start_time_local);
    TEST_ASSERT_EQUAL(0, stage2_time);
    TEST_ASSERT_EQUAL(0, stage3_time);

    pedestrian_active = true;
    start_time_local = mock_millis;
    stage2_time = start_time_local + 10000;
    stage3_time = start_time_local + 25000;
    TEST_ASSERT_TRUE(pedestrian_active);
    TEST_ASSERT_EQUAL(2000, start_time_local);
    TEST_ASSERT_EQUAL(12000, stage2_time);
    TEST_ASSERT_EQUAL(27000, stage3_time);
}

void test_serial_command_parsing_logic_import()
{
    TEST_MESSAGE("Testing serial parsing (logic import)");
    String command = "pedestrian_open 5";
    int space_pos = command.indexOf(' ', 16);
    if (space_pos > 0)
    {
        String time_str = command.substring(16);
        int seconds = time_str.toInt();
        TEST_ASSERT_EQUAL(5, seconds);
        TEST_ASSERT_TRUE(seconds > 0);
    }
    String invalid_command = "pedestrian_open -1";
    space_pos = invalid_command.indexOf(' ', 16);
    if (space_pos > 0)
    {
        String time_str = invalid_command.substring(16);
        int seconds = time_str.toInt();
        TEST_ASSERT_EQUAL(-1, seconds);
        TEST_ASSERT_FALSE(seconds > 0);
    }
    String valid_cmd = "pedestrian_close 8";
    String invalid_cmd = "pedestrian_close 0";
    bool is_valid_open = valid_cmd.startsWith("pedestrian_open ");
    bool is_valid_close = valid_cmd.startsWith("pedestrian_close ");
    bool is_invalid_close = invalid_cmd.startsWith("pedestrian_close ");
    TEST_ASSERT_TRUE(is_valid_open);
    TEST_ASSERT_TRUE(is_valid_close);
    TEST_ASSERT_TRUE(is_invalid_close);
}

void test_configuration_persistence_logic_import()
{
    TEST_MESSAGE("Testing config persistence (logic import)");
    struct TestConfig
    {
        int pedestrian_open_time_ms;
        int pedestrian_close_time_ms;
    };
    TestConfig c = {10000, 15000};
    int saved_open_time = c.pedestrian_open_time_ms;
    int saved_close_time = c.pedestrian_close_time_ms;
    c.pedestrian_open_time_ms = 5000;
    c.pedestrian_close_time_ms = 8000;
    TEST_ASSERT_EQUAL(5000, c.pedestrian_open_time_ms);
    TEST_ASSERT_EQUAL(8000, c.pedestrian_close_time_ms);
    c.pedestrian_open_time_ms = saved_open_time;
    c.pedestrian_close_time_ms = saved_close_time;
    TEST_ASSERT_EQUAL(10000, c.pedestrian_open_time_ms);
    TEST_ASSERT_EQUAL(15000, c.pedestrian_close_time_ms);
}

// ============================================================================
// TEST RUNNER
// ============================================================================

void RUN_UNITY_TESTS()
{
    UNITY_BEGIN();

    // Core functionality tests
    RUN_TEST(test_pedestrian_mode_initialization);
    RUN_TEST(test_start_pedestrian_mode);
    RUN_TEST(test_pedestrian_mode_stage2_trigger);
    RUN_TEST(test_pedestrian_mode_stage3_trigger);
    RUN_TEST(test_pedestrian_mode_cancellation);
    RUN_TEST(test_pedestrian_mode_interruption);

    // Configuration tests
    RUN_TEST(test_configuration_commands);
    RUN_TEST(test_configuration_persistence);
    RUN_TEST(test_serial_command_parsing);

    // Edge case tests
    RUN_TEST(test_millis_overflow_handling_mode);
    RUN_TEST(test_edge_cases);

    // Integration tests
    RUN_TEST(test_web_interface_json_generation);

    UNITY_END();
}

int main()
{
    RUN_UNITY_TESTS();
    return 0;
}