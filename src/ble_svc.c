/* ble_svc.c — BLE GATT 服务（步骤 3：骨架）
 *
 * 协议沿用官方 docs/方案-蓝牙与安卓客户端可行性-2026-12-03.md §3：
 *   Service  6d6f696e-6b00-4000-8000-000000000001   ("moink")
 *   ├─ INFO   (Read)     6d6f696e-6b00-4000-8000-000000000002  设备信息 JSON
 *   ├─ CTRL   (Write)    6d6f696e-6b00-4000-8000-000000000003  1 字节命令 + 参数
 *   ├─ DATA   (Write NR) 6d6f696e-6b00-4000-8000-000000000004  4 字节序号 + 载荷
 *   └─ STATUS (Notify)   6d6f696e-6b00-4000-8000-000000000005  进度 JSON
 *
 * 本步（步骤 3）只做骨架：INFO 读 + STATUS 通知 + 配对/绑定/加密；
 * CTRL/DATA 先只接收打印，推图逻辑在步骤 4 实现。
 *
 * 安全：静态 6 位配对码（由 MAC 末 3 字节推导，每块板不同）+ 绑定 + 写加密。
 * 未配对的设备读 INFO 会被拒（READ_ENC）。
 */
#include <string.h>
#include <stdio.h>
#include <inttypes.h>

#include "esp_log.h"
#include "esp_mac.h"

#include "version.h"
#include "ble_svc.h"

#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "host/ble_sm.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

static const char *TAG = "ble_svc";

/* 16 字节 UUID 按小端顺序书写（BLE_UUID128_INIT 的约定）。 */
static const ble_uuid128_t UUID_SVC = BLE_UUID128_INIT(
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80,
    0x00, 0x40, 0x00, 0x6b, 0x6e, 0x69, 0x6f, 0x6d);
static const ble_uuid128_t UUID_CHR_INFO = BLE_UUID128_INIT(
    0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80,
    0x00, 0x40, 0x00, 0x6b, 0x6e, 0x69, 0x6f, 0x6d);
static const ble_uuid128_t UUID_CHR_CTRL = BLE_UUID128_INIT(
    0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80,
    0x00, 0x40, 0x00, 0x6b, 0x6e, 0x69, 0x6f, 0x6d);
static const ble_uuid128_t UUID_CHR_DATA = BLE_UUID128_INIT(
    0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80,
    0x00, 0x40, 0x00, 0x6b, 0x6e, 0x69, 0x6f, 0x6d);
static const ble_uuid128_t UUID_CHR_STATUS = BLE_UUID128_INIT(
    0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80,
    0x00, 0x40, 0x00, 0x6b, 0x6e, 0x69, 0x6f, 0x6d);

static uint8_t  s_own_addr_type;
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_status_handle;
static uint32_t s_passkey;
static char     s_name[24];
static bool     s_started;

void ble_store_config_init(void);

static int ble_gap_event(struct ble_gap_event *event, void *arg);
static void ble_advertise(void);

/* ---------------- GATT 访问回调 ---------------- */

/* arg：1=INFO 2=CTRL 3=DATA 4=STATUS */
static int ble_gatt_access(uint16_t conn_handle, uint16_t attr_handle,
                           struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    int which = (int)(intptr_t)arg;

    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        if (which != 1) return BLE_ATT_ERR_UNLIKELY;
        /* 设备信息（协议 §3）：几何/色数/bpp/api/max_chunk 让客户端自适应。 */
        char json[160];
        int n = snprintf(json, sizeof(json),
            "{\"model\":\"MoInk\",\"ver\":\"%s\",\"w\":768,\"h\":552,"
            "\"colors\":4,\"bpp\":2,\"api\":%d,\"max_chunk\":200}",
            MOINK_VERSION, MOINK_API_VERSION);
        if (n <= 0) return BLE_ATT_ERR_UNLIKELY;
        if (os_mbuf_append(ctxt->om, json, (uint16_t)n) != 0)
            return BLE_ATT_ERR_INSUFFICIENT_RES;
        return 0;
    }

    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint16_t len = 0;
        uint8_t head[8] = {0};
        ble_hs_mbuf_to_flat(ctxt->om, head, sizeof(head), &len);
        ESP_LOGI(TAG, "write chr=%d attr=%u len=%u first=%02x",
                 which, (unsigned)attr_handle, (unsigned)len,
                 len ? (unsigned)head[0] : 0);
        /* 步骤 3 只收不发；步骤 4 在这里接分片重组 + 刷屏。 */
        return 0;
    }

    return BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_svc_def s_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &UUID_SVC.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = &UUID_CHR_INFO.u,
                .access_cb = ble_gatt_access,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC,
                .arg = (void *)(intptr_t)1,
            }, {
                .uuid = &UUID_CHR_CTRL.u,
                .access_cb = ble_gatt_access,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC,
                .arg = (void *)(intptr_t)2,
            }, {
                .uuid = &UUID_CHR_DATA.u,
                .access_cb = ble_gatt_access,
                .flags = BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC,
                .arg = (void *)(intptr_t)3,
            }, {
                .uuid = &UUID_CHR_STATUS.u,
                .access_cb = ble_gatt_access,
                .flags = BLE_GATT_CHR_F_NOTIFY,
                .val_handle = &s_status_handle,
                .arg = (void *)(intptr_t)4,
            }, {
                0,
            },
        },
    }, {
        0,
    },
};

/* ---------------- STATUS 通知 ---------------- */

static void ble_notify_status(void)
{
    if (s_conn == BLE_HS_CONN_HANDLE_NONE || s_status_handle == 0) return;
    static const char *j = "{\"state\":\"idle\",\"got\":0,\"total\":0,\"err\":0}";
    struct os_mbuf *om = ble_hs_mbuf_from_flat(j, (uint16_t)strlen(j));
    if (!om) return;
    ble_gatts_notify_custom(s_conn, s_status_handle, om);
}

/* ---------------- 广播与 GAP 事件 ---------------- */

static void ble_advertise(void)
{
    struct ble_hs_adv_fields fields = {0};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.name = (uint8_t *)s_name;
    fields.name_len = (uint8_t)strlen(s_name);
    fields.name_is_complete = 1;

    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGW(TAG, "adv_set_fields rc=%d", rc);
        return;
    }

    struct ble_gap_adv_params params = {0};
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER,
                           &params, ble_gap_event, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY)
        ESP_LOGW(TAG, "adv_start rc=%d", rc);
}

static int ble_gap_event(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            s_conn = event->connect.conn_handle;
            ESP_LOGI(TAG, "connected conn=%u", (unsigned)s_conn);
        } else {
            ble_advertise();
        }
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "disconnected reason=%d", event->disconnect.reason);
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        ble_advertise();
        return 0;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        ble_advertise();
        return 0;

    case BLE_GAP_EVENT_ENC_CHANGE:
        ESP_LOGI(TAG, "enc change status=%d", event->enc_change.status);
        return 0;

    case BLE_GAP_EVENT_SUBSCRIBE:
        ESP_LOGI(TAG, "subscribe attr=%u notify=%d",
                 (unsigned)event->subscribe.attr_handle,
                 (int)event->subscribe.cur_notify);
        if (event->subscribe.cur_notify) ble_notify_status();
        return 0;

    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "mtu=%u", (unsigned)event->mtu.value);
        return 0;

    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        struct ble_gap_conn_desc desc;
        if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0)
            ble_store_util_delete_peer(&desc.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }

    case BLE_GAP_EVENT_PASSKEY_ACTION:
        if (event->passkey.params.action == BLE_SM_IOACT_DISP) {
            struct ble_sm_io pkey = {0};
            pkey.action = BLE_SM_IOACT_DISP;
            pkey.passkey = s_passkey;
            ble_sm_inject_io(event->passkey.conn_handle, &pkey);
        }
        return 0;
    }
    return 0;
}

/* ---------------- NimBLE 生命周期 ---------------- */

static void ble_on_reset(int reason)
{
    ESP_LOGW(TAG, "reset reason=%d", reason);
}

static void ble_on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc != 0) { ESP_LOGE(TAG, "ensure_addr rc=%d", rc); return; }
    rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    if (rc != 0) { ESP_LOGE(TAG, "infer_auto rc=%d", rc); return; }
    ESP_LOGI(TAG, "synced; advertising as %s", s_name);
    ble_advertise();
}

static void ble_host_task(void *param)
{
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

/* ---------------- 对外 API ---------------- */

/* 设备名与配对码都由 MAC 推导；不依赖 BLE 是否已启动（/api/info 随时能显示）。 */
static void ble_ensure_identity(void)
{
    if (s_name[0]) return;
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_name, sizeof(s_name), "MoInk-%02X%02X", mac[4], mac[5]);
    /* 静态配对码：MAC 末 3 字节转十进制取后 6 位（每块板不同）。 */
    s_passkey = (((uint32_t)mac[3] << 16) | ((uint32_t)mac[4] << 8) | mac[5]) % 1000000u;
}

void ble_svc_start(void)
{
    if (s_started) return;

    ble_ensure_identity();

    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init failed: %d", (int)err);
        return;
    }

    ble_hs_cfg.reset_cb = ble_on_reset;
    ble_hs_cfg.sync_cb = ble_on_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;

    /* 安全：显示配对码（手机端输入）、绑定、MITM、LE Secure Connections。 */
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_DISPLAY_ONLY;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    /* 3.5 第②级假设：只分配加密键（ENC），不再要身份键（ID）。 */
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC;
    /* 3.5 第①级假设：不用静态配对码接口（NimBLE 自动注入）。
       改为 DISPLAY_ONLY + MITM → 由 BLE_GAP_EVENT_PASSKEY_ACTION(DISP) 回调手动注入配对码。 */
    (void)s_passkey;

    ble_svc_gap_init();
    ble_svc_gatt_init();
    int rc = ble_gatts_count_cfg(s_svcs);
    if (rc == 0) rc = ble_gatts_add_svcs(s_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "gatt register failed rc=%d", rc);
        return;
    }
    ble_svc_gap_device_name_set(s_name);
    ble_store_config_init();
    nimble_port_freertos_init(ble_host_task);

    s_started = true;
    ESP_LOGI(TAG, "BLE started: name=%s passkey=%06" PRIu32, s_name, s_passkey);
}

bool ble_svc_running(void) { return s_started; }

uint32_t ble_svc_passkey(void) { ble_ensure_identity(); return s_passkey; }

const char *ble_svc_name(void) { ble_ensure_identity(); return s_name; }
