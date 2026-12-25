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
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "version.h"
#include "ble_svc.h"
#include "frame.h"
#include "epd_drv.h"
#include "settings.h"
#include "power.h"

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
static bool     s_status_sub;   /* 客户端已订阅 STATUS 通知 */
static volatile bool s_exit_ble;  /* 已收到 EXIT_BLE：等断链事件后再重启（评审 A3） */

/* ---------------- 步骤 4：BLE 推图接收状态 ----------------
 * 协议（与 HTTP /api/frame 同一帧格式：16B 头 + 2bpp 载荷，CRC16 校验）：
 *   CTRL 写  [0x01 total_u32 LE]  BEGIN（调 frame_blob_begin 擦 scratch、拿帧锁）
 *            [0x02]               END  （校验总长/CRC → frame_ble_commit 唤醒显示任务）
 *            [0x03]               ABORT（丢弃本次接收，释放帧锁）
 *            [0x0A]               EXIT_BLE（ble_on=0 并重启 → 回到 WiFi 模式；写加密保护）
 *   DATA 写  [seq_u32 LE][payload ≤240B]  顺序分片；先到的前 16 字节是帧头
 *   STATUS 通知 {"state":"idle|rx|refresh|err","got":n,"total":m,"err":e}
 *            （R1.4.4-ble2 第二批：收包每满 32 包发一次 "rx" 进度通知，客户端据此做流控；
 *              STATUS 也可 READ（加密）取最近一次状态——通知丢了客户端可读一次再判死）
 *
 * 第二批提速（2026-12-25 六方评审）：
 *   · BLE_CHUNK_MAX 200→240（MTU247−3 ATT 头−4 seq = 240，把 MTU 吃满）
 *   · 连接建立/加密后请求 15~30ms 连接间隔（原来用 Windows 默认约 60ms）
 *   · DATA 支持 no-response 突发 + 进度通知对账（客户端连发 32 包，再等一次 rx 通知）
 *   · BEGIN 前若屏正在刷（frame_displaying）立即回 err 15，不再冻蓝牙栈 8 秒
 *   · INFO 增 "rx_active" 字段（上一场断线残留检测）
 */
#define BLE_CHUNK_MAX    240u
#define BLE_FRAME_MAX    (FRAME_HDR_LEN + 120000u)

static bool     s_rx_active;
static bool     s_rx_hdr_done;
static uint32_t s_rx_total;      /* 16 + 载荷长度 */
static uint32_t s_rx_got;
static uint32_t s_rx_seq;        /* 下一个期望的分片序号（从 0 起） */
static uint16_t s_rx_crc;        /* 载荷 CRC16（初值 0xFFFF） */
static uint16_t s_rx_crc_hdr;    /* 帧头里声明的 CRC16 */
static uint16_t s_rx_w, s_rx_h;
static uint8_t  s_rx_hdr[FRAME_HDR_LEN];
static uint32_t s_rx_hdr_got;

void ble_store_config_init(void);

static int ble_gap_event(struct ble_gap_event *event, void *arg);
static void ble_advertise(void);
static void ble_notify(const char *state, uint32_t got, uint32_t total, int err);
static const char *ble_last_status(void);

/* ---------------- 步骤 4：推图接收 ---------------- */

/* CRC-16/CCITT-FALSE（与 frame.c 完全一致：poly 0x1021、init 0xFFFF、无反射/异或）。 */
static uint16_t ble_crc16_update(uint16_t crc, const uint8_t *d, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        crc ^= (uint16_t)d[i] << 8;
        for (int b = 0; b < 8; b++)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021)
                                 : (uint16_t)(crc << 1);
    }
    return crc;
}

static void ble_rx_reset(bool abort_blob)
{
    if (abort_blob && s_rx_active) frame_blob_abort();
    s_rx_active = false;
    s_rx_hdr_done = false;
    s_rx_got = 0;
    s_rx_total = 0;
    s_rx_seq = 0;
    s_rx_crc = 0xFFFF;
    s_rx_crc_hdr = 0;
    s_rx_hdr_got = 0;
}

static void ble_on_ctrl(const uint8_t *d, uint16_t n)
{
    const uint8_t op = d[0];

    if (op == 0x01) {                              /* BEGIN */
        if (n < 5) { ble_notify("err", 0, 0, 1); return; }
        const uint32_t total = (uint32_t)d[1] | ((uint32_t)d[2] << 8) |
                               ((uint32_t)d[3] << 16) | ((uint32_t)d[4] << 24);
        if (s_rx_active) ble_rx_reset(true);
        if (total < FRAME_HDR_LEN + 1u || total > BLE_FRAME_MAX) {
            ble_notify("err", 0, total, 2);
            return;
        }
        /* 第二批：屏正在刷（2~45 秒）时别调 frame_blob_begin —— 那会在 NimBLE host 任务里
           等锁最多 8 秒，整个蓝牙栈跟着冻住；这里秒回「刷屏中」（err 15），客户端稍后重试。 */
        if (frame_displaying()) {
            ble_notify("err", 0, total, 15);
            return;
        }
        if (frame_blob_begin(total) != 0) {        /* 帧锁被占/擦除失败 */
            ble_notify("err", 0, total, 3);
            return;
        }
        ble_rx_reset(false);
        s_rx_active = true;
        s_rx_total = total;
        ESP_LOGI(TAG, "rx begin total=%lu", (unsigned long)total);
        ble_notify("rx", 0, total, 0);
        return;
    }

    if (op == 0x02) {                              /* END */
        if (!s_rx_active) { ble_notify("err", 0, 0, 4); return; }
        const uint32_t got = s_rx_got, total = s_rx_total;
        int err = 0;
        if (got != total)          err = 5;        /* 没收齐 */
        else if (!s_rx_hdr_done)   err = 6;        /* 头不完整/非法 */
        else if (s_rx_crc != s_rx_crc_hdr) err = 7; /* CRC 不符 */
        if (err) {
            s_rx_active = false;
            ble_rx_reset(true);
            ble_notify("err", got, total, err);
            return;
        }
        const uint16_t w = s_rx_w, h = s_rx_h;
        s_rx_active = false;
        if (frame_ble_commit(w, h) != 0) {
            ble_notify("err", got, total, 8);
            return;
        }
        ESP_LOGI(TAG, "frame committed %ux%u (%lu bytes)", w, h, (unsigned long)total);
        ble_notify("refresh", got, total, 0);
        return;
    }

    if (op == 0x03) {                              /* ABORT */
        s_rx_active = false;
        ble_rx_reset(true);
        ble_notify("idle", 0, 0, 0);
        return;
    }

    if (op == 0x0A) {                              /* EXIT_BLE：回 WiFi 模式 */
        ESP_LOGI(TAG, "exit ble -> ble_on=0, restart");
        settings_set_ble(0);
        ble_notify("idle", 0, 0, 0);
        /* 评审 A3：先优雅断链（等 DISCONNECT 事件到了再重启），别让链路凭空消失。
           断链失败/本来没连接 → 兜底直接重启。 */
        s_exit_ble = true;
        if (s_conn != BLE_HS_CONN_HANDLE_NONE) {
            vTaskDelay(pdMS_TO_TICKS(60));         /* 让通知与这次写的应答先发出去 */
            if (ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM) == 0)
                return;                            /* 重启交给 DISCONNECT 分支 */
        }
        vTaskDelay(pdMS_TO_TICKS(100));
        power_restart();
        return;
    }

    ble_notify("err", 0, 0, 9);                    /* 未知命令 */
}

static void ble_on_data(const uint8_t *d, uint16_t n)
{
    if (n < 5) { ble_notify("err", s_rx_got, s_rx_total, 10); return; }
    if (!s_rx_active) { ble_notify("err", 0, 0, 11); return; }

    const uint32_t seq = (uint32_t)d[0] | ((uint32_t)d[1] << 8) |
                         ((uint32_t)d[2] << 16) | ((uint32_t)d[3] << 24);
    const uint16_t pn = (uint16_t)(n - 4);
    const uint8_t *p = d + 4;

    if (seq != s_rx_seq || (uint32_t)pn > s_rx_total - s_rx_got) {
        const uint32_t got = s_rx_got, total = s_rx_total;
        s_rx_active = false;
        ble_rx_reset(true);
        ble_notify("err", got, total, 12);
        return;
    }

    /* 先到的是 16 字节帧头：攒够就解析校验（魔数/版本/几何/载荷长度）。 */
    uint16_t take_hdr = 0;
    if (s_rx_hdr_got < FRAME_HDR_LEN) {
        uint32_t need = FRAME_HDR_LEN - s_rx_hdr_got;
        take_hdr = (uint16_t)(pn < need ? pn : need);
        memcpy(s_rx_hdr + s_rx_hdr_got, p, take_hdr);
        s_rx_hdr_got += take_hdr;
        if (s_rx_hdr_got == FRAME_HDR_LEN) {
            s_rx_hdr_done = true;
            const uint8_t *h = s_rx_hdr;
            const uint16_t w  = (uint16_t)((h[4] << 8) | h[5]);
            const uint16_t hh = (uint16_t)((h[6] << 8) | h[7]);
            const uint32_t plen = ((uint32_t)h[8] << 24) | ((uint32_t)h[9] << 16) |
                                  ((uint32_t)h[10] << 8) | h[11];
            s_rx_crc_hdr = (uint16_t)((h[12] << 8) | h[13]);
            const bool ok = (h[0] == FRAME_MAGIC0 && h[1] == FRAME_MAGIC1 &&
                             (h[2] == FRAME_FMT_VERSION || h[2] == FRAME_FMT_VERSION_NATIVE) &&
                             plen + FRAME_HDR_LEN == s_rx_total &&
                             epd_frame_geom_ok(w, hh, plen));
            if (!ok) {
                const uint32_t got = s_rx_got, total = s_rx_total;
                s_rx_active = false;
                ble_rx_reset(true);
                ble_notify("err", got, total, 13);
                return;
            }
            s_rx_w = w;
            s_rx_h = hh;
        }
    }

    /* 载荷部分累加 CRC（帧头之后的所有字节）。 */
    if (pn > take_hdr)
        s_rx_crc = ble_crc16_update(s_rx_crc, p + take_hdr, (size_t)(pn - take_hdr));

    if (frame_blob_append(p, (int)pn) != 0) {
        const uint32_t got = s_rx_got, total = s_rx_total;
        s_rx_active = false;
        ble_rx_reset(true);
        ble_notify("err", got, total, 14);
        return;
    }

    s_rx_got += pn;
    s_rx_seq++;
    /* 第二批：每收满 32 包发一次进度通知，客户端用它做 no-response 突发的流控对账。 */
    if ((s_rx_seq % 32u) == 0u)
        ble_notify("rx", s_rx_got, s_rx_total, 0);
}

/* ---------------- GATT 访问回调 ---------------- */

/* arg：1=INFO 2=CTRL 3=DATA 4=STATUS */
static int ble_gatt_access(uint16_t conn_handle, uint16_t attr_handle,
                           struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    int which = (int)(intptr_t)arg;

    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        if (which == 4) {
            /* 第二批：STATUS 也可读 —— 返回最近一次状态 JSON；通知丢了客户端可读一次再判死。 */
            if (os_mbuf_append(ctxt->om, ble_last_status(), (uint16_t)strlen(ble_last_status())) != 0)
                return BLE_ATT_ERR_INSUFFICIENT_RES;
            return 0;
        }
        if (which != 1) return BLE_ATT_ERR_UNLIKELY;
        /* 设备信息（协议 §3）：几何/色数/bpp/api/max_chunk 让客户端自适应。
           第二批：max_chunk 改为 BLE_CHUNK_MAX（240）；新增 rx_active（断线残留检测）。 */
        char json[200];
        int n = snprintf(json, sizeof(json),
            "{\"model\":\"MoInk\",\"ver\":\"%s\",\"w\":768,\"h\":552,"
            "\"colors\":4,\"bpp\":2,\"api\":%d,\"max_chunk\":%u,\"rx_active\":%s}",
            MOINK_VERSION, MOINK_API_VERSION, (unsigned)BLE_CHUNK_MAX,
            s_rx_active ? "true" : "false");
        if (n <= 0) return BLE_ATT_ERR_UNLIKELY;
        if (os_mbuf_append(ctxt->om, json, (uint16_t)n) != 0)
            return BLE_ATT_ERR_INSUFFICIENT_RES;
        return 0;
    }

    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint8_t d[BLE_CHUNK_MAX + 8];
        uint16_t len = 0;
        if (ble_hs_mbuf_to_flat(ctxt->om, d, sizeof(d), &len) != 0 || len == 0)
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        if (which == 2)      ble_on_ctrl(d, len);
        else if (which == 3) ble_on_data(d, len);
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
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP |
                         BLE_GATT_CHR_F_WRITE_ENC,
                .arg = (void *)(intptr_t)3,
            }, {
                .uuid = &UUID_CHR_STATUS.u,
                .access_cb = ble_gatt_access,
                .flags = BLE_GATT_CHR_F_NOTIFY | BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC,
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

/* 第二批：最近一次状态 JSON —— STATUS 特征 READ 时返回它（通知丢了客户端可读回）。 */
static char s_last_status[96] = "{\"state\":\"idle\",\"got\":0,\"total\":0,\"err\":0}";

static const char *ble_last_status(void) { return s_last_status; }

static void ble_notify(const char *state, uint32_t got, uint32_t total, int err)
{
    char j[96];
    int n = snprintf(j, sizeof(j),
                     "{\"state\":\"%s\",\"got\":%lu,\"total\":%lu,\"err\":%d}",
                     state, (unsigned long)got, (unsigned long)total, err);
    if (n <= 0) return;
    strlcpy(s_last_status, j, sizeof(s_last_status));   /* 无论有没有订阅都记下最近状态 */
    if (s_conn == BLE_HS_CONN_HANDLE_NONE || s_status_handle == 0 || !s_status_sub)
        return;
    struct os_mbuf *om = ble_hs_mbuf_from_flat(j, (uint16_t)n);
    if (!om) return;
    ble_gatts_notify_custom(s_conn, s_status_handle, om);
}

/* ---------------- 广播与 GAP 事件 ---------------- */

/* 第二批提速：连上/加密后请求更快的连接间隔（15~30ms；Windows 默认约 60ms 档，
   一问一答的写操作每包要等两个连接间隔）。被拒绝/忽略也无害，退回系统默认。 */
static void ble_request_fast_conn(uint16_t conn)
{
    struct ble_gap_upd_params p;
    memset(&p, 0, sizeof(p));
    p.itvl_min = 12;               /* 12 × 1.25ms = 15ms */
    p.itvl_max = 24;               /* 24 × 1.25ms = 30ms */
    p.latency = 0;
    p.supervision_timeout = 300;   /* 300 × 10ms = 3s */
    p.min_ce_len = 0;
    p.max_ce_len = 0;
    const int rc = ble_gap_update_params(conn, &p);
    ESP_LOGI(TAG, "conn param update req rc=%d", rc);
}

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
            ble_request_fast_conn(s_conn);          /* 第二批：请求 15~30ms 连接间隔 */
        } else {
            ble_advertise();
        }
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "disconnected reason=%d", event->disconnect.reason);
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        /* 评审 A2：传图/接收中途断线 → 必须收掉半截会话、还帧锁；
           否则独占帧锁一直悬着，本机看板重绘 / 按键切图全部卡住。 */
        if (s_rx_active) ble_rx_reset(true);
        s_status_sub = false;
        if (s_exit_ble) {
            /* 评审 A3：EXIT_BLE 的优雅断链已完成 → 现在才重启（回 WiFi 模式） */
            vTaskDelay(pdMS_TO_TICKS(120));
            power_restart();
            return 0;
        }
        ble_advertise();
        return 0;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        ble_advertise();
        return 0;

    case BLE_GAP_EVENT_ENC_CHANGE:
        ESP_LOGI(TAG, "enc change status=%d", event->enc_change.status);
        /* 加密完成后系统可能把连接参数改回默认 —— 再请求一次快参数。 */
        if (event->enc_change.status == 0 && s_conn != BLE_HS_CONN_HANDLE_NONE)
            ble_request_fast_conn(s_conn);
        return 0;

    case BLE_GAP_EVENT_SUBSCRIBE:
        ESP_LOGI(TAG, "subscribe attr=%u notify=%d",
                 (unsigned)event->subscribe.attr_handle,
                 (int)event->subscribe.cur_notify);
        s_status_sub = event->subscribe.cur_notify != 0;
        if (s_status_sub) ble_notify("idle", 0, 0, 0);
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

/* 设备名由 MAC 推导；不依赖 BLE 是否已启动（/api/info 随时能显示）。
   R1.4.4-ble2（六方评审 A4a）：配对码改为首次开机随机 6 位、存 NVS（settings_ble_pass），
   进入蓝牙模式时刷在屏幕上；不再由 MAC 推导（MAC 在广播里可见、公式公开 = 钥匙贴门上）。 */
static void ble_ensure_identity(void)
{
    if (s_name[0]) return;
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_name, sizeof(s_name), "MoInk-%02X%02X", mac[4], mac[5]);
    s_passkey = settings_ble_pass();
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
    /* 生产日志级别是 ERROR：用 LOGE 把配对码也打到串口（USB 插着时可看）。 */
    ESP_LOGE(TAG, "[ble] start name=%s passkey=%06" PRIu32 " (screen shows it; replug USB to re-show)",
             s_name, s_passkey);
}

bool ble_svc_running(void) { return s_started; }

bool ble_mode_active(void) { return settings_get()->ble_on != 0; }

uint32_t ble_svc_passkey(void) { ble_ensure_identity(); return s_passkey; }

const char *ble_svc_name(void) { ble_ensure_identity(); return s_name; }
