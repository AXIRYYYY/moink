# PATCHES.md — 我们对官方 MoInk 的改动清单

> 基线：`atunverse/moink` tag **R1.4.4**（commit 02e8781；含我们回馈并已合入的 PR #14/#16）
> 分支：`custom`（天气定制，2026-12-22 从 moink-src 移植）
> 目的：每次合并官方更新时，照这份清单逐条核对，保证我们的改动不丢。
>
> **规矩**：以后每改一个官方文件，先在这里登记；蓝牙相关代码只写新文件（见 `ble` 分支）。

## 一、改动总表（官方文件被修改的部分）

| # | 文件 | 改了什么 | 为什么 | 合并时注意 |
|---|---|---|---|---|
| 1 | `CMakeLists.txt` | +2 行 `set(EXTRA_COMPONENT_DIRS .../src)` | 让原生 `idf.py` 能编译 | 若官方也加同配置，保留一份即可 |
| 2 | `src/CMakeLists.txt` | 源文件加 `almanac.c pixelfont.c pixelfont_draw.c`；REQUIRES 加 `esp_driver_gpio esp_driver_spi esp_http_client` | 新模块与驱动依赖 | 官方新增源文件时两边都要保留 |
| 3 | `src/weather_client.h` | 新增字段：体感/风/日出日落/分时/未来3天/AQI/降水% 等 | 综合看板要展示这些 | 官方若改结构体，按字段名手工合并 |
| 4 | `src/netdata.c` | +193 行：Open-Meteo 补全取数（体感/分时/日出日落/降水%/风级/AQI，重试≤3次） | 原版天气字段不够看板用 | 官方若改取数逻辑，保留 Open-Meteo 补全段 |
| 5 | `src/ui.h` | +3 行：`#define UI_TPL_DAILY 8` | 综合看板模板编号 | — |
| 6 | `src/ui.c` | +302 行：综合看板 tpl=8 绘制（大字像素风：日期黄块+当前天气+体感/湿度/风/降水/穿衣/空气+分时8段+未来3天+一周条+农历/节气/节日倒计时+日出日落），含 `px_fit` 溢出保护 | 用户要的每日综合看板 | 官方若重排模板，把 tpl=8 段整体搬过去 |
| 7 | `src/font_bitmap.c` | 字库从 ~435 扩到 475 字形（补 40 字，SourceHanSansCN-Medium.otf 生成） | tpl=8 用到的汉字 | 官方若更新字库，用 `tools/gen_font.py` 重生成 |
| 8 | `src/epd_drv.h` | +1 行：`bool epd_vrot(void);` | 对外暴露 vrot 快照值 | — |
| 9 | `src/epd_drv.c` | +34/-10 行：BUSY 下降沿判刷新失败；vrot 整轮快照（打包/写屏同值）；DRF 重试 | 刷新偶发上下颠倒/不刷的容错 | 官方若改刷新时序，保留这三处 |
| 10 | `src/fb.c` | 4 处 `-1` 改 `-2`：区分「打包阶段失败」 | 上层据此决定能否重试显示 | 语义改动，合并时注意官方新返回值 |
| 11 | `src/screen.c` | +70/-8 行：常在线模式（sleep_s=0 时在线任务每 30 秒检查→重绘）；刷新失败复用已打包帧每 30 秒重试，30 分钟后才重取数 | 常在线 + 刷屏失败自动重试 | 官方若改 screen 任务，保留这两条逻辑 |
| 12 | `src/main.c` | ① `/api/settings` 返回加 `evrot`；② `/api/weather` 输出扩到 560 字节含全部新字段；③ `power_set_auto_wake` 条件改（常在线模式不强制深睡） | 给页面/看板供数据 + 常在线 | 三处小改，按注释定位 |
| 13 | `src/settings.c` | 1 行：`sleep_s` 默认值 `SETT_SLEEP_3MIN` → `0`（常在线） | 新板没配网时不会 3 分钟睡死 | 官方改默认值时保留我们的 0 |
| 14 | `page/src/01-style.css` | +5 行：tpl=8 卡片样式 | 页面加综合看板卡片 | — |
| 15 | `page/src/02-body.html` | +4 行：`data-tpl=8` 卡片 | 同上 | — |
| 16 | `src/index_html.h`、`page/index.html`、`page/index.dev.html` | 由 `page/build.py` + `tools/make_index_header.py` 重建 | 页面源码变更后的产物 | **别手改**，改 page/src 后重生成 |
| 17 | `.gitignore` | 追加 `build/`、`sdkconfig` 两行 | 官方漏了这两项，防止本机编译产物误入库 | 合并时保留这两行 |

### 蓝牙定制（`ble` 分支，2026-12-22 步骤 3）

| # | 文件 | 改了什么 | 为什么 | 合并时注意 |
|---|---|---|---|---|
| 18 | `sdkconfig.defaults` | 打开 NimBLE（只 Peripheral+Broadcaster、MTU 247、静态配对码、绑定加密）+ 体积裁剪（关 GATT client / 5.0 扩展 / 各标准服务） | 蓝牙外设，且要塞进 OTA 槽 | 官方若改 sdkconfig.defaults，保留 BT_* 段 |
| 19 | `partitions.csv` | ota_0/ota_1 各 0x160000→0x180000；scratch 0x2D0000→0x310000；store 0x2F0000→0x330000、0x110000→0xD0000（8→6 槽） | NimBLE 让 app 到 1469KB，超出原 1408KB 槽（上游文档方案 C） | 分区表只能整包线刷（或写 0x8000+0x10000 不碰 NVS）；官方若也调分区，两边对齐 |
| 20 | `src/settings.h/.c` | 新增 `ble_on` 字段（NVS 键 `ble_on`，默认 0）+ `settings_set_ble()` | BLE 开关，默认关不影响现役 | 官方若改 settings 结构，把字段/函数带上 |
| 21 | `src/main.c` | include `ble_svc.h`；app_main 一行钩子 `if (ble_on) ble_svc_start()`；`/api/info` 加 `ble_on/ble_run/ble_pass`；`/api/settings` 读写 `ble_on` | 启动与观测 | 按注释定位四处 |
| 22 | `src/CMakeLists.txt` | 加 `ble_svc.c` 源文件 + `bt` 依赖 | 编译新模块 | 官方若加源文件两边都保留 |
| 23 | `src/settings.c`（顺带修上游 bug） | 修 `ESP_LOGI("remote mode=%u url='%s' slot=%d", ...)` 参数与格式串不匹配（`%u` 收到字符串指针、`%s` 收到整数） | 开 INFO 日志时必崩（Load access fault）——上游潜伏 bug，我们调试 BLE 时踩到 | 官方若修了同一处，保留官方版即可 |
| 24 | `src/main.c` | `ble_on=1` 纯蓝牙模式（不起 WiFi；且永不走自动唤醒/永不深睡：idle_monitor 跳过、auto_wake 强制关）；另 `sleep_s==0` 常在线模式强制不进自动唤醒档 | BLE+WiFi 共存堆仅 ~24KB 且 NAPT 断言崩；软重启后 wake_src 误判 TIMER 致 180s 深睡（.236 网页失联、.207 BLE 断，2026-12-23/24 两次踩坑） | 官方若改 app_main 网络初始化/唤醒档判断，保留这几处 |
| 25 | `src/ui.c`（修上游 bug） | 删掉 `s_strip_flip` 与 emit_strip 里的 vrot 翻转，自渲染旋转固定 `portrait ? ROTATION_270 : ROTATION_0` | 上游 R1.4.3 画图层与写屏层各翻 180° 两次相抵，vrot 开关对自渲染模板无效；改为写屏层唯一生效 | 官方若修同一处，保留官方版并回测 vrot |
| 26 | `src/frame.h`、`src/frame.c` | 新增 `frame_ble_commit(w,h)`：与 `/api/frame` 同一收尾（scr_flush → 解锁 → 置几何 → 唤醒 display_task） | BLE 推图通道（步骤 4）复用 HTTP 收帧/显示链路 | 官方若重构 frame 收尾，把该函数同步 |
| 27 | `src/version.h` | `MOINK_VERSION` 加 `-bleN` 后缀（当前 `R1.4.4-ble2`；契约 api=2 不变） | 设备 `/api/info` 一眼能看出是蓝牙定制版（发布标签同名） | 官方升版时按 `R<上游版本>-bleN` 延续 |
| 28 | `README.md`（仅 ble 分支） | 顶部加「本 fork 说明」块（指向 BLE-README/PATCHES/Release/分支结构） | 让 fork 首页一眼看出是蓝牙定制版（默认分支切到 ble 后显示） | 官方若改 README 顶部，保留该说明块在最前 |

### R1.4.4-ble2 第一批整改（2026-12-25 六方评审 A1~A4）

| # | 文件 | 改了什么 | 为什么 | 合并时注意 |
|---|---|---|---|---|
| 29 | `src/power.c/.h`、`src/main.c` | **A1**：`power.c` 加 `RTC_DATA_ATTR s_soft_restart`（`power_restart()` 置 1）+ `power_soft_restart_take()`；`main.c` 判完 `s_wake_src` 立刻取走→强制 `WAKE_SRC_POWER_ON`、`s_wake_bits=0` | 软重启（100ms 深睡模拟复位）醒来恒带 TIMER 位 → 被误判「定时唤醒」→ auto_wake 打开 → 180s 窗口到点强制深睡（EXIT_BLE 后失联的根因） | 官方若重构唤醒来源判定，保留这次调用（须在 `power_set_auto_wake` 之前） |
| 30 | `src/ble_svc.c` | **A2**：`BLE_GAP_EVENT_DISCONNECT` 分支加 `if (s_rx_active) ble_rx_reset(true); s_status_sub=false;` | 传图中途断线要收掉半截会话、还帧锁；否则独占帧锁悬空，本机看板重绘/按键全卡 | — |
| 31 | `src/ble_svc.c` | **A3**：EXIT_BLE 改为「写 ble_on=0 → 发 idle 通知 → 等 60ms → `ble_gap_terminate` → DISCONNECT 事件里再 `power_restart`」（原为 200ms 裸重启） | 优雅断链，客户端看到正常断开而非凭空消失 | — |
| 32 | `src/settings.h/.c`、`src/ble_svc.c`、`src/ui.c`、`src/ui.h`、`src/main.c` | **A4a**：`ble_pass` 字段（NVS 键）+ 首次随机 6 位生成（`esp_random()%1000000`）+ `settings_ble_pass()`；`ble_ensure_identity()` 改读 NVS（删 MAC 推导）；新增 `ui_emit_ble_passkey()`（「连接配对」+ 132 号 6 位数字）+ `ble_code_task`（BLE 模式开机刷屏）；BLE 模式下跳过 `screen_boot()`；`ble_svc_start` 加 LOGE 打配对码 | 旧配对码=f(MAC) 且公式公开（钥匙贴门上）；新码随机+屏显，忘码拔插 USB 重看 | 官方无蓝牙，无冲突 |
| 33 | `src/settings.c`、`src/main.c` | **A4b**：已配置设备（setup_done=1）且 `ap_pass` 为空 → 随机 8 位热点密码存 NVS（热点变 WPA2）；首次配置前保持开放（否则新手连不上热点）；`/api/info` 加 `ap_pass` 字段 | 开放热点连上就能读配对码/推图/改设置 | — |
| 34 | `src/settings.c` | **A4c**：`settings_factory_reset()` 额外擦 NimBLE 的 NVS 命名空间 `nimble_bond`（`#if CONFIG_BT_ENABLED` 包住） | 恢复出厂原本擦不到蓝牙绑定，旧钥匙永存 | — |
| 35 | `sdkconfig.moink` | **A3配置**：把 `sdkconfig.defaults` 的 36 行 `CONFIG_BT_*` 同步进 `sdkconfig.moink`（原为 `# CONFIG_BT_ENABLED is not set`） | PlatformIO 以 `sdkconfig.<env>` 为准：清缓存重编会产出「没有蓝牙的固件」 | 两份 BT 配置必须同步维护 |
| 36 | `BLE-README.md` | 版本 R1.4.4-ble2；配对码改随机+屏显+忘码重看+恢复出厂换码；热点密码；断链修复说明 | 文档同步 | — |

### R1.4.4-ble2 第二批提速 + 架构收尾（2026-12-25）

| # | 文件 | 改了什么 | 为什么 | 合并时注意 |
|---|---|---|---|---|
| 37 | `src/ble_svc.c` | **提速**：`BLE_CHUNK_MAX` 200→240；INFO 的 `max_chunk` 如实报 240 + 新增 `rx_active`；收包每 32 包发 `rx` 进度通知；STATUS 加 `BLE_GATT_CHR_F_READ\|READ_ENC` 返回最近状态（`s_last_status` / `ble_last_status()`）；CONNECT 与 ENC_CHANGE 后 `ble_request_fast_conn()`（`ble_gap_update_params` itvl 12~24=15~30ms、latency 0、timeout 300）；BEGIN 时若 `frame_displaying()` 立即回 err 15 | 六方评审提速三连（70s→实测 6~8s）+ 秒级失败感知 + 刷屏中不冻蓝牙栈 | — |
| 38 | `src/ble_svc.h/.c`、`src/main.c` | 新增 `ble_mode_active()`；main.c 里纯蓝牙判断统一走它（idle_monitor 跳睡 / 启动分支 / 跳过看板 boot）；纯蓝牙模式不启动 httpd | 存量改动收拢、减小上游合并冲突面；httpd 在无网卡模式下白占堆 | 官方若改 app_main 网络初始化/httpd 启动，保留此判断 |
| 39 | `src/settings.c` | def2 迁移修正：只在老设备（NVS 已有 `sleep_s` 键）才迁移成 180s+关机；全新设备保留 DEFAULTS（常在线 sleep_s=0） | 原迁移把新板也写成 180s 关机，盖掉 custom 的常在线默认 | — |
| 40 | `tools/ble_push.py`、`moink-dashboard/ble_transport.py`、`render.py`、`config.json`、两个 bat | 扫描见目标即返回（不再等 6s）；chunk 读 INFO 自适应（240/200）；突发流控（no-response×32 + 进度通知对账）；BEGIN/END 全程检查 err（err 15 自动重试 3 次）；每 10% 打进度；config.json 加 `ble_name` 并按它选板；bat 失败文案改蓝牙提示 | 第二批体验项（进度/秒级报错/选板/扫描提速） | dashboard 非 git 仓库，单独备份 |

## 二、新增文件（官方没有的，合并零冲突）

| 文件 | 行数 | 用途 |
|---|---|---|
| `src/pixelfont.c/.h` | 808+30 | 像素字库（432 字形数据 + 查询接口） |
| `src/pixelfont_draw.c` | 84 | 像素字绘制（大字号） |
| `src/almanac.c/.h` | 145+31 | 农历/节气/节日（离线 2025-2074） |
| `src/almanac_data.h` | 696 | 农历/节气数据表 |
| `page/src/45-screen.js` | 327 | 页面「刷屏/看板」逻辑 |
| `src/ble_svc.c/.h` | ~600 | BLE GATT 服务（Service `6d6f696e-…-0001`：INFO/CTRL/DATA/STATUS）；步骤4 推图协议：CTRL BEGIN/END/ABORT/EXIT_BLE + DATA 分片(seq LE u32+≤200B) + CRC16 校验 → `frame_ble_commit`；动态配对码(DISP 注入) + 绑定 + 写加密 |
| `BLE-README.md` | ~110 行 | 蓝牙定制版使用/刷机/配对/协议说明（发布用） |
| `tools/ble_push.py` | ~140 行 | 独立推图脚本（bleak，扫 MoInk-*/配对已就绪/分片推图） |

## 三、未移植的文件（有意跳过）

| 文件 | 原因 |
|---|---|
| `sdkconfig` / `sdkconfig.old` | 本机生成物，已在 .gitignore；由 `sdkconfig.defaults` 重新生成 |
| `fonts/SourceHanSansCN-Medium.otf` | 字体源文件（大二进制），重新生成字库时按 `fonts/README.md` 下载 |
| `docs/images/preview-*.png` | 文档预览图，不影响功能，保留官方版 |

## 四、合并官方更新的标准流程

1. `git fetch upstream`
2. `git checkout custom && git merge upstream/main`
3. 冲突 → 照上表逐条核对保住改动
4. `idf.py build` 通过 → 备用板刷整包（merged 写 0x0）验收：取数 / tpl=8 渲染 / 30 分钟自刷新
5. 通过后推回 fork，并在本文件补记本次合并

## 五、合并记录

| 日期 | 上游基线 | 合并到 | 冲突与处理 |
|---|---|---|---|
| 2026-12-25 | R1.4.4（02e8781） | custom（5407658） | ①`src/ui.c` emit_strip：上游已合 PR #14（画图层不再翻转），删 custom 旧快照变量 `s_strip_flip`（3 处），取上游版；②`src/main.c` power_set_auto_wake：custom 的 `screen_auto_enabled()` 条件与上游 PR #16 的 `sleep_s != 0` 合并为 `(TIMER || screen_auto_enabled()) && sleep_s != 0`；③`page/src/45-screen.js` 两分支各自新增同名文件：取上游新版（R1.4.3-21 删 tplAuto 复选框；custom 在该文件无独有改动）；④`src/index_html.h` 用 `page/build.py` + `tools/make_index_header.py` 重生成（版本号 R1.4.4，校验 PASS） |
| 2026-12-25 | 同上（custom→ble） | ble | ①`README.md`：上游 R1.4.4 重写简介，保留顶部 fork 说明块并改为基于 R1.4.4、注明 PR #14/#16 已合入上游；②`src/main.c`：`power_set_auto_wake(!ble_on && !always_online && (TIMER \|\| screen_auto_enabled()))` 同时保留 BLE 不自动唤醒 + 上游 PR #16 条件；③`src/ui.c`：双方同样修法，取其一（写屏层唯一翻转）；④`src/version.h`：`R1.4.4-ble2`（下一个 Release 名） |

**注**：PR #14（vrot 画图/写屏两次 180° 相抵）与 PR #16（sleep_s=0 软重启 180s 强制深睡）已随上游 R1.4.4 合入；本 fork 的 `ble` 分支里对应修复由上游代码承载，不再单独列为 fork 改动。
