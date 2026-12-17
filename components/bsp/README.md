# bsp

**L1 板级门面** — 把托管组件 `espressif__esp32_p4_function_ev_board`（ESP32-P4 Function EV Board）
包装成 ToDoHelper 自己的稳定接口，使业务层不直接依赖 BSP 原语。

- 头文件：`include/th_bsp.h`
- 依赖：`sys_utils`、`esp32_p4_function_ev_board`、`esp_lvgl_adapter`、`lvgl`（私有 `esp_codec_dev`、`esp_lcd_touch`、`esp_lcd_touch_gt911`、`driver`、`sdmmc`、`fatfs`）
- 符号前缀 **`th_bsp_`**：BSP 已占用 `bsp_display_*` / `bsp_sdcard_*` / `bsp_audio_*`，必须避让

## API 摘要

| 分组 | 函数 |
|---|---|
| 生命周期 | `th_bsp_init()`、`th_bsp_display()` |
| 锁 | `th_bsp_lock()`、`th_bsp_unlock()`（包装 `esp_lv_adapter_lock`，**可重入**） |
| 亮度 | `th_bsp_set_brightness()`、`th_bsp_get_brightness()`、`th_bsp_restore_brightness()` |
| 输入 | `th_bsp_buttons_start()`、`th_bsp_report_activity()`、`th_bsp_idle_ms()`、`th_bsp_is_idle()`、`th_bsp_poll_idle()`、`th_bsp_idle_init/stop()` |
| LED | `th_bsp_led_set()` |
| SD | `th_bsp_sdcard_mount/unmount/mounted/mount_point()` |
| 音频 | `th_bsp_audio_init()`、`th_bsp_audio_speaker()`、`th_bsp_audio_mic()`、`th_bsp_audio_available()` |

## 关键实现说明

1. **显示启动参数**：1024×600 MIPI-DSI（EK79007），`ESP_LV_ADAPTER_TEAR_AVOID_MODE_TRIPLE_FULL`、
   LVGL profile buffer 高 50 且 `use_psram=true`、显示任务栈 32 KB（内部 RAM）、PPA 加速开启；
   面板需创建 3 个帧缓冲（`CONFIG_BSP_LCD_DPI_BUFFER_NUMS=3`）。字体/触摸处理器在
   `th_bsp_init()` 中提前调用 `esp_lv_adapter_init()` 设置任务栈。业务层**不得**再次调用
   `esp_lv_adapter_init` 或启动 adapter。
2. **亮度是真实 LEDC PWM**：`th_bsp_set_brightness()` 调用 `bsp_display_brightness_set(percent)`
   并发布 `SYS_EVENT_BRIGHTNESS`；不再使用软件遮罩。
3. **无用户按键**：`th_bsp_buttons_start()` 返回 `ESP_ERR_NOT_SUPPORTED`（P4 Function EV Board
   没有 S31 的 ADC 按键）；调用方不得当成致命错误。
4. **待机看门狗**：LVGL timer 每 500 ms 轮询，超过 NVS `idle_timeout`（默认 30 s）
   发 `SYS_EVENT_IDLE_TIMEOUT`；任意交互发 `SYS_EVENT_WAKEUP`。**策略**在 `ui_core`。
5. **无状态 LED**：`th_bsp_led_*` 保留状态机但不驱动硬件。
6. **音频惰性初始化**：ES8311 + I2S，`th_bsp_audio_init()` 失败不算致命，语音功能降级。
7. **SD / 触摸**：IDF 6.0 只允许一个 SDMMC controller，`esp_hosted` 已占用它，因此 SD 不走
   `bsp_sdcard_mount()`，而是复用 controller 挂载 slot 0（空 `host.init` + `sdmmc_host_deinit_slot(SDMMC_HOST_SLOT_0)`，
   片上 LDO ch4，重试 3 次；失败释放 LDO 并回退 LittleFS）。GT911 先用 `i2c_master_probe`
   探测 `0x5D` 再探测 `0x14`（本板实际为 `0x14`；`bsp_touch_new()` 硬编码 `0x5D` 不可用），
   触摸失败只告警，不阻塞 UI。

## 测试方法

```powershell
.\tools\build.ps1 build
.\tools\flash.ps1 -Port COM32 -Monitor
```

期望日志：

```
I (xxx) TH:bsp: ready: 1024x600 MIPI-DSI, tear-avoid=triple-full (draw buffers in PSRAM), ppa=1, brightness=100%
I (xxx) TH:bsp: GT911 ready at 0x14
I (xxx) TH:bsp_input: idle timeout 30 s
```

- 屏幕应出现深色背景 + 顶部状态栏（属 `ui_core`）。
- 30 s 无操作进入待机小眼睛，触摸后恢复。
