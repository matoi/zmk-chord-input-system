/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Host IME Sync vendor HID transport for ZMK v0.3 (Zephyr 3.5), over USB
 * and/or BLE.
 *
 * Exposes one vendor-defined HID interface (Usage Page 0xFF9C, Usage 0x01,
 * 20-byte Input/Output reports, no Report ID). Delegates protocol parsing and
 * state synchronisation to behaviors/chordis_host_sync.c.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#if IS_ENABLED(CONFIG_ZMK_USB)
#include <zephyr/usb/usb_device.h>
#include <zephyr/usb/class/usb_hid.h>
#include <zmk/events/usb_conn_state_changed.h>
#include <zmk/usb.h>
#endif

#if IS_ENABLED(CONFIG_ZMK_BLE)
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zmk/ble.h>
#endif

#include <zmk/endpoints.h>
#include <zmk/event_manager.h>
#include <zmk/events/endpoint_changed.h>
#include <zmk/keymap.h>
#if IS_ENABLED(CONFIG_ZMK_CHORDIS_TIMING_TRACE)
#include <zmk/workqueue.h>
#include <zmk-chordis/timing_trace.h>
#endif
#include <zmk-chordis/host_sync.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

/* ── HID report descriptor (20-byte IN/OUT, no report ID) ── */

static const uint8_t report_desc[] = {
    0x06, CHORDIS_HOST_SYNC_USAGE_PAGE & 0xFF, CHORDIS_HOST_SYNC_USAGE_PAGE >> 8,
    0x09, CHORDIS_HOST_SYNC_USAGE,
    0xA1, 0x01,                               /* Collection (Application) */
    0x15, 0x00,                               /*   Logical Minimum (0) */
    0x26, 0xFF, 0x00,                         /*   Logical Maximum (255) */
    0x75, 0x08,                               /*   Report Size (8) */
    0x95, CHORDIS_HOST_SYNC_REPORT_SIZE,      /*   Report Count (20) */
    0x09, 0x01,                               /*   Usage (reply) */
    0x81, 0x02,                               /*   Input (Data,Var,Abs) */
    0x09, 0x02,                               /*   Usage (command) */
    0x91, 0x02,                               /*   Output (Data,Var,Abs) */
    0xC0,                                     /* End Collection */
};

/* ── Pending request queue (ISR/GATT -> system work queue) ─ */

struct sync_request {
#if IS_ENABLED(CONFIG_ZMK_BLE)
    struct bt_conn *conn; /* NULL for USB; holds a reference for BLE */
#endif
    uint32_t len; /* keeps struct size a multiple of 4 even when BLE is disabled */
    uint8_t data[CHORDIS_HOST_SYNC_REPORT_SIZE];
};

K_MSGQ_DEFINE(cdis_sync_requests, sizeof(struct sync_request), 4, 4);

#if IS_ENABLED(CONFIG_ZMK_USB)
static atomic_t rejected_usb;
#endif
#if IS_ENABLED(CONFIG_ZMK_BLE)
static atomic_t rejected_ble[CONFIG_BT_MAX_CONN];
static atomic_t ble_disconnected_mask;
static struct bt_conn *ble_profile_conns[CHORDIS_SYNC_MAX_BLE_PROFILES];
static K_MUTEX_DEFINE(ble_profile_conns_mutex);
#endif

struct sync_outbound_evt {
    struct chordis_sync_endpoint target;
    uint8_t data[CHORDIS_HOST_SYNC_REPORT_SIZE];
};

K_MSGQ_DEFINE(cdis_sync_outbound_evts, sizeof(struct sync_outbound_evt), 4, 4);

static void answer_requests(struct k_work *work);
static K_WORK_DEFINE(answer_work, answer_requests);

static void send_outbound_evts(struct k_work *work);
static K_WORK_DEFINE(outbound_evt_work, send_outbound_evts);

#if IS_ENABLED(CONFIG_ZMK_CHORDIS_TIMING_TRACE)
K_MSGQ_DEFINE(cdis_sync_trace_q, sizeof(struct sync_outbound_evt),
              CONFIG_ZMK_CHORDIS_TIMING_TRACE_QUEUE_SIZE, 4);

static void send_outbound_traces(struct k_work *work);
static K_WORK_DEFINE(outbound_trace_work, send_outbound_traces);
#endif

#if IS_ENABLED(CONFIG_ZMK_BLE)
static void ble_profile_conn_remember(struct bt_conn *conn) {
    if (conn == NULL) {
        return;
    }
    int idx = zmk_ble_profile_index(bt_conn_get_dst(conn));
    if (idx < 0 || idx >= CHORDIS_SYNC_MAX_BLE_PROFILES) {
        return;
    }
    k_mutex_lock(&ble_profile_conns_mutex, K_FOREVER);
    if (ble_profile_conns[idx] != conn) {
        if (ble_profile_conns[idx] != NULL) {
            bt_conn_unref(ble_profile_conns[idx]);
        }
        ble_profile_conns[idx] = bt_conn_ref(conn);
    }
    k_mutex_unlock(&ble_profile_conns_mutex);
}

static void ble_profile_conn_forget(struct bt_conn *conn) {
    if (conn == NULL) {
        return;
    }
    k_mutex_lock(&ble_profile_conns_mutex, K_FOREVER);
    for (int i = 0; i < CHORDIS_SYNC_MAX_BLE_PROFILES; i++) {
        if (ble_profile_conns[i] == conn) {
            bt_conn_unref(ble_profile_conns[i]);
            ble_profile_conns[i] = NULL;
        }
    }
    k_mutex_unlock(&ble_profile_conns_mutex);
}

static struct bt_conn *ble_profile_conn_ref(int profile) {
    if (profile < 0 || profile >= CHORDIS_SYNC_MAX_BLE_PROFILES) {
        return NULL;
    }
    struct bt_conn *conn = NULL;
    k_mutex_lock(&ble_profile_conns_mutex, K_FOREVER);
    if (ble_profile_conns[profile] != NULL) {
        conn = bt_conn_ref(ble_profile_conns[profile]);
    }
    k_mutex_unlock(&ble_profile_conns_mutex);
    return conn;
}
#endif

static void accept_report(
#if IS_ENABLED(CONFIG_ZMK_BLE)
    struct bt_conn *conn,
#endif
    const uint8_t *data, size_t len) {
    struct sync_request req = {0};
#if IS_ENABLED(CONFIG_ZMK_BLE)
    req.conn = conn != NULL ? bt_conn_ref(conn) : NULL;
    if (conn != NULL) {
        int idx = zmk_ble_profile_index(bt_conn_get_dst(conn));
        if (idx >= 0 && idx < CHORDIS_SYNC_MAX_BLE_PROFILES) {
            /* Cancel any queued stale disconnect for this reconnected profile. */
            atomic_and(&ble_disconnected_mask, ~BIT(idx));
        }
    }
#endif
    /* Preserve the actual packet length so oversized reports are rejected by
     * chordis_host_sync_handle_packet() rather than silently truncated. */
    req.len = (uint32_t)len;
    memcpy(req.data, data, MIN(len, sizeof(req.data)));

    if (k_msgq_put(&cdis_sync_requests, &req, K_NO_WAIT) != 0) {
        LOG_WRN("host-sync request rejected: queue full");
#if IS_ENABLED(CONFIG_ZMK_BLE)
        if (req.conn != NULL) {
            atomic_inc(&rejected_ble[bt_conn_index(req.conn)]);
            bt_conn_unref(req.conn);
        } else
#endif
        {
#if IS_ENABLED(CONFIG_ZMK_USB)
            atomic_inc(&rejected_usb);
#endif
        }
    }
    k_work_submit(&answer_work);
}

/* ── USB transport ───────────────────────────────────────── */

#if IS_ENABLED(CONFIG_ZMK_USB)

#define USB_REPORT_TYPE(setup) ((setup)->wValue >> 8)
#define USB_REPORT_TYPE_OUTPUT 0x02

static const struct device *usb_dev;
static K_SEM_DEFINE(usb_in_idle, 1, 1);

static void usb_in_ready(const struct device *dev) {
    (void)dev;
    k_sem_give(&usb_in_idle);
}

static int usb_set_report(const struct device *dev, struct usb_setup_packet *setup,
                          int32_t *len, uint8_t **data) {
    (void)dev;
    if (USB_REPORT_TYPE(setup) != USB_REPORT_TYPE_OUTPUT) {
        return -ENOTSUP;
    }
    if (*len > 0) {
#if IS_ENABLED(CONFIG_ZMK_BLE)
        accept_report(NULL, *data, (size_t)*len);
#else
        accept_report(*data, (size_t)*len);
#endif
    }
    return 0;
}

static const struct hid_ops usb_ops = {
    .int_in_ready = usb_in_ready,
    .set_report = usb_set_report,
};

static void usb_reply(const uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE]) {
    static uint8_t report[CHORDIS_HOST_SYNC_REPORT_SIZE];

    if (usb_dev == NULL) {
        return;
    }
    if (k_sem_take(&usb_in_idle, K_MSEC(50)) != 0) {
        LOG_WRN("host-sync usb reply timed out waiting for IN endpoint");
        return;
    }
    memcpy(report, rsp, sizeof(report));

    if (hid_int_ep_write(usb_dev, report, sizeof(report), NULL) != 0) {
        k_sem_give(&usb_in_idle);
    }
}

#if IS_ENABLED(CONFIG_ZMK_CHORDIS_TIMING_TRACE)
static bool usb_reply_trace(const uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE]) {
    static uint8_t trace_report[CHORDIS_HOST_SYNC_REPORT_SIZE];

    if (usb_dev == NULL || zmk_usb_get_conn_state() != ZMK_USB_CONN_HID) {
        return false;
    }
    if (k_sem_take(&usb_in_idle, K_MSEC(5)) != 0) {
        return false;
    }
    memcpy(trace_report, rsp, sizeof(trace_report));

    if (hid_int_ep_write(usb_dev, trace_report, sizeof(trace_report), NULL) != 0) {
        k_sem_give(&usb_in_idle);
        return false;
    }
    return true;
}
#endif

static void usb_disconnect_work_handler(struct k_work *work) {
    (void)work;
    if (zmk_usb_get_conn_state() == ZMK_USB_CONN_HID) {
        /* USB already reconnected to HID before this work ran; keep state. */
        return;
    }
    chordis_host_sync_on_disconnect(chordis_sync_ep_usb());
}
static K_WORK_DEFINE(usb_disconnect_work, usb_disconnect_work_handler);

static int usb_conn_listener(const zmk_event_t *eh) {
    const struct zmk_usb_conn_state_changed *ev = as_zmk_usb_conn_state_changed(eh);
    if (ev != NULL && ev->conn_state != ZMK_USB_CONN_HID) {
        /* Release any stuck IN semaphore from a transfer interrupted by unplug
         * or suspend (k_sem max count is 1, so extra gives are safe). */
        k_sem_give(&usb_in_idle);
        k_work_submit(&usb_disconnect_work);
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(cdis_host_sync_usb, usb_conn_listener);
ZMK_SUBSCRIPTION(cdis_host_sync_usb, zmk_usb_conn_state_changed);

static int usb_init(void) {
    usb_dev = device_get_binding(CONFIG_ZMK_CHORDIS_HOST_SYNC_USB_DEVICE);
    if (usb_dev == NULL) {
        LOG_ERR("USB HID device %s not found; raise CONFIG_USB_HID_DEVICE_COUNT",
                CONFIG_ZMK_CHORDIS_HOST_SYNC_USB_DEVICE);
        return -ENODEV;
    }

    usb_hid_register_device(usb_dev, report_desc, sizeof(report_desc), &usb_ops);
    return usb_hid_init(usb_dev);
}

/* Must run before ZMK enables USB (CONFIG_ZMK_USB_INIT_PRIORITY). */
SYS_INIT(usb_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

#endif /* IS_ENABLED(CONFIG_ZMK_USB) */

/* ── BLE transport (second GATT HID Service) ─────────────── */

#if IS_ENABLED(CONFIG_ZMK_BLE)

enum {
    HIDS_REMOTE_WAKE = BIT(0),
    HIDS_NORMALLY_CONNECTABLE = BIT(1),
};

struct hids_info {
    uint16_t version;
    uint8_t code;
    uint8_t flags;
} __packed;

struct hids_report {
    uint8_t id;
    uint8_t type;
} __packed;

enum {
    HIDS_INPUT = 0x01,
    HIDS_OUTPUT = 0x02,
};

static const struct hids_info ble_info = {
    .version = 0x0000,
    .code = 0x00,
    .flags = HIDS_NORMALLY_CONNECTABLE | HIDS_REMOTE_WAKE,
};

static const struct hids_report ble_reply_ref = {.id = 0, .type = HIDS_INPUT};
static const struct hids_report ble_command_ref = {.id = 0, .type = HIDS_OUTPUT};

static ssize_t read_info(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                         void *buf, uint16_t len, uint16_t offset) {
    return bt_gatt_attr_read(conn, attr, buf, len, offset, &ble_info, sizeof(ble_info));
}

static ssize_t read_report_map(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                               void *buf, uint16_t len, uint16_t offset) {
    return bt_gatt_attr_read(conn, attr, buf, len, offset, report_desc, sizeof(report_desc));
}

static ssize_t read_report_ref(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                               void *buf, uint16_t len, uint16_t offset) {
    return bt_gatt_attr_read(conn, attr, buf, len, offset, attr->user_data,
                             sizeof(struct hids_report));
}

static ssize_t read_empty_report(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                                 void *buf, uint16_t len, uint16_t offset) {
    static const uint8_t empty[CHORDIS_HOST_SYNC_REPORT_SIZE];
    return bt_gatt_attr_read(conn, attr, buf, len, offset, empty, sizeof(empty));
}

static ssize_t write_command(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                             const void *buf, uint16_t len, uint16_t offset,
                             uint8_t flags) {
    (void)attr;
    (void)flags;
    if (offset != 0) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
    }
    if (len > 0) {
        accept_report(conn, buf, len);
    }
    return len;
}

static ssize_t write_ctrl_point(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                                const void *buf, uint16_t len, uint16_t offset,
                                uint8_t flags) {
    (void)conn;
    (void)attr;
    (void)buf;
    (void)offset;
    (void)flags;
    return len;
}

/* Attribute index of the Input Report value in cdis_sync_hog_svc below:
 *   [0] Primary Service (HIDS)
 *   [1] HIDS_INFO decl, [2] HIDS_INFO value
 *   [3] HIDS_REPORT_MAP decl, [4] HIDS_REPORT_MAP value
 *   [5] Input HIDS_REPORT decl, [6] Input HIDS_REPORT value */
#define REPLY_ATTR_INDEX 6

BT_GATT_SERVICE_DEFINE(
    cdis_sync_hog_svc, BT_GATT_PRIMARY_SERVICE(BT_UUID_HIDS),
    BT_GATT_CHARACTERISTIC(BT_UUID_HIDS_INFO, BT_GATT_CHRC_READ, BT_GATT_PERM_READ,
                           read_info, NULL, NULL),
    BT_GATT_CHARACTERISTIC(BT_UUID_HIDS_REPORT_MAP, BT_GATT_CHRC_READ,
                           BT_GATT_PERM_READ_ENCRYPT, read_report_map, NULL, NULL),

    BT_GATT_CHARACTERISTIC(BT_UUID_HIDS_REPORT, BT_GATT_CHRC_READ | BT_GATT_CHRC_NOTIFY,
                           BT_GATT_PERM_READ_ENCRYPT, read_empty_report, NULL, NULL),
    BT_GATT_CCC(NULL, BT_GATT_PERM_READ_ENCRYPT | BT_GATT_PERM_WRITE_ENCRYPT),
    BT_GATT_DESCRIPTOR(BT_UUID_HIDS_REPORT_REF, BT_GATT_PERM_READ_ENCRYPT,
                       read_report_ref, NULL, (void *)&ble_reply_ref),

    BT_GATT_CHARACTERISTIC(BT_UUID_HIDS_REPORT,
                           BT_GATT_CHRC_READ | BT_GATT_CHRC_WRITE |
                               BT_GATT_CHRC_WRITE_WITHOUT_RESP,
                           BT_GATT_PERM_READ_ENCRYPT | BT_GATT_PERM_WRITE_ENCRYPT,
                           read_empty_report, write_command, NULL),
    BT_GATT_DESCRIPTOR(BT_UUID_HIDS_REPORT_REF, BT_GATT_PERM_READ_ENCRYPT,
                       read_report_ref, NULL, (void *)&ble_command_ref),

    BT_GATT_CHARACTERISTIC(BT_UUID_HIDS_CTRL_POINT, BT_GATT_CHRC_WRITE_WITHOUT_RESP,
                           BT_GATT_PERM_WRITE, NULL, write_ctrl_point, NULL));

static struct chordis_sync_endpoint ble_sender_of(struct bt_conn *conn) {
    int idx = zmk_ble_profile_index(bt_conn_get_dst(conn));
    return chordis_sync_ep_ble(idx >= 0 ? idx : -1);
}

static void ble_reply(struct bt_conn *conn,
                      const uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE]) {
    int err = bt_gatt_notify(conn, &cdis_sync_hog_svc.attrs[REPLY_ATTR_INDEX],
                             rsp, CHORDIS_HOST_SYNC_REPORT_SIZE);
    if (err != 0) {
        LOG_DBG("host-sync ble notify failed: %d", err);
    }
}

#if IS_ENABLED(CONFIG_ZMK_CHORDIS_TIMING_TRACE)
static bool ble_reply_trace(struct bt_conn *conn,
                            const uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE]) {
    int err = bt_gatt_notify(conn, &cdis_sync_hog_svc.attrs[REPLY_ATTR_INDEX],
                             rsp, CHORDIS_HOST_SYNC_REPORT_SIZE);
    return err == 0;
}
#endif

static void ble_disconnect_work_handler(struct k_work *work) {
    (void)work;
    atomic_val_t mask = atomic_clear(&ble_disconnected_mask);
    for (int i = 0; i < CHORDIS_SYNC_MAX_BLE_PROFILES; i++) {
        if (mask & BIT(i)) {
            chordis_host_sync_on_disconnect(chordis_sync_ep_ble(i));
        }
    }
}
static K_WORK_DEFINE(ble_disconnect_work, ble_disconnect_work_handler);

static void on_ble_connected(struct bt_conn *conn, uint8_t err) {
    if (err != 0) {
        return;
    }
    ble_profile_conn_remember(conn);
    int idx = zmk_ble_profile_index(bt_conn_get_dst(conn));
    if (idx >= 0 && idx < CHORDIS_SYNC_MAX_BLE_PROFILES) {
        atomic_and(&ble_disconnected_mask, ~BIT(idx));
    }
}

static void on_ble_disconnected(struct bt_conn *conn, uint8_t reason) {
    (void)reason;
    atomic_clear(&rejected_ble[bt_conn_index(conn)]);
    ble_profile_conn_forget(conn);
    int idx = zmk_ble_profile_index(bt_conn_get_dst(conn));
    if (idx >= 0 && idx < CHORDIS_SYNC_MAX_BLE_PROFILES) {
        atomic_or(&ble_disconnected_mask, BIT(idx));
        k_work_submit(&ble_disconnect_work);
    }
}

BT_CONN_CB_DEFINE(cdis_host_sync_conn_cb) = {
    .connected = on_ble_connected,
    .disconnected = on_ble_disconnected,
};

#endif /* IS_ENABLED(CONFIG_ZMK_BLE) */

/* ── Shared request dispatch & endpoint tracking ─────────── */

#if IS_ENABLED(CONFIG_ZMK_BLE)
static void answer_rejected_ble(struct bt_conn *conn, void *data) {
    (void)data;
    uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    for (atomic_val_t n = atomic_clear(&rejected_ble[bt_conn_index(conn)]); n > 0; n--) {
        chordis_host_sync_format_err(CHORDIS_SYNC_ERR_BUSY, ble_sender_of(conn), rsp);
        ble_reply(conn, rsp);
    }
}
#endif

static void answer_rejected(void) {
#if IS_ENABLED(CONFIG_ZMK_USB)
    uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    for (atomic_val_t n = atomic_clear(&rejected_usb); n > 0; n--) {
        chordis_host_sync_format_err(CHORDIS_SYNC_ERR_BUSY, chordis_sync_ep_usb(), rsp);
        usb_reply(rsp);
    }
#endif
#if IS_ENABLED(CONFIG_ZMK_BLE)
    bt_conn_foreach(BT_CONN_TYPE_LE, answer_rejected_ble, NULL);
#endif
}

static void answer_requests(struct k_work *work) {
    (void)work;
    struct sync_request req;
    uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];

    while (k_msgq_get(&cdis_sync_requests, &req, K_NO_WAIT) == 0) {
        int64_t now = k_uptime_get();
#if IS_ENABLED(CONFIG_ZMK_BLE)
        if (req.conn != NULL) {
            ble_profile_conn_remember(req.conn);
            struct chordis_sync_endpoint sender = ble_sender_of(req.conn);
            chordis_host_sync_handle_packet(req.data, req.len, sender, now, rsp);
            ble_reply(req.conn, rsp);
            bt_conn_unref(req.conn);
            continue;
        }
#endif
#if IS_ENABLED(CONFIG_ZMK_USB)
        chordis_host_sync_handle_packet(req.data, req.len, chordis_sync_ep_usb(),
                                        now, rsp);
        usb_reply(rsp);
#endif
    }
    answer_rejected();
}

static void send_outbound_evts(struct k_work *work) {
    (void)work;
    struct sync_outbound_evt ev;
    while (k_msgq_get(&cdis_sync_outbound_evts, &ev, K_NO_WAIT) == 0) {
        if (ev.target.ble) {
#if IS_ENABLED(CONFIG_ZMK_BLE)
            struct bt_conn *conn = ble_profile_conn_ref(ev.target.profile);
            if (conn != NULL) {
                ble_reply(conn, ev.data);
                bt_conn_unref(conn);
            }
#endif
        } else {
#if IS_ENABLED(CONFIG_ZMK_USB)
            if (zmk_usb_get_conn_state() == ZMK_USB_CONN_HID) {
                usb_reply(ev.data);
            }
#endif
        }
    }
}

static void enqueue_outbound_evt(struct chordis_sync_endpoint target,
                                 const uint8_t evt[CHORDIS_HOST_SYNC_REPORT_SIZE]) {
    struct sync_outbound_evt item;
    item.target = target;
    memcpy(item.data, evt, sizeof(item.data));
    if (k_msgq_put(&cdis_sync_outbound_evts, &item, K_NO_WAIT) != 0) {
        /* Drop oldest queued EVT so the latest state notification wins. */
        struct sync_outbound_evt dropped;
        (void)k_msgq_get(&cdis_sync_outbound_evts, &dropped, K_NO_WAIT);
        (void)k_msgq_put(&cdis_sync_outbound_evts, &item, K_NO_WAIT);
    }
    k_work_submit(&outbound_evt_work);
}

#if IS_ENABLED(CONFIG_ZMK_CHORDIS_TIMING_TRACE)
static void send_outbound_traces(struct k_work *work) {
    (void)work;
    struct sync_outbound_evt ev;
    while (k_msgq_get(&cdis_sync_trace_q, &ev, K_NO_WAIT) == 0) {
        bool ok = false;
        if (ev.target.ble) {
#if IS_ENABLED(CONFIG_ZMK_BLE)
            struct bt_conn *conn = ble_profile_conn_ref(ev.target.profile);
            if (conn != NULL) {
                ok = ble_reply_trace(conn, ev.data);
                bt_conn_unref(conn);
            }
#endif
        } else {
#if IS_ENABLED(CONFIG_ZMK_USB)
            ok = usb_reply_trace(ev.data);
#endif
        }
        chordis_trace_on_tx_result(ok);
    }
}

static void enqueue_outbound_trace(struct chordis_sync_endpoint target,
                                   const uint8_t pkt[CHORDIS_HOST_SYNC_REPORT_SIZE]) {
    struct sync_outbound_evt item;
    item.target = target;
    memcpy(item.data, pkt, sizeof(item.data));
    /* Never block typing: drop excess trace packets silently (the host detects
     * gaps via the sequence number). */
    if (k_msgq_put(&cdis_sync_trace_q, &item, K_NO_WAIT) == 0) {
        k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &outbound_trace_work);
    }
}
#endif

static struct chordis_sync_endpoint selected_endpoint(void) {
    struct zmk_endpoint_instance ep = zmk_endpoints_selected();
#if IS_ENABLED(CONFIG_ZMK_BLE)
    if (ep.transport == ZMK_TRANSPORT_BLE) {
        return chordis_sync_ep_ble(zmk_ble_active_profile_index());
    }
#endif
#if IS_ENABLED(CONFIG_ZMK_USB)
    if (ep.transport == ZMK_TRANSPORT_USB) {
        return chordis_sync_ep_usb();
    }
#endif
    (void)ep;
    return chordis_sync_ep_ble(-1);
}

static void endpoint_work_handler(struct k_work *work) {
    (void)work;
    chordis_host_sync_set_active_endpoint(selected_endpoint(), k_uptime_get());
}
static K_WORK_DEFINE(endpoint_work, endpoint_work_handler);

static int endpoint_changed_listener(const zmk_event_t *eh) {
    (void)eh;
    k_work_submit(&endpoint_work);
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(cdis_host_sync_endpoint, endpoint_changed_listener);
ZMK_SUBSCRIPTION(cdis_host_sync_endpoint, zmk_endpoint_changed);

static int sync_core_init(void) {
    chordis_host_sync_init();
    chordis_host_sync_register_send_evt_cb(enqueue_outbound_evt);
#if IS_ENABLED(CONFIG_ZMK_CHORDIS_TIMING_TRACE)
    chordis_trace_register_tx_cb(enqueue_outbound_trace);
#endif
    if (!chordis_sources_has_any_layer()) {
        LOG_INF("chordis host-sync: no non-default zmk,chord-input-source layers configured; "
                "layer auto-sync disabled (source_id sync only)");
    }
    return 0;
}

static int sync_endpoint_init(void) {
    chordis_host_sync_set_initial_endpoint(selected_endpoint());
    return 0;
}

SYS_INIT(sync_core_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
SYS_INIT(sync_endpoint_init, APPLICATION, 99);
