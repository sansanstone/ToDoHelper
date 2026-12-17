/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "th_bsp.h"

#include "esp_lv_adapter.h"

static const char *TAG = "bsp_input";

/** Idle timeout used when the NVS key is absent (FR6: 30 s). */
#define TH_BSP_IDLE_TIMEOUT_DEFAULT_S 30

/** How often the idle state is re-evaluated (an lv_timer period). */
#define TH_BSP_IDLE_POLL_MS 500

static volatile uint32_t s_last_activity_ms;
static bool s_idle;
static bool s_touch_wake_enabled = true;
static uint32_t s_idle_timeout_ms = TH_BSP_IDLE_TIMEOUT_DEFAULT_S * 1000;
/** Runs inside the LVGL task, see idle_timer_cb(). */
static lv_timer_t *s_idle_timer;

/* ------------------------------------------------------------------------- */
/* Buttons                                                                   */
/* ------------------------------------------------------------------------- */

/** The ESP32-P4 Function EV Board has no onboard ADC buttons. */
esp_err_t th_bsp_buttons_start(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

/* ------------------------------------------------------------------------- */
/* Idle tracking                                                             */
/* ------------------------------------------------------------------------- */

void th_bsp_report_activity(void)
{
    s_last_activity_ms = (uint32_t)sys_time_ms();

    if (s_idle) {
        s_idle = false;
        sys_events_post(SYS_EVENT_WAKEUP, NULL, 0);
    }

    /* Keep the adapter's own activity tracker in sync so its auto-sleep logic
     * (and any future backlight policy) sees real user activity. */
    (void)esp_lv_adapter_report_activity();
}

uint32_t th_bsp_idle_ms(void)
{
    const uint32_t now = (uint32_t)sys_time_ms();
    return now - s_last_activity_ms;
}

bool th_bsp_is_idle(void)
{
    return s_idle;
}

void th_bsp_poll_idle(void)
{
    if (s_idle) {
        return;
    }
    if (s_idle_timeout_ms == 0) {
        return;
    }
    if (th_bsp_idle_ms() >= s_idle_timeout_ms) {
        s_idle = true;
        SYS_LOGI(TAG, "idle timeout reached after %u ms", (unsigned)s_idle_timeout_ms);
        sys_events_post(SYS_EVENT_IDLE_TIMEOUT, NULL, 0);
    }
}

static void idle_timer_cb(lv_timer_t *timer)
{
    (void)timer;

    /*
     * Treat any input as user activity.
     *
     * This callback is an lv_timer, so it runs from lv_timer_handler() inside the
     * LVGL task with the adapter lock already held: reading LVGL state needs no
     * lock of its own.
     */
    if (s_idle_timeout_ms > 0 && lv_display_get_inactive_time(NULL) < s_idle_timeout_ms) {
        if (!s_idle || s_touch_wake_enabled) {
            th_bsp_report_activity();
        }
    }

    th_bsp_poll_idle();
}

void th_bsp_idle_set_touch_wake(bool enabled)
{
    s_touch_wake_enabled = enabled;
}

bool th_bsp_idle_get_touch_wake(void)
{
    return s_touch_wake_enabled;
}

esp_err_t th_bsp_idle_init(void)
{
    int32_t timeout_s = sys_config_get_i32_or(SYS_KEY_IDLE_TIMEOUT, TH_BSP_IDLE_TIMEOUT_DEFAULT_S);
    if (timeout_s < 0) {
        timeout_s = 0;
    }
    if (timeout_s > 3600) {
        timeout_s = 3600;
    }
    s_idle_timeout_ms = (uint32_t)timeout_s * 1000;

    th_bsp_report_activity();

    if (s_idle_timer != NULL) {
        return ESP_OK;
    }

    /* Created under the adapter lock because lv_timer_create() touches LVGL's
     * timer list, and this runs on main_task rather than the LVGL task. */
    esp_err_t err = esp_lv_adapter_lock(-1);
    if (err != ESP_OK) {
        return err;
    }
    s_idle_timer = lv_timer_create(idle_timer_cb, TH_BSP_IDLE_POLL_MS, NULL);
    esp_lv_adapter_unlock();

    if (s_idle_timer == NULL) {
        return ESP_ERR_NO_MEM;
    }

    SYS_LOGI(TAG, "idle timeout %u s", (unsigned)(s_idle_timeout_ms / 1000));
    return ESP_OK;
}

esp_err_t th_bsp_idle_stop(void)
{
    if (s_idle_timer == NULL) {
        return ESP_OK;
    }
    if (esp_lv_adapter_lock(-1) == ESP_OK) {
        lv_timer_delete(s_idle_timer);
        esp_lv_adapter_unlock();
    }
    s_idle_timer = NULL;
    s_idle = false;
    return ESP_OK;
}
