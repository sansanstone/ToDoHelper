/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "th_bsp.h"

#include <string.h>

#include "bsp/esp32_p4_function_ev_board.h"
#include "esp_codec_dev.h"
#include "driver/sdmmc_host.h"
#include "esp_vfs_fat.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"

static const char *TAG = "bsp_periph";

/* ------------------------------------------------------------------------- */
/* Status LED (baseline steady-on + transient overlay + quiet/manual mute)   */
/* ------------------------------------------------------------------------- */

static bool s_led_quiet;
static bool s_led_enabled = true;
static th_bsp_led_state_t s_led_base = TH_BSP_LED_STANDBY;
static th_bsp_led_state_t s_led_overlay = TH_BSP_LED_OFF;

/* The ESP32-P4 Function EV Board has no addressable status LED. The state
 * machine is kept (so callers do not need #ifdefs) but drives no hardware. */
static esp_err_t led_apply(void)
{
    if (!s_led_enabled) {
        return ESP_OK;
    }
    const th_bsp_led_state_t effective =
        (s_led_overlay != TH_BSP_LED_OFF) ? s_led_overlay : s_led_base;
    if (effective < TH_BSP_LED_OFF || effective > TH_BSP_LED_AI) {
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

esp_err_t th_bsp_led_set_base(th_bsp_led_state_t base)
{
    s_led_base = base;
    if (base == TH_BSP_LED_WIFI && s_led_overlay == TH_BSP_LED_ERROR) {
        s_led_overlay = TH_BSP_LED_OFF;
    }
    return led_apply();
}

esp_err_t th_bsp_led_set(th_bsp_led_state_t state)
{
    if (state == TH_BSP_LED_WIFI || state == TH_BSP_LED_STANDBY) {
        return th_bsp_led_set_base(state);
    }
    /* TH_BSP_LED_OFF clears transient overlay and automatically restores s_led_base. */
    s_led_overlay = state;
    return led_apply();
}

esp_err_t th_bsp_led_set_enabled(bool enabled)
{
    s_led_enabled = enabled;
    return led_apply();
}

bool th_bsp_led_is_enabled(void)
{
    return s_led_enabled;
}

void th_bsp_led_set_quiet(bool quiet)
{
    if (s_led_quiet == quiet) {
        return;
    }
    s_led_quiet = quiet;
    (void)led_apply();
}

/* ------------------------------------------------------------------------- */
/* SD card                                                                   */
/* ------------------------------------------------------------------------- */

static bool s_sd_mounted;
static char s_sd_mount_point[24];
static sdmmc_card_t *s_sd_card;
static sd_pwr_ctrl_handle_t s_sd_ldo;

/*
 * ESP-IDF 6.0 allows only one SDMMC host controller instance. ESP-Hosted
 * (onboard ESP32-C6 over SDIO, slot 1) has already created and owns it before
 * app_main() runs, so mounting the SD card on slot 0 must reuse that
 * controller instead of calling sdmmc_host_init() again.
 * This mirrors ESP-Hosted's mcu_hosted_sdio_sdmmc_combined example.
 */
static esp_err_t sdmmc_host_init_dummy(void)
{
    return ESP_OK;
}

static esp_err_t sdmmc_host_deinit_slot0(void)
{
    return sdmmc_host_deinit_slot(SDMMC_HOST_SLOT_0);
}

static esp_err_t sd_card_mount_once(void)
{
    sd_pwr_ctrl_ldo_config_t ldo_config = {
        .ldo_chan_id = 4,
    };
    esp_err_t err = sd_pwr_ctrl_new_on_chip_ldo(&ldo_config, &s_sd_ldo);
    if (err != ESP_OK) {
        return err;
    }

    sdmmc_host_t host;
    bsp_sdcard_get_sdmmc_host(SDMMC_HOST_SLOT_0, &host);
    host.init = &sdmmc_host_init_dummy;
    host.deinit = &sdmmc_host_deinit_slot0;
    host.pwr_ctrl_handle = s_sd_ldo;

    sdmmc_slot_config_t slot;
    bsp_sdcard_sdmmc_get_slot(SDMMC_HOST_SLOT_0, &slot);

    const esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = 5,
        .allocation_unit_size = 64 * 1024,
    };
    err = esp_vfs_fat_sdmmc_mount(BSP_SD_MOUNT_POINT, &host, &slot,
                                  &mount_config, &s_sd_card);
    if (err != ESP_OK) {
        s_sd_card = NULL;
        sd_pwr_ctrl_del_on_chip_ldo(s_sd_ldo);
        s_sd_ldo = NULL;
    }
    return err;
}

/**
 * 挂载 SD 卡时重试几次。
 *
 * 卡偶尔会「没准备好」：上电之后 esp_vfs_fat_sdmmc_sdcard_init() 超时
 * （真机日志 312 次开机里有 2 次：ESP_ERR_TIMEOUT）。
 * 后果**是用户看得见的**：卡上放着中文字库（fonts/ui_cjk.ttf），
 * 挂不上 → FreeType 用不了 → 退回内嵌的 GB2312 一级子集 →
 * **生僻字变成方块**。
 *
 * 所以这里宁可多试几次：IDF 在挂载失败时会把 SDMMC host 反初始化
 * （vfs_fat_sdmmc.c 的 call_host_deinit），所以重试是安全的。
 */
#define TH_BSP_SD_MOUNT_ATTEMPTS 3
/** 两次尝试之间歇多久（毫秒）。 */
#define TH_BSP_SD_MOUNT_RETRY_MS 500

esp_err_t th_bsp_sdcard_mount(void)
{
    if (s_sd_mounted) {
        return ESP_OK;
    }

    /* format_if_mount_failed stays false: silently reformatting a user's card
     * would destroy data, and requirement 12 only asks for a graceful fallback. */
    esp_err_t err = ESP_FAIL;
    for (int attempt = 1; attempt <= TH_BSP_SD_MOUNT_ATTEMPTS; attempt++) {
        err = sd_card_mount_once();
        if (err == ESP_OK) {
            break;
        }
        SYS_LOGW(TAG, "SD mount attempt %d/%d failed: %s", attempt,
                 TH_BSP_SD_MOUNT_ATTEMPTS, esp_err_to_name(err));
        if (attempt < TH_BSP_SD_MOUNT_ATTEMPTS) {
            vTaskDelay(pdMS_TO_TICKS(TH_BSP_SD_MOUNT_RETRY_MS));
        }
    }
    if (err != ESP_OK) {
        SYS_LOGI(TAG, "SD mount failed: %s", esp_err_to_name(err));
        return err;
    }

    strlcpy(s_sd_mount_point, BSP_SD_MOUNT_POINT, sizeof(s_sd_mount_point));
    s_sd_mounted = true;

    SYS_LOGI(TAG, "SD mounted at %s", s_sd_mount_point);
    return ESP_OK;
}

esp_err_t th_bsp_sdcard_unmount(void)
{
    if (!s_sd_mounted) {
        return ESP_OK;
    }
    esp_err_t err = esp_vfs_fat_sdcard_unmount(BSP_SD_MOUNT_POINT, s_sd_card);
    if (s_sd_ldo != NULL) {
        esp_err_t lerr = sd_pwr_ctrl_del_on_chip_ldo(s_sd_ldo);
        s_sd_ldo = NULL;
        if (err == ESP_OK) {
            err = lerr;
        }
    }
    s_sd_card = NULL;
    if (err == ESP_OK) {
        s_sd_mounted = false;
        s_sd_mount_point[0] = '\0';
    }
    return err;
}

bool th_bsp_sdcard_mounted(void)
{
    return s_sd_mounted;
}

const char *th_bsp_sdcard_mount_point(void)
{
    return s_sd_mounted ? s_sd_mount_point : NULL;
}

/* ------------------------------------------------------------------------- */
/* Audio (lazy)                                                              */
/* ------------------------------------------------------------------------- */

static bool s_audio_initialized;
static esp_codec_dev_handle_t s_speaker;
static esp_codec_dev_handle_t s_mic;

esp_err_t th_bsp_audio_init(void)
{
    if (s_audio_initialized) {
        return (s_speaker != NULL || s_mic != NULL) ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
    }
    s_audio_initialized = true;

    /* ES8311 codec + I2S on the P4 Function EV Board. The codec drivers
     * reconfigure the I2S clock/slot when voice_service opens a 48 kHz stereo
     * stream, so the BSP default format here does not constrain playback. */
    esp_err_t err = bsp_audio_init(NULL);
    if (err != ESP_OK) {
        SYS_LOGW(TAG, "I2S init failed: %s", esp_err_to_name(err));
        return err;
    }

    s_speaker = bsp_audio_codec_speaker_init();
    if (s_speaker == NULL) {
        SYS_LOGW(TAG, "speaker codec unavailable; TTS will be skipped");
    }

    s_mic = bsp_audio_codec_microphone_init();
    if (s_mic == NULL) {
        SYS_LOGW(TAG, "microphone codec unavailable; voice input will be skipped");
    }

    if (s_speaker == NULL && s_mic == NULL) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    SYS_LOGI(TAG, "audio ready (speaker=%d mic=%d)", s_speaker != NULL, s_mic != NULL);
    return ESP_OK;
}

void *th_bsp_audio_speaker(void)
{
    return s_speaker;
}

void *th_bsp_audio_mic(void)
{
    return s_mic;
}

bool th_bsp_audio_available(void)
{
    return s_speaker != NULL;
}
