#ifndef MOINK_BLE_SVC_H
#define MOINK_BLE_SVC_H

#include <stdint.h>
#include <stdbool.h>

/* BLE 外设（GATT 服务）骨架 —— 2026-12-22 步骤 3 新增。
 * 协议设计沿用官方 docs/方案-蓝牙与安卓客户端可行性-2026-12-03.md §3：
 *   Service  6d6f696e-6b00-4000-8000-000000000001
 *   INFO     (Read)      设备信息 JSON
 *   CTRL     (Write)     1 字节命令 + 参数
 *   DATA     (Write NR)  4 字节序号 + 载荷
 *   STATUS   (Notify)    进度 JSON
 * 安全：静态 6 位配对码（由 MAC 推导）+ 绑定 + 读写加密。 */

/* 启动 BLE（幂等：重复调用直接返回）。只在 settings.ble_on 为 1 时由 main 调用。 */
void ble_svc_start(void);

/* 是否已启动。 */
bool ble_svc_running(void);

/* 本机的 6 位配对码（无符号整数，打印时补零到 6 位）。 */
uint32_t ble_svc_passkey(void);

/* 本机的 BLE 设备名（MoInk-XXXX，与热点名同规则）。 */
const char *ble_svc_name(void);

#endif /* MOINK_BLE_SVC_H */
