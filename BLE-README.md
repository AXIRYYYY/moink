# MoInk 纯蓝牙定制版（R1.4.4-ble2）使用与刷机说明

> 基于官方 MoInk R1.4.4 的定制分支 `ble`：在原版之上加了「纯蓝牙模式」——
> 关掉 WiFi，全部通讯走 BLE（随机配对码 + 绑定 + 写加密），适合**只收推送图的日程屏**。
> 天气屏等自己上网的玩法仍用 WiFi 模式（同一份固件，靠设置 `ble_on` 切换）。

- 上游仓库：`https://github.com/atunverse/moink`（tag `R1.4.4`）
- 本分支所在 fork：`https://github.com/AXIRYYYY/moink`（分支 `ble`，标签 `R1.4.4-ble2`）
- 相对原版改了什么：见 [`PATCHES.md`](PATCHES.md)（逐文件清单，上游更新时照单合并）
- 两个 bug 的修复（vrot 翻转 / 不休眠软重启深睡）已回馈上游并合入 R1.4.4（PR #14/#16）

## 一、这版和原版差在哪

| 项 | 官方原版 R1.4.3 | 本版 R1.4.3-ble1 |
|---|---|---|
| 通讯方式 | WiFi 热点 / 网页传图 | **可选纯蓝牙模式**：WiFi 完全关闭，蓝牙收图 |
| 蓝牙 | 无 | NimBLE 外设，GATT 服务（设备信息 + 推图） |
| 安全 | 热点 / 网页 | **随机 6 位配对码（屏上显示）+ 绑定 + 写加密**（仅受信任电脑能推图）；已配置设备热点默认带随机密码（`/api/info` 的 `ap_pass` 可查） |
| 分区表 | OTA 槽 0x160000×2、图库 8 槽 | OTA 槽 0x180000×2（1.5MB）、图库 6 槽（给 app 让出 128KB 装蓝牙栈） |
| 顺带修复 | — | ①上下颠倒(vrot) 开关对自渲染模板无效（上游两次翻转相抵）；②软重启误判定时唤醒致 180s 强制深睡 |
| 自渲染看板 | 原有模板 | **新增综合看板模板 tpl=8**（天气+日历+分时+未来3天+农历节气节日+日出日落） |

## 二、怎么刷

**先判断你的板子**：
- 新板 / 从官方固件（或其它固件）换过来 → 必须**整包**（分区表不同，整包会擦掉设置/WiFi，需要重新配网或走蓝牙模式）
- 已经是本版（R1.4.3-ble1）→ 用**升级包**（只写程序区，设置保留）

> 工具：`pip install esptool`，USB 插电脑看串口号（Windows 设备管理器，如 COM5）。
> 需要先把板子进下载模式（断电再上电一般会进；不行就按住 BOOT 再点 RST）。

```bash
# 整包首刷（擦掉分区表 → 新分区表 + 程序）
esptool --chip esp32c3 --port COM5 write_flash 0x0 moink-ble-R1.4.3-ble1-merged.bin

# 已经是 R1.4.3-ble1 的板子升级（保留 NVS：WiFi/设置/配对信息都在）
esptool --chip esp32c3 --port COM5 write_flash 0x10000 moink-ble-R1.4.3-ble1-app.bin
```

> ⚠️ **官方 R1.4.3 ↔ 蓝牙定制版互刷一律用整包**（分区表不同）；`merged` 整包会擦掉所有设置。
> ⚠️ 刷完先用 `sha256.txt` 对自己的文件算一下（`certutil -hashfile 文件名 SHA256`）。

## 三、怎么让它进纯蓝牙模式

新刷好的板子默认是 WiFi 模式（和原版一样，热点 `MoInk-XXXX`，去 `192.168.4.1` 配网）。
要切成纯蓝牙：

1. 先按原版用法连上热点 + 配家里 WiFi（也可只走热点）
2. **不用提前抄配对码**：切成蓝牙模式开机后，屏幕会直接显示「连接配对 + 6 位数字」；
   也可以连上后在 `http://192.168.4.1/api/info` 的 `ble_pass` 字段里看到
3. 发一条设置：`ble_on=1` 然后重启：
   ```bash
   curl -X POST http://192.168.4.1/api/settings -d "ble_on=1"
   curl -X POST http://192.168.4.1/api/reboot
   ```
   重启后 WiFi 热点与 STA 全部关闭，只广播 BLE：`MoInk-XXXX`（后四位 = MAC 末两字节）
4. **想切回 WiFi 模式**：需要先蓝牙配对（见下），然后写 CTRL 命令 `0x0A`（EXIT_BLE）——
   或把 `ble_on` 改回 0（如能连上热点）。`src/ble_svc.c` 里的 `EXIT_BLE` 就是干这个的。

## 四、配对码怎么来（重要）

每块板子有唯一 6 位配对码：**首次开机随机生成**，存在芯片 NVS 里（`ble_pass`）。
不再由 MAC 推导（旧版 `(MAC[3]<<16|MAC[4]<<8|MAC[5]) % 1000000` 算法已作废——MAC 在广播里可见，
知道规则的人扫一下就能算出配对码）。

**在哪看配对码**：
- **纯蓝牙模式开机后，屏幕上直接显示**（「连接配对」+ 6 位大数字）；忘码就拔插 USB 重看
- WiFi 模式下 `/api/info` 的 `ble_pass` 字段（USB 串口日志也会打）
- 恢复出厂后配对码会换成新的（同时清空所有蓝牙绑定）

**配对（首次）**：
- Windows：设置 → 蓝牙和其他设备 → 添加设备 → 选 `MoInk-XXXX` → 输入 6 位配对码
  （或跑 `tools/ble_push.py --info` 连接时会弹配对框）
- Android/iOS：蓝牙设置里点 `MoInk-XXXX` → 输入配对码
- 配对成功后系统会记住（绑定）；之后同一台电脑/手机直接连，不用再输
- 想撤销：在系统蓝牙里“忘记设备”；板上残留的绑定记录**恢复出厂时会一并清空**（含 NimBLE 的 `nimble_bond` 命名空间）

## 五、怎么推图（PC 端）

依赖：`pip install bleak`（Windows 10/11 / macOS / Linux 的 BLE 均可用）。

```bash
# 连接自检（读设备信息 JSON）
python tools/ble_push.py --info

# 推一帧（file = 16B 帧头 + 2bpp 载荷，与 /api/frame 同一格式；768x552 时共 106000 B）
python tools/ble_push.py my_schedule_frame.bin

# 两块屏都在蓝牙模式时：写完整设备名，别用默认前缀
python tools/ble_push.py --name-prefix MoInk-F698 my_schedule_frame.bin
```

> 脚本会每 10% 打一行进度；屏正在刷屏时会等几秒自动重试（err 15），不再傻等 70 秒才报错。
> 注意：**先刷新固件、再升级脚本**（老固件拒收 240B 超长包，脚本会读 INFO 的 `max_chunk` 自动兼容老固件 200B）。

协议细节（和 `src/ble_svc.c` 顶部注释一致）：

```
Service  6d6f696e-6b00-4000-8000-000000000001
INFO     (Read)   6d6f696e-6b00-4000-8000-000000000002  设备信息 JSON
CTRL     (Write)  6d6f696e-6b00-4000-8000-000000000003  0x01 BEGIN(total u32 LE) / 0x02 END / 0x03 ABORT / 0x0A EXIT_BLE
DATA     (Write)  6d6f696e-6b00-4000-8000-000000000004  [seq u32 LE][payload ≤ max_chunk]
STATUS   (Notify/Read) 6d6f696e-6b00-4000-8000-000000000005  {"state":"idle|rx|refresh|err","got":n,"total":m,"err":e}
```

- R1.4.4-ble2 第二批（2026-12-25）：`max_chunk` 200→**240**（MTU247−3−4）；收包每 **32 包**发一次 `rx` 进度通知，客户端
  `no-response` 连发 32 包后等进度追平再发下一批（流控）；STATUS 也支持 **READ** 取最近状态；
  INFO 新增 `rx_active`（上一场断线残留）；BEGIN 遇刷屏中立即回 **err 15**（不再冻蓝牙栈 8 秒）。实测 106000B 约 **6~8 秒**。

- 帧格式：16B 头（魔数 `A5 5A`、版本 1、宽 768、高 552、载荷长度、载荷 CRC16）+ 2bpp 载荷
  （与 `/api/frame` 和 `docs/CONTRACT.md` §1 完全一致；固件走同一套 `frame_blob_*` 收帧链路）
- 分片：每包 240 字节（`seq` 从 0 开始；老固件 200 自动兼容），实测 106000B 约 **6~8 秒 / 帧**（旧版一问一答约 70 秒）
- 设备端校验：头（魔数/版本/几何/长度）+ 载荷 CRC16，全部通过才刷屏；STATUS 通知 `refresh` 表示已开始刷
- 想退出纯蓝牙回 WiFi：配对后写 CTRL `0x0A`（`EXIT_BLE`）→ 板子 `ble_on=0` 优雅断链后重启回 WiFi 模式
  （R1.4.4-ble2 起修了软重启被误判成定时唤醒致 180s 强制深睡的根因；若还遇到拔插 USB 才恢复，见 `a0a1fix/flow/踩坑记录.md`）

## 六、分支结构与上游同步

```
main    纯官方代码（= upstream/main，只拉改用）
custom  官方 + 天气取数/综合看板 tpl=8/常在线定制
ble     custom + 蓝牙协议（本发布版）  ← 你在这里
```

合并官方更新见 `PATCHES.md`（26+ 条逐文件清单）：
```bash
git fetch upstream
git checkout custom && git merge upstream/main   # 冲突照 PATCHES.md 逐条保
git checkout ble && git merge custom
```
