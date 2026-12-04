#pragma once

#include <cstdint>

#include "Input.h"

namespace board {

enum class Light : uint8_t { On, Dim, Off };

// Sets the brightness of Light::On. Light::Dim uses the lower of this level and 20.
void setBrightness(uint8_t level);
void setLight(Light next);
Light light();
// Turns the screen on as an input does, for example for an alarm.
void wake();
// Any input turns the screen on. Without input, the screen dims after offMs / 2 and goes off after offMs.
// offMs 0 keeps the screen on. Returns true when the input only woke the screen.
bool updateLight(const Input& in, uint32_t offMs);

bool onUsb();
int batteryLevel();
int batteryMv();  // the battery voltage, in millivolts
// Battery sleep (2026-11-29): the clock and naps for the moment. Screen on:
// 240 MHz, no naps. Screen off on USB: 80 MHz. Screen off on battery: 40-80
// MHz with automatic light sleep between tasks (Bluetooth keeps its link).
// setLight() calls it; call it in each loop too (it notices USB coming and
// going, at most once a second, and does nothing when nothing changed).
void applyPower();
// Shows charging on the LED next to the USB port. Call it in each loop.
void updateChargeLed();
// Deep sleep (2026-12-02): the chip stops and only the blue (GPIO2) or green (GPIO1) button wakes it, with a
// restart. Returns false, and does not sleep, when it cannot arm the wake-up (a button is held down, or the
// wake-up pins are refused). The caller stops Wi-Fi, Bluetooth and recording first. After the wake the program
// starts from setup() again: wokeFromDeepSleep() tells it so, and deepSleepSeconds() how long it slept
// (0 when the clock is unknown).
bool deepSleep();
bool wokeFromDeepSleep();
uint32_t deepSleepSeconds();
// Cuts the power. Call it only on battery: with USB, the M5PM1 cuts only the display. Restarts if the cut fails.
void powerOff();
// Puts the BMI270 into suspend mode. M5.begin() turns on its accelerometer and gyroscope.
void imuOff();
// Turns on only the accelerometer. Returns false when the sensor does not accept the command.
// Call imuOff() when the app no longer reads the tilt.
bool imuOn();
// The tilt in g along the screen axes: x to the right, y down. A ball rolls in this direction.
// Returns false when the read fails.
bool tilt(float& x, float& y);

}  // namespace board