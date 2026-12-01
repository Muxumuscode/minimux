/*
 * MiniMux dual-boot bootloader for the M5Stack TriviaPOD.
 * Based on ESP-IDF v4.4.7 examples/custom_bootloader/bootloader_override
 * (SPDX-FileCopyrightText: 2015-2021 Espressif Systems (Shanghai) CO LTD,
 *  SPDX-License-Identifier: Apache-2.0). See the design notes.
 *
 * Boot choice:
 *   1. A software/watchdog reset with RTC_CNTL_STORE0 == PMM_TRIVIA
 *      -> TriviaPOD (stock). Sticky until power-off: the register keeps its
 *      value across restarts and clears at power-on. Pocket's "Play Trivia"
 *      sets it before esp_restart().
 *   2. Green button (GPIO 1, active low) held at boot -> TriviaPOD.
 *   3. Otherwise -> Pocket (the app/test partition), if its image verifies.
 *   4. Pocket missing or broken -> the stock choice (otadata -> app0), exactly
 *      as the original bootloader would decide. A bad Pocket image can never
 *      stop the device from booting.
 * The TriviaPOD path calls the unmodified ESP-IDF selection logic.
 */
#include <stdbool.h>
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "bootloader_init.h"
#include "bootloader_utility.h"
#include "bootloader_common.h"
#include "bootloader_config.h"
#include "esp_image_format.h"
#include "soc/soc.h"
#include "soc/rtc_cntl_reg.h"
#include "soc/reset_reasons.h"

static const char *TAG = "pmm";

/* Keep in sync with pod/src/BootSwitch.h. */
#define PMM_REG      RTC_CNTL_STORE0_REG /* "Reserved" in both IDF v4.4 and v5 */
#define PMM_TRIVIA   0x504D5431u         /* "PMT1": session / Pocket's "Play Trivia" */
#define PMM_POCKET   0x504D5030u         /* "PMP0": booted Pocket */
/* Why TriviaPOD was chosen, readable afterwards over USB with
 * `esptool read-mem 0x60008050` (RTC_CNTL_STORE0). All 0x504D543x values count
 * as a TriviaPOD session. */
#define PMM_T_GREEN   0x504D5432u   /* green button seen at boot */
#define PMM_T_INVALID 0x504D5433u   /* Pocket image failed verification */
#define PMM_T_NOSLOT  0x504D5434u   /* no pocket partition */
#define PMM_IS_TRIVIA(v) (((v) & 0xFFFFFFF0u) == 0x504D5430u)
#define PMM_GREEN_GPIO 1

static int select_partition_number(bootloader_state_t *bs);

void __attribute__((noreturn)) call_start_cpu0(void)
{
    // 1. Hardware initialization
    if (bootloader_init() != ESP_OK) {
        bootloader_reset();
    }

#ifdef CONFIG_BOOTLOADER_SKIP_VALIDATE_IN_DEEP_SLEEP
    bootloader_utility_load_boot_image_from_deep_sleep();
#endif

    // 2. Select the boot partition
    bootloader_state_t bs = {0};
    int boot_index = select_partition_number(&bs);
    if (boot_index == INVALID_INDEX) {
        bootloader_reset();
    }

    // 3. Load the app image for booting
    bootloader_utility_load_boot_image(&bs, boot_index);
}

static int stock_choice(bootloader_state_t *bs, uint32_t why)
{
    REG_WRITE(PMM_REG, why);
    return bootloader_utility_get_selected_boot_partition(bs);
}

static int select_partition_number(bootloader_state_t *bs)
{
    if (!bootloader_utility_load_partition_table(bs)) {
        ESP_LOGE(TAG, "load partition table error!");
        return INVALID_INDEX;
    }

    const bool cold = esp_rom_get_reset_reason(0) == RESET_REASON_CHIP_POWER_ON;
    const uint32_t flag = REG_READ(PMM_REG);

    // 1. sticky TriviaPOD session (or Pocket's "Play Trivia" request)
    if (!cold && PMM_IS_TRIVIA(flag)) {
        ESP_LOGI(TAG, "TriviaPOD (session)");
        return stock_choice(bs, flag);
    }
    // 2. green button held while turning on
    if (bootloader_common_check_long_hold_gpio_level(PMM_GREEN_GPIO, 0, 0) != GPIO_NOT_HOLD) {
        ESP_LOGI(TAG, "TriviaPOD (green button)");
        return stock_choice(bs, PMM_T_GREEN);
    }
    // 3. Pocket, if present and valid
    if (bs->test.offset != 0) {
        esp_image_metadata_t data;
        if (esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &bs->test, &data) == ESP_OK) {
            ESP_LOGI(TAG, "MiniMux");
            REG_WRITE(PMM_REG, PMM_POCKET);
            return TEST_APP_INDEX;
        }
        ESP_LOGW(TAG, "Pocket image invalid, booting TriviaPOD");
        return stock_choice(bs, PMM_T_INVALID);
    }
    // 4. fallback: the original choice
    ESP_LOGW(TAG, "no pocket partition, booting TriviaPOD");
    return stock_choice(bs, PMM_T_NOSLOT);
}

// Return global reent struct if any newlib functions are linked to bootloader
struct _reent *__getreent(void)
{
    return _GLOBAL_REENT;
}
