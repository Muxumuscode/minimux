#include "Power.h"

#include <Logging.h>
#include <M5Unified.h>

#include <driver/gpio.h>
#include <driver/rtc_io.h>
#include <esp_attr.h>
#include <esp_pm.h>
#include <esp_sleep.h>
#include <esp_system.h>

#include <algorithm>
#include <ctime>

namespace board {

namespace {

constexpr const char* TAG = "POWER";
constexpr uint8_t kDimBrightness = 20;
constexpr int kUsbPresentMv = 4000;
constexpr uint32_t kLedCheckMs = 2000;
// 80 MHz is the lowest clock that keeps the PLL, so USB, Wi-Fi and I2S continue to work.
constexpr uint32_t kIdleMhz = 80, kActiveMhz = 240;
constexpr uint8_t kImuAddr = 0x68, kImuPwrConf = 0x7C, kImuPwrCtrl = 0x7D;
constexpr uint32_t kI2cHz = 400000;

Light current = Light::On;
int powerMode = -1;          // 0 screen on, 1 off on USB, 2 off on battery (naps)
uint32_t powerCheckedMs = 0;
bool pmMissing = false;      // no power management in this build: clock only
uint8_t brightness = 160;
uint32_t lastInputMs = 0;

// Deep sleep: the blue (BtnA) and green (BtnB) buttons are active low. The clock time at the start of
// the sleep survives in RTC memory, which a power-on does not clear on its own: hence the magic number.
constexpr gpio_num_t kBlueBtn = GPIO_NUM_2, kGreenBtn = GPIO_NUM_1;
constexpr uint32_t kSleepMagic = 0x44534C50;  // "DSLP"
RTC_NOINIT_ATTR uint32_t sleepMagic;
RTC_NOINIT_ATTR int64_t sleepEpoch;
// 2023-11-14: any clock time before this is "not set yet"
constexpr int64_t kClockSetAfter = 1700000000;

void applyBrightness() {
  if (current != Light::Off) {
    M5.Display.setBrightness(current == Light::Dim ? std::min(brightness, kDimBrightness) : brightness);
  }
}

}  // namespace

void setBrightness(uint8_t level) {
  brightness = level;
  applyBrightness();
}

void applyPower() {
  const uint32_t now = millis();
  const bool on = current != Light::Off;
  // USB can come and go while the screen is off: look at most once a second
  if (!on && powerMode >= 1 && now - powerCheckedMs < 1000) return;
  powerCheckedMs = now;
  const int mode = on ? 0 : (onUsb() ? 1 : 2);
  if (mode == powerMode) return;
  powerMode = mode;
  esp_pm_config_t c = {};
  c.max_freq_mhz = mode == 0 ? kActiveMhz : kIdleMhz;
  c.min_freq_mhz = mode == 2 ? 40 : c.max_freq_mhz;
  c.light_sleep_enable = mode == 2;
  const esp_err_t err = pmMissing ? ESP_ERR_NOT_SUPPORTED : esp_pm_configure(&c);
  if (err != ESP_OK) {
    if (!pmMissing) LOG_ERR(TAG, "power management unavailable (%d): clock only", static_cast<int>(err));
    pmMissing = true;
    setCpuFrequencyMhz(c.max_freq_mhz);
  }
  LOG_INF(TAG, "power: %s", mode == 0 ? "screen on, 240 MHz" : mode == 1 ? "screen off on USB, 80 MHz" : "screen off on battery, light sleep");
}

void setLight(Light next) {
  if (next == current) return;
  if (next == Light::Off) {
    M5.Display.sleep();
    current = next;
    applyPower();
  } else if (current == Light::Off) {
    current = next;
    applyPower();
    M5.Display.wakeup();
  }
  current = next;
  applyBrightness();
  LOG_INF(TAG, "Screen %s", next == Light::On ? "on" : (next == Light::Dim ? "dim" : "off"));
}

Light light() { return current; }

void wake() {
  lastInputMs = millis();
  setLight(Light::On);
}

bool updateLight(const Input& in, uint32_t offMs) {
  const uint32_t now = millis();
  if (in.any()) {
    lastInputMs = now;
    const bool wasOff = current == Light::Off;
    setLight(Light::On);
    return wasOff;
  }
  // Without input the light only goes down, so a screen that the user turned off stays off.
  if (offMs == 0) {
    lastInputMs = now;
  } else if (now - lastInputMs >= offMs) {
    setLight(Light::Off);
  } else if (now - lastInputMs >= offMs / 2 && current == Light::On) {
    setLight(Light::Dim);
  }
  return false;
}

bool onUsb() { return M5.Power.getVBUSVoltage() > kUsbPresentMv; }

int batteryLevel() { return M5.Power.getBatteryLevel(); }
int batteryMv() { return M5.Power.getBatteryVoltage(); }

void updateChargeLed() {
  static uint32_t lastCheck = 0;
  static int ledOn = -1;
  const uint32_t ms = millis();
  if (lastCheck && ms - lastCheck < kLedCheckMs) return;
  lastCheck = ms;
  const bool charging = onUsb() && batteryLevel() < 100;
  if (ledOn == static_cast<int>(charging)) return;
  if (!M5.Power.M5pm1.setLedEnLevel(charging)) {
    LOG_WRN(TAG, "Charge LED write failed");
    return;
  }
  ledOn = charging;
  LOG_INF(TAG, "Charge LED %s", charging ? "on" : "off");
}

void powerOff() {
  LOG_INF(TAG, "Power off");
  M5.Power.powerOff();
  delay(1000);
  LOG_WRN(TAG, "Power off failed, restart");
  ESP.restart();
}

bool deepSleep() {
  // Both buttons must read "up" (high) with the internal pull-ups on. A button held down, or a pin that is
  // not pulled up, would wake the chip at once, or never, so then we do not sleep.
  for (gpio_num_t pin : {kBlueBtn, kGreenBtn}) {
    gpio_set_direction(pin, GPIO_MODE_INPUT);
    gpio_pullup_en(pin);
    gpio_pulldown_dis(pin);
  }
  delay(5);
  if (!gpio_get_level(kBlueBtn) || !gpio_get_level(kGreenBtn)) {
    LOG_WRN(TAG, "Deep sleep skipped: a button reads down (blue %d, green %d)", gpio_get_level(kBlueBtn),
            gpio_get_level(kGreenBtn));
    return false;
  }
  for (gpio_num_t pin : {kBlueBtn, kGreenBtn}) {
    rtc_gpio_init(pin);
    rtc_gpio_set_direction(pin, RTC_GPIO_MODE_INPUT_ONLY);
    rtc_gpio_pulldown_dis(pin);
    rtc_gpio_pullup_en(pin);
  }
  // the pull-ups live in the RTC peripheral domain: it must stay powered during the sleep
  esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
  const uint64_t mask = (1ULL << kBlueBtn) | (1ULL << kGreenBtn);
  const esp_err_t err = esp_sleep_enable_ext1_wakeup_io(mask, ESP_EXT1_WAKEUP_ANY_LOW);
  if (err != ESP_OK) {
    LOG_ERR(TAG, "Deep sleep skipped: wake-up refused (%d)", static_cast<int>(err));
    rtc_gpio_deinit(kBlueBtn);
    rtc_gpio_deinit(kGreenBtn);
    return false;
  }
  const time_t now = time(nullptr);
  sleepEpoch = now > kClockSetAfter ? static_cast<int64_t>(now) : 0;
  sleepMagic = kSleepMagic;
  LOG_INF(TAG, "Deep sleep (blue or green button wakes)");
  M5.Display.sleep();
  M5.Display.waitDisplay();
  Serial.flush();
  esp_deep_sleep_start();  // does not return
  return true;
}

bool wokeFromDeepSleep() { return esp_reset_reason() == ESP_RST_DEEPSLEEP && sleepMagic == kSleepMagic; }

uint32_t deepSleepSeconds() {
  if (!wokeFromDeepSleep() || sleepEpoch <= 0) return 0;
  const time_t now = time(nullptr);
  // a clock that was not kept (not later than at the start, or days later) counts as unknown
  if (now <= sleepEpoch || now - sleepEpoch > 7 * 24 * 3600) return 0;
  return static_cast<uint32_t>(now - sleepEpoch);
}

void imuOff() {
  // PWR_CTRL 0 stops all sensors. PWR_CONF 0x03 is the reset value with the advanced power save.
  if (!M5.In_I2C.writeRegister8(kImuAddr, kImuPwrCtrl, 0x00, kI2cHz) ||
      !M5.In_I2C.writeRegister8(kImuAddr, kImuPwrConf, 0x03, kI2cHz)) {
    LOG_ERR(TAG, "IMU suspend failed");
  }
}

bool imuOn() {
  // The BMI270 accepts writes 450 us after it leaves the advanced power save. PWR_CTRL 0x04 starts the accelerometer.
  const bool ok = M5.In_I2C.writeRegister8(kImuAddr, kImuPwrConf, 0x00, kI2cHz);
  delayMicroseconds(500);
  if (ok && M5.In_I2C.writeRegister8(kImuAddr, kImuPwrCtrl, 0x04, kI2cHz)) return true;
  LOG_ERR(TAG, "IMU start failed");
  // The caller keeps the IMU as off, so put back the power save now.
  imuOff();
  return false;
}

bool tilt(float& x, float& y) {
  float ax, ay, az;
  if (!M5.Imu.getAccel(&ax, &ay, &az)) return false;
  // The sensor x axis points to the bottom of the screen and its y axis points to the right.
  // The sensor measures the reaction to gravity. An axis that points to the low side reads negative.
  x = -ay;
  y = -ax;
  return true;
}

}  // namespace board