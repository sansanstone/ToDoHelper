# ToDoHelper

运行在 **ESP32-P4 Function EV Board**（1024×600 MIPI-DSI 触屏，板载 ESP32-C6 提供 Wi-Fi）上的桌面待办与学习终端，配套内嵌局域网网页控制台、公网 WSS 中继和 Android 客户端（[`mobile_app/`](mobile_app/README.md)）。

当前版本：`2.5.0`（见 [`version.txt`](version.txt)）· 变更记录：[`CHANGELOG.md`](CHANGELOG.md) · 接口文档：[`docs/API.md`](docs/API.md)

## 功能

- **待办 & 番茄专注**：双栏看板、优先级/截止日筛选、专注计时器、双槽原子写防断电丢数据。
- **日历 & 课程表**：月历与课表左右滑动切换；课表支持周览/今日双视图、周次步进、单双周过滤、周末显示开关，网页与手机端可直接导入 WakeUp（`.wakeup_schedule` / `.ics`）和 JSON。
- **单词背诵**：内置 SSP-MMC 间隔重复记忆、多词书（`.jsonl`/`.json`）与生词本，可选对接墨墨背单词云端队列。
- **AI 与语音**：接入 DeepSeek（Function Calling 控制待办/课表/专注/生词本/设备），支持离线唤醒词「你好小智」（`esp-sr` WakeNet10，可随时在设置关闭释放内存）、ASR 语音识别与可配置 TTS 播报。
- **站点动态 & 天气**：左右滑查看 GitHub 贡献热力图（含头像）与个人博客文章；Open-Meteo 免 Key 实时天气与预报。
- **待机小眼睛 & 远程管理**：程序化矢量表情待机屏、夜间护眼、永不休眠；内置 `http://todohelper.local/` 网页控制台（支持 Wi-Fi OTA 升级与回滚保护）及液态玻璃风格 Android 客户端。

## 硬件与环境

- **开发板**：ESP32-P4 Function EV Board（ESP32-P4 RISC-V，1024×600 MIPI-DSI 触屏 EK79007 + GT911 触摸，ES8311 音频，16 MB Flash + 片内 PSRAM；板载 ESP32-C6 模组通过 SDIO 提供 Wi-Fi）
- **依赖框架**：ESP-IDF v6.0.0 + LVGL 9.5.0 + `esp_lvgl_adapter 0.5.3` + `esp32_p4_function_ev_board 5.0.3` + `esp_hosted 3.1.0` / `esp_wifi_remote 1.6.5` + `esp-sr 2.6.0`
- **存储**：优先挂载 FAT32 SD 卡（`/sdcard/todohelper/`），无卡自动回退片内 2 MB LittleFS
- **分区**：`ota_0` (3.875 MB) / `ota_1` (4.06 MB) / `storage` (2 MB) / `model` (4 MB) / `assets` (1.9 MB)，详见 [`partitions.csv`](partitions.csv)

## 构建与烧录

```powershell
# 构建固件（改动 assets/ui 或增删组件后先跑 reconfigure）
.\tools\build.ps1 build
.\tools\build.ps1 reconfigure

# 烧录（走 flash.ps1：--chip esp32p4、921600 + stub 压缩，读取 build/flash_args）
.\tools\flash.ps1 -Port COM32 -NoBuild
```

- 托管组件（`esp_lvgl_port` / `esp_lvgl_adapter` / `esp_lcd_ek79007` / BSP 等）按 IDF 6.1 API 编写，`tools/build.ps1` 每次构建前会自动运行 `tools/patch_idf60_components.py` 施加 IDF 6.0 兼容补丁，无需手工处理。
- 本板 ESP32-P4 为 rev v1.0，`sdkconfig.defaults` 已固定 `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y` / `CONFIG_ESP32P4_REV_MIN_100=y`；升级 IDF 后不要删除。
- 板载 ESP32-C6 需要匹配 `esp_hosted 3.1.0` 的协处理器固件；出厂固件可能上报 `coprocessor=0.0.0` 并打印版本不匹配告警（Wi-Fi 扫描仍可用），连接不稳定时请通过 C6 的 USB 口更新 C6 固件。
- GT911 触摸在本板 I2C 地址为 `0x14`，`components/bsp` 会自动先探测 `0x5D` 再探测 `0x14`。SD 卡挂载复用 `esp_hosted` 已占用的 SDMMC controller（详见 `AGENTS.md` §6.4）。
- 串口抓日志：`python tools\monitor_capture.py --port <COMx> --seconds 30 --out build\boot.log`
- 重建中文字库：`python tools\gen_cjk_font.py`
- 联网后在局域网浏览器打开 `http://todohelper.local/`（或设备设置页显示的 IP）即可管理数据与进行 Wi-Fi OTA。

## 文档与许可

- 开发规范、内存红线与排错速查：[`AGENTS.md`](AGENTS.md)
- 手机端构建与打包说明：[`mobile_app/README.md`](mobile_app/README.md)
- 应用层代码采用 **Apache-2.0** 许可；托管组件与 BSP 遵循各自许可证，中文字库基于 NotoSansSC（OFL）裁剪生成。
