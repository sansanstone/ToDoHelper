# AGENTS.md

本仓库（**ToDoHelper**）面向 AI 与开发者的工作手册：当前架构、构建与烧录命令、必须保留的补丁与约束、工程红线及排错速查。

> 优先级：**代码实际行为 > 本文件 > `docs/` 设计文档**。
> 当前版本见根目录 `version.txt`（`2.5.0`），变更历史见 `CHANGELOG.md`，接口细节见 `docs/API.md`。

---

## 1. 项目概览

- **硬件**：**ESP32-P4 Function EV Board**（ESP32-P4 RISC-V，1024×600 MIPI-DSI 触屏 EK79007 + GT911 触摸，ES8311 音频编解码器，16 MB Flash，片内 PSRAM，板载 **ESP32-C6** 模组通过 SDIO 提供 Wi-Fi）。
- **框架**：ESP-IDF **v6.0.0** + LVGL **9.5.0** + `espressif__esp_lvgl_adapter` **0.5.3** + `espressif__esp32_p4_function_ev_board` **5.0.3**（托管组件，IDF 6.0 兼容补丁由脚本自动施加，见 §4）。
- **网络**：板上 P4 无原生 Wi-Fi；`esp_hosted` 3.1.0 + `esp_wifi_remote` 1.6.5 在 `app_main` 之前自动初始化，把 `esp_wifi` API 通过 SDIO 路由到板载 ESP32-C6。
- **板级 BSP**：`components/bsp/` 是 `th_bsp_` 门面，封装托管组件 BSP（显示/触摸/音频/SD/亮度）；业务层只依赖门面和上层组件。
- **核心能力**：
  - 暗黑画廊 Bento UI（首页 / 双栏待办常显看板 / 天气 / 双栏日历 / 番茄专注 / 单词 SSP-MMC / AI 对话 / 左右滑双页站点动态（博客 & GitHub 热力图）/ 双栏设置中心 / 可定制待机程序化小眼睛）。
  - 顶部状态栏含 Wi-Fi、存储、系统遥测（内部 RAM / CPU / FPS）、居中时钟、天气与同步状态。
  - 局域网 HTTP + mDNS（`todohelper.local`）+ SSE 推送 + 内嵌 Web 控制台 + 公网 WSS 中转（`cloud_relay`）+ `mobile_app/` 配套移动端。
  - AI 对话（DeepSeek，支持 `deepseek-chat` Function Calling 控制待办/番茄钟/设备/生词本）。
  - 语音：本地离线唤醒词「你好小智」（`esp-sr` WakeNet10，可在设置页开关释放内存）、DeepSeek 原生 ASR 直连（60 s 上限 + 2.5 s 静音自动截断，兼容自定义 `asr_url`）、可配置 HTTP TTS 端点（DeepSeek 原生 TTS 待办）。音频走 ES8311，`voice_service` 使用 48 kHz / 立体声 / 16-bit I2S，编解码器驱动在 `set_fs` 时重配 I2S 时钟与 slot。
  - 设置页支持永不休眠（`idle_timeout=0`）、夜间护眼、唤醒词开关、OTA 升级等。

---

## 2. 组件结构与分层依赖

```text
L5  ai_service, voice_service, cloud_relay
L4  sync_server, idle_face, ui_pages, ota_service, debug_shell
L3  wifi_manager, todo_manager, focus_service, weather_service, calendar_service, word_service, site_service
L2  ui_assets, ui_core
L1  http_router, storage_manager, bsp
L0  sys_utils
--------------------------------------------------> 依赖只能向下
```

- L3 业务组件之间**不得**互相 `REQUIRES`，统一通过 `sys_utils` 事件循环或 `sys_notify()` 通信。
- HTTP 路由由各业务组件向 L1 `http_router` 反向注册，`sync_server` 只负责生命周期与鉴权。
- `ui_pages` 为组合层，可依赖任意非 UI 组件；业务组件不得依赖 `ui_core` / `ui_assets` / `idle_face`。
- `mobile_app/` 为独立前端工程。当前工程已移除 S31 专用的 `components/esp_cam_sensor`。

---

## 3. 本机环境与常用命令

| 项 | 值 |
|---|---|
| IDF 路径 | `D:\esp\v6.0\esp-idf`（ESP-IDF **v6.0.0**） |
| 工具路径 | `%USERPROFILE%\.espressif`（`IDF_TOOLS_PATH`） |
| Python Venv | `%USERPROFILE%\.espressif\python_env\idf6.0_py3.11_env\Scripts\python.exe` |
| 开发板串口 | 当前机器为 **COM32**（Silicon Labs CP210x）；用设备管理器确认，COM34 是旧 S31 时期的默认值 |

### 3.1 构建

```powershell
# PowerShell（推荐，自动激活 IDF 6.0 并施加组件补丁、日志写入 build_last.log）
.\tools\build.ps1 build

# 重新生成配置（改动 assets/ui/、增删组件或修改 idf_component.yml 后）
.\tools\build.ps1 reconfigure

# Git Bash
bash tools/build.sh build
```

- `tools/build.ps1` 设置 `IDF_PATH` / `IDF_TOOLS_PATH` / `IDF_GITHUB_ASSETS=dl.espressif.com/github_assets`，执行 `export.ps1`，然后运行 `tools/patch_idf60_components.py`，最后调用 `$IDF_PATH\tools\idf.py`。
- 本机 IDF 源码目录未初始化完整 git submodule（GitHub 不可达），`build.ps1` 设置 `IDF_SKIP_CHECK_SUBMODULES=1`；已手动补齐 tlsf/unity/CMock/protobuf-c。
- 编译标准：`Project build complete.` 且 0 警告（`-Werror` 开启）。
- 当前 app 约 3.26 MB，OTA 槽位上限 0x3E0000（3.875 MB）。

### 3.2 烧录（使用 `tools/flash.ps1`）

```powershell
.\tools\flash.ps1 -Port COM32 -NoBuild   # 921600 + stub 压缩烧录（读取 build/flash_args，--chip esp32p4）
.\tools\flash.ps1 -Port COM32 -Monitor  # 构建 + 烧录 + 打开监视器
```

- 烧录脚本读取 `build/flash_args`（bootloader 0x2000、分区表 0x8000、otadata 0xF000、app 0x20000、srmodels 0xA10000、assets 0xE10000），不硬编码镜像偏移。
- 串口通信失败先确认板子已上电、USB 线接在 UART/CP210x 口（非仅 USB-JTAG）、COM 号正确；必要时按住 BOOT 再点 RST 进入下载模式。
- 板载 ESP32-C6 需要运行与 `esp_hosted` 3.1.0 匹配的协处理器（slave）固件；若启动日志报 ESP-Hosted 版本/握手失败，先更新 C6 固件（C6 有独立 USB 口）。

### 3.3 调试与工具

```powershell
# 复位并抓取串口日志（脚本化替代 idf.py monitor）
& "$env:USERPROFILE\.espressif\python_env\idf6.0_py3.11_env\Scripts\python.exe" tools\monitor_capture.py --port COM32 --seconds 30 --out build\boot.log

# 远程 UI / 设备调试 shell（需开启 debug_shell；DSH_IP 可跳过从日志找 IP）
bash tools/dsh.sh page settings

# 重新生成 CJK 子集字库（默认 GB2312 一级 3755 字 + IPA，自带 validate_font 校验）
& "$env:USERPROFILE\.espressif\python_env\idf6.0_py3.11_env\Scripts\python.exe" tools\gen_cjk_font.py
```

---

## 4. 必须保留的补丁与依赖约束

1. **`tools/patch_idf60_components.py`（构建时自动执行）**
   - 多数托管组件按 IDF 6.1 API 编写，而本机是 IDF 6.0.0。脚本幂等地修补：
     - `esp_lvgl_port`：`on_frame_buf_complete` ↔ `on_refresh_done` 的版本判断；
     - `esp_lvgl_adapter`：`esp_efuse_is_flash_encryption_enabled` 的版本判断（IDF 6.0 用 `esp_flash_encryption_enabled`）；
     - `esp_lcd_ek79007`：DPI 配置用 `in_color_format`/`out_color_format` 取代 `pixel_format`，去掉已移除的 `use_dma2d` 标志；
     - `esp32_p4_function_ev_board`：`LCD_COLOR_PIXEL_FORMAT_RGB565` 兼容别名；
     - `esp-dl` JPEG 相关版本保护 `6,1,0` ↔ `6,0,0`。
   - 该脚本由 `tools/build.ps1` 在每次 `idf.py` 调用前运行，所以 `managed_components/` 被重新拉取/解压后无需手工补丁；直接运行 `idf.py` 会绕过它，不要这样做。
   - `patches/esp_lvgl_adapter_idf61_support.patch` 仅保留作 S31/IDF 6.1 时期的历史参考，当前构建不使用。
2. **依赖版本锁定（`main/idf_component.yml`）**
   - `espressif/esp-sr: "==2.6.0"` 与 `espressif/esp-dl: "==3.3.15"` 必须配套锁定（`esp-dl 3.3.16` 移除了 `cmake/compile_register.cmake`，会导致 `esp-sr 2.6.0` 构建失败）。
   - `espressif/esp32_p4_function_ev_board: "5.0.3"`、`espressif/esp_lvgl_adapter: "0.5.3"`、`lvgl/lvgl: "9.5.0"`、`espressif/esp_hosted: "3.1.0"`、`espressif/esp_wifi_remote: "1.6.5"`。
   - ESP-IDF v6.0 无内置 `json` 组件，一律依赖 `espressif/cjson`（组件名 `cjson`）。

---

## 5. 分区布局与发版规范

### 5.1 16 MB Flash 分区表（`partitions.csv`）

| 分区 | 偏移 | 大小 | 说明 |
|---|---|---|---|
| `ota_0` / `ota_1` | `0x20000` / `0x400000` | `0x3E0000` / `0x410000` | 双 OTA 槽位，app 上限受较小槽位 **3.875 MB** 约束（当前 ~3.26 MB，余量 ~16%） |
| `storage` | `0x810000` | `0x200000` (2 MB) | 片内 LittleFS（无 SD 卡时的回退存储） |
| `model` | `0xA10000` | `0x400000` (4 MB) | `esp-sr` 唤醒模型分区（`srmodels.bin`） |
| `assets` | `0xE10000` | `0x1F0000` (~1.9 MB) | `esp_mmap_assets` 打包的 PNG 图标 + 零拷贝 mmap 中文字体 `ui_cjk.ttf` |

### 5.2 版本号与公网脱敏

- 固件版本唯一来源为 `version.txt`（三段式：破坏性/存储/API 变更升 MAJOR；新增用户功能升 MINOR；修 bug/优化升 PATCH）。
- 推送到公网仓库前确保无真实凭据、无真实热点 SSID/网段/未打码 MAC、无跟踪的 `.log`/`.bin`/`.elf`。

---

## 6. 工程红线与避坑铁律

### 6.1 内存与任务栈（内部 RAM 仍是紧张资源）
- **`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=4096`**（不可删）：防止 Wi-Fi/协议栈/DMA 小分配抽干内部 RAM 导致 mDNS/I2S/SD DMA `ESP_ERR_NO_MEM`。
- **LVGL 缓冲走 `ESP_LV_ADAPTER_TEAR_AVOID_MODE_TRIPLE_FULL`**：复用面板 PSRAM 帧缓冲，内部 RAM 占用为 0；要求 `CONFIG_BSP_LCD_DPI_BUFFER_NUMS=3`（面板创建 3 个帧缓冲）且 adapter profile `buffer_height=50`、`use_psram=true`。
- **凡可能写 Flash / NVS 的任务，栈必须在内部 RAM**（`stack_in_psram=false`）：写 Flash 时会关 cache，PSRAM 栈会立刻触发 `esp_task_stack_is_sane_cache_disabled()` 崩溃。LVGL 渲染任务栈需 ≥ **32 KB**（FreeType 光栅化需求），在 `th_bsp_init()` 里通过 `esp_lv_adapter_init()` 提前设置。
- **后台工作线程默认按需创建 + 空闲自删（`vTaskDelete(NULL)`）**：避免长期闲置占用内部 RAM（`todo_manager` / `word_service` / `focus_service` / `calendar_service` / `wifi_manager` / `page_word` 均已遵循）。
- **大缓冲与批量 JSON 走 PSRAM**：外部 JSON 解析一律调用 `sys_json_parse(json, max_depth)`（避免深层嵌套爆栈），且启动期已通过 `sys_json_use_psram()` 将 cJSON 挂钩到 PSRAM。

### 6.2 UI 与 HTTP 并发规则
- **LVGL 线程安全**：任何 LVGL API 必须在 LVGL 任务内或持有 `ui_lock()` 时调用；跨线程更新走 `ui_run_async()` / `ui_event_bind()`。
- **禁止在 LVGL 回调里做阻塞操作**（写 NVS/SD、网络请求、打开/关闭音频或 WakeNet 均须交给独立后台任务）。
- **严格脏检查**：所有定时刷新（状态栏、时钟、卡片）写文本/样式前先对比缓存，未变化不触发重绘。
- **重型页面 `on_hide()` 释放动态内容**，保留轻量外壳，`on_show()` 从内存缓存重建。
- **`esp_http_server` 长耗时/流式 handler 必须异步化**：使用 `httpd_req_async_handler_begin()` 交由独立任务处理，结束必调 `httpd_req_async_handler_complete()`，否则阻塞整个 httpd。
- **HTTPS 任务栈 ≥ 8 KB**：`esp_http_client` 的 mbedTLS 握手直接消耗调用者栈。
- **`ui_dialog_confirm()` 回调里先做业务再 `lv_msgbox_close()`**：同步删除会中止同次点击的后续回调。
- **屏幕尺寸按 1024×600 适配**：布局用 `ui_screen_width()` / `ui_screen_height()`，不要写死 800×480。待机小眼睛的触摸命中与余光方向用 `components/idle_face/src/idle_face_touch.c` 的 `touch_screen_size()` / `touch_eye_scale()`，尺寸来自 `CONFIG_TODOHELPER_IDLE_EYE_WIDTH`（默认 150）/ `CONFIG_TODOHELPER_IDLE_EYE_GAP`（默认 96）；氛围雨滴用 `lv_display_get_default()` 的分辨率。

### 6.3 不可删的 `sdkconfig.defaults` 配置
1. `CONFIG_LOG_MAXIMUM_EQUALS_DEFAULT=n` 与 `CONFIG_LOG_MAXIMUM_LEVEL_VERBOSE=y`：S31 时代用于规避 `sections.ld` `.rodata_wlog_*` 链接错误，P4 上保留（只改编译期保留，`LOG_DEFAULT_LEVEL` 仍为 INFO，运行期可临时提高级别）。
2. `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=4096`。
3. FreeType 配套项（`LV_USE_FREETYPE` / `ESP_LVGL_ADAPTER_ENABLE_FREETYPE` / `SMALL_RENDER_POOL` / `MINIMAL_BUILD`）与 32 KB 内部渲染栈。
4. `CONFIG_BSP_LCD_TYPE_1024_600=y` 与 `CONFIG_BSP_LCD_DPI_BUFFER_NUMS=3`（TRIPLE_FULL 需要）。
5. `CONFIG_ESP_HOSTED=y`（`esp_hosted` 自动初始化把 Wi-Fi 路由到板载 C6）；相关 SDIO 引脚/时钟/复位脚由组件 Kconfig 默认给出，可在 `sdkconfig` 核对。
6. `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y` 与 `CONFIG_ESP32P4_REV_MIN_100=y`：本板芯片为 ESP32-P4 **rev v1.0**，IDF 6.0 默认最低 rev v3.1，生成的 bootloader 会被 esptool 以 `requires chip revision in range v3.1 - v3.99` 拒绝。

### 6.4 硬件与存储约束
- **无 RTC 电池**：断电不走时，SNTP 校时前 `sys_time_ts()` 返回 0，UI 需明确显示未同步。
- **背光为真实 LEDC PWM**：通过 `bsp_display_brightness_set(percent)` 调光（GPIO 由 BSP 配置），软件黑色遮罩调光已移除；`th_bsp_set_brightness()` 同时发布 `SYS_EVENT_BRIGHTNESS`。
- **无用户按键 / 无状态 LED**：P4 Function EV Board 没有 S31 的 ADC 按键与状态灯；`th_bsp_buttons_start()` 返回 `ESP_ERR_NOT_SUPPORTED`，`th_bsp_led_*` 只维护状态机不驱动硬件，调用方不得据此报错。
- **触摸可选**：GT911（I2C SDA=7/SCL=8）。`th_bsp.c` 的 `touch_init()` 先探测 `0x5D`，无应答再探测 `0x14`（本板实际地址为 `0x14`；BSP 的 `bsp_touch_new()` 硬编码 `0x5D`，在本板会初始化失败），成功后再用 `esp_lv_adapter_register_touch` 注册（scale 1.0）。失败只告警，UI 仍可启动。
- **音频**：ES8311（I2C，I2S0，PA GPIO53）由 `bsp_audio_init()` / `bsp_audio_codec_speaker_init()` / `bsp_audio_codec_microphone_init()` 惰性初始化；`th_bsp_audio_init()` 失败不致命，语音功能降级。
- **SD 卡优先（`/sdcard/todohelper/`），拔卡回退片内 LittleFS**：IDF 6.0 只允许一个 SDMMC host controller，而 `esp_hosted` 启动时已通过旧版 `sdmmc_host_init()` 占用它（slot 1），因此 `bsp_sdcard_mount()` 必然报 `no available sd host controller`。`th_bsp_sdcard_mount()` 直接用共享 controller 挂载 slot 0：`bsp_sdcard_get_sdmmc_host(SDMMC_HOST_SLOT_0, …)` 后把 `host.init` 换成空实现、`host.deinit` 设为 `sdmmc_host_deinit_slot(SDMMC_HOST_SLOT_0)`，`host.pwr_ctrl_handle` 接片上 LDO ch4（`sd_pwr_ctrl_new_on_chip_ldo`），再 `esp_vfs_fat_sdmmc_mount()`，失败重试 3 次并释放 LDO。FatFs `mkdir` 对已存在目录返回 `EINVAL`（非 `EEXIST`），`f_rename` 不覆盖已存在目标，原子写须走 `storage_manager` 接口。
- **`assets/ui/` 必须保持扁平目录**（不可建子目录），天气图标前缀命名 `w_*.png`。

---

## 7. 高频排错速查

| 症状 | 原因与处理 |
|---|---|
| `esp_lcd_dpi_panel_event_callbacks_t` has no member `on_frame_buf_complete` / `pixel_format` / `use_dma2d` / `LCD_COLOR_PIXEL_FORMAT_RGB565` / `esp_efuse_is_flash_encryption_enabled` | 托管组件按 IDF 6.1 API 编写，IDF 6.0 兼容补丁未生效；用 `tools/build.ps1` 构建（自动运行 `tools/patch_idf60_components.py`），或手工运行该脚本后重新构建 |
| `compile_register.cmake` not found (`esp-sr`) | `esp-dl` 漂移到 3.3.16+，确保 `main/idf_component.yml` 锁定 `espressif/esp-dl ==3.3.15` |
| `Failed to connect to ESP32-P4: No serial data received` | 板子未上电/线未接 UART 口/COM 号错；本机当前是 COM32（CP210x）。确认端口，必要时按住 BOOT 再复位进入下载模式 |
| Wi-Fi 无法启动或 ESP-Hosted 报版本/握手错误 | 板载 C6 需要匹配 `esp_hosted 3.1.0` 的协处理器固件；检查 C6 固件，另核对 `sdkconfig` 的 SDIO 引脚（CLK=18/CMD=19/D0..D3=14..17/RESET=54） |
| `ESP_ERR_NO_MEM` 但总空闲有数 MB | 看的是 PSRAM；实际是内部 RAM 碎片化，检查 `SPIRAM_MALLOC_ALWAYSINTERNAL=4096` 与最大连续块 |
| 崩溃日志 `esp_task_stack_is_sane_cache_disabled()` | 在 PSRAM 栈任务里触发了 NVS/Flash 写，将任务栈改回内部 RAM |
| 网页无法打开但 `ping` 通 | 某个阻塞/SSE handler 占住了单线程 httpd，改用 `httpd_req_async_handler_begin()` |
| 随机 panic（Load access fault / Stack protection） | LVGL/HTTPS 任务栈过小（LVGL 需 32 KB，HTTPS 需 ≥ 8 KB） |
| 屏幕黑屏/花屏或 LVGL 报帧缓冲不足 | 确认 `CONFIG_BSP_LCD_TYPE_1024_600=y`、`CONFIG_BSP_LCD_DPI_BUFFER_NUMS=3`，以及 `th_bsp` 的 `tear_avoid_mode=TRIPLE_FULL` 未被改掉 |
| 触摸无响应 / 坐标偏移 | 检查 GT911 的 I2C（SDA=7/SCL=8）、`TH:bsp: touch ACK at 0x14` 日志与 `touch_cfg.scale=1.0`；本板 GT911 在 `0x14`，BSP 默认 `0x5D` 会失败，`th_bsp.c` 已自动探测两个地址 |
| esptool 报 `bootloader.bin requires chip revision in range v3.1 - v3.99` | 本板是 ESP32-P4 rev v1.0；确认 `sdkconfig.defaults` 含 `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y` 与 `CONFIG_ESP32P4_REV_MIN_100=y`，删掉旧 `sdkconfig` 后 reconfigure |
| 启动日志 `no available sd host controller` / `sd_host_create_sdmmc_controller` | 未使用共享 controller 的挂载方式；不要改回 `bsp_sdcard_mount()`，按 §6.4 用 `th_bsp_sdcard_mount()` 的共享实现 |
| `ESP-Hosted` 日志 `major version mismatch`（coprocessor 0.0.0） | 部分出厂 C6 固件版本上报为 0.0.0，Wi-Fi 扫描仍可用；若连接不稳定，通过 C6 独立 USB 口更新匹配 `esp_hosted 3.1.0` 的协处理器固件 |
| 部分汉字显示方框 / 音标空白 | 字库未加载或未合并 IPA；确认 `assets` 分区已烧录或运行 `tools/gen_cjk_font.py` |
| `tools/build.sh` 日志为空但退出码 0 | MSYS 环境变量污染或把原生 exe 接进 PowerShell 管道，改用 `.\tools\build.ps1` |
