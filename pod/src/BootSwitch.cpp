#include "BootSwitch.h"

#include <Arduino.h>
#include <Logging.h>
#include <soc/rtc_cntl_reg.h>
#include <soc/soc.h>

namespace bootswitch {

namespace {
constexpr const char* TAG = "BOOT";
}

// The dual-boot bootloader writes kPocket into the register whenever it
// boots Pocket; the stock bootloader never touches it (it reads 0 after
// power-on).
bool dualBootActive() { return REG_READ(RTC_CNTL_STORE0_REG) == kPocket; }

bool playTriviaOnce() {
  if (!dualBootActive()) {
    LOG_ERR(TAG, "dual-boot bootloader not installed");
    return false;
  }
  REG_WRITE(RTC_CNTL_STORE0_REG, kTrivia);
  LOG_INF(TAG, "trivia requested, restarting");
  delay(200);
  esp_restart();
  return true;  // not reached
}

}  // namespace bootswitch