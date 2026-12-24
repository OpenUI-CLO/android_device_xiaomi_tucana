/*
 * Copyright (C) 2026 OpenUI Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 */

#define LOG_TAG "wlfw-daemon"

#include <errno.h>
#include <fcntl.h>
#include <libqrtr.h>
#include <limits.h>
#include <log/log.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>

#define QRTR_SVC_DMS                    2
#define QRTR_SVC_WLFW                   69

#define QMI_DMS_GET_MAC_ADDRESS_REQ     0x005C
#define DMS_DEVICE_MAC_WLAN             0

#define QMI_WLFW_IND_REGISTER_REQ       0x0020
#define QMI_WLFW_FW_READY_IND           0x0021
#define QMI_WLFW_MSA_READY_IND          0x0022
#define QMI_WLFW_CAP_REQ                0x0024
#define QMI_WLFW_BDF_DOWNLOAD_REQ       0x0025
#define QMI_WLFW_CAL_REPORT_REQ         0x0026
#define QMI_WLFW_INITIATE_CAL_DL_IND    0x0028
#define QMI_WLFW_CAL_DOWNLOAD_REQ       0x0029
#define QMI_WLFW_INITIATE_CAL_UPD_IND   0x002A
#define QMI_WLFW_CAL_UPDATE_REQ         0x002B
#define QMI_WLFW_MAC_ADDR_REQ           0x0033

#define WLFW_MAX_CHUNK                  6144
#define WLFW_MAX_CAL_IDS                5
#define WLFW_BDF_TYPE_BIN               0

#define BDF_DIR                         "/vendor/firmware_mnt/image"
#define CAL_DIR                         "/data/vendor/wifi"

struct qmi_hdr {
    uint8_t flags;
    uint16_t txn_id;
    uint16_t msg_id;
    uint16_t msg_len;
} __attribute__((packed));

struct qmi_buf {
    uint8_t data[8192];
    size_t len;
};

static uint16_t g_txn_id = 1;

static void qmi_init(struct qmi_buf *b, uint8_t flags, uint16_t txn, uint16_t msg_id) {
    struct qmi_hdr *h = (struct qmi_hdr *)b->data;
    h->flags = flags;
    h->txn_id = txn;
    h->msg_id = msg_id;
    h->msg_len = 0;
    b->len = sizeof(*h);
}

static bool qmi_put_tlv(struct qmi_buf *b, uint8_t type, const void *val, uint16_t vlen) {
    if (b->len + 3 + vlen > sizeof(b->data))
        return false;
    b->data[b->len++] = type;
    b->data[b->len++] = (uint8_t)(vlen & 0xff);
    b->data[b->len++] = (uint8_t)((vlen >> 8) & 0xff);
    if (vlen > 0) {
        memcpy(b->data + b->len, val, vlen);
        b->len += vlen;
    }
    struct qmi_hdr *h = (struct qmi_hdr *)b->data;
    h->msg_len = (uint16_t)(b->len - sizeof(*h));
    return true;
}

static bool qmi_put_u8(struct qmi_buf *b, uint8_t type, uint8_t v) {
    return qmi_put_tlv(b, type, &v, 1);
}

static bool qmi_put_u32(struct qmi_buf *b, uint8_t type, uint32_t v) {
    return qmi_put_tlv(b, type, &v, 4);
}

static bool qmi_put_var16(struct qmi_buf *b, uint8_t type, const void *val, uint16_t vlen) {
    if (b->len + 3 + 2 + vlen > sizeof(b->data))
        return false;
    uint16_t tlen = (uint16_t)(2 + vlen);
    b->data[b->len++] = type;
    b->data[b->len++] = (uint8_t)(tlen & 0xff);
    b->data[b->len++] = (uint8_t)((tlen >> 8) & 0xff);
    b->data[b->len++] = (uint8_t)(vlen & 0xff);
    b->data[b->len++] = (uint8_t)((vlen >> 8) & 0xff);
    if (vlen > 0) {
        memcpy(b->data + b->len, val, vlen);
        b->len += vlen;
    }
    struct qmi_hdr *h = (struct qmi_hdr *)b->data;
    h->msg_len = (uint16_t)(b->len - sizeof(*h));
    return true;
}

static const uint8_t *qmi_find_tlv(const uint8_t *msg, size_t msg_len, uint8_t type,
                                   uint16_t *out_len) {
    if (msg_len < sizeof(struct qmi_hdr))
        return NULL;
    size_t pos = sizeof(struct qmi_hdr);
    while (pos + 3 <= msg_len) {
        uint8_t t = msg[pos];
        uint16_t l = (uint16_t)msg[pos + 1] | ((uint16_t)msg[pos + 2] << 8);
        pos += 3;
        if (pos + l > msg_len)
            return NULL;
        if (t == type) {
            if (out_len)
                *out_len = l;
            return msg + pos;
        }
        pos += l;
    }
    return NULL;
}

static int qmi_check_result(const uint8_t *msg, size_t len, uint16_t *out_err) {
    uint16_t tlen = 0;
    const uint8_t *v = qmi_find_tlv(msg, len, 0x02, &tlen);
    if (!v || tlen < 4)
        return -EPROTO;
    uint16_t res = (uint16_t)v[0] | ((uint16_t)v[1] << 8);
    uint16_t err = (uint16_t)v[2] | ((uint16_t)v[3] << 8);
    if (out_err)
        *out_err = err;
    return res == 0 ? 0 : -EIO;
}

/* Packets qmi_txn_sync() read on the daemon socket that were not its response. */
#define WLFW_RETRY_MIN_MS 1000u
#define WLFW_RETRY_MAX_MS 60000u
#define WLFW_PENDING_MAX 16
struct wlfw_pending {
    struct sockaddr_qrtr sq;
    size_t len;
    uint8_t data[8192];
};
static struct wlfw_pending g_pending[WLFW_PENDING_MAX];
static unsigned int g_pending_head, g_pending_count;
static int g_daemon_sock = -1;

static void pending_push(const struct sockaddr_qrtr *sq, const uint8_t *buf, size_t len) {
    if (g_pending_count == WLFW_PENDING_MAX) {
        ALOGW("pending queue full: dropping the oldest packet");
        g_pending_head = (g_pending_head + 1) % WLFW_PENDING_MAX;
        g_pending_count--;
    }
    struct wlfw_pending *p = &g_pending[(g_pending_head + g_pending_count) % WLFW_PENDING_MAX];
    p->sq = *sq;
    p->len = len > sizeof(p->data) ? sizeof(p->data) : len;
    memcpy(p->data, buf, p->len);
    g_pending_count++;
}

static bool pending_pop(struct sockaddr_qrtr *sq, uint8_t *buf, size_t cap, ssize_t *len) {
    if (g_pending_count == 0)
        return false;
    struct wlfw_pending *p = &g_pending[g_pending_head];
    size_t n = p->len > cap ? cap : p->len;
    *sq = p->sq;
    memcpy(buf, p->data, n);
    *len = (ssize_t)n;
    g_pending_head = (g_pending_head + 1) % WLFW_PENDING_MAX;
    g_pending_count--;
    return true;
}

static int64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/*
 * Synchronous QMI request/response. On the daemon socket, every other packet read while
 * waiting (server notices, indications) is queued for run_daemon() instead of dropped.
 */
static ssize_t qmi_txn_sync(int sock, uint32_t node, uint32_t port,
                            struct qmi_buf *req, uint8_t *resp, size_t resp_cap,
                            unsigned int timeout_ms) {
    struct qmi_hdr *rh = (struct qmi_hdr *)req->data;
    uint16_t want_txn = rh->txn_id;
    uint16_t want_msg = rh->msg_id;

    if (qrtr_sendto(sock, node, port, req->data, (unsigned int)req->len) < 0)
        return -errno;

    static uint8_t pkt[8192];
    const int64_t deadline = mono_ms() + timeout_ms;
    for (;;) {
        int64_t left = deadline - mono_ms();
        if (left <= 0)
            return -ETIMEDOUT;
        int pr = qrtr_poll(sock, left > 500 ? 500 : (unsigned int)left);
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            return -errno;
        }
        if (pr == 0)
            continue;
        struct sockaddr_qrtr sq;
        socklen_t sl = sizeof(sq);
        ssize_t n = recvfrom(sock, pkt, sizeof(pkt), 0, (struct sockaddr *)&sq, &sl);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -errno;
        }
        if (sq.sq_port != QRTR_PORT_CTRL && (size_t)n >= sizeof(struct qmi_hdr)) {
            const struct qmi_hdr *h = (const struct qmi_hdr *)pkt;
            if (h->flags == QMI_RESPONSE && h->txn_id == want_txn && h->msg_id == want_msg) {
                size_t m = (size_t)n > resp_cap ? resp_cap : (size_t)n;
                memcpy(resp, pkt, m);
                return (ssize_t)m;
            }
        }
        /* Keep what run_daemon() acts on: server notices and indications, not late responses. */
        if (sock == g_daemon_sock &&
            (sq.sq_port == QRTR_PORT_CTRL ||
             ((size_t)n >= sizeof(struct qmi_hdr) &&
              ((const struct qmi_hdr *)pkt)->flags == QMI_INDICATION)))
            pending_push(&sq, pkt, (size_t)n);
    }
}

static bool lookup_qrtr_service(uint32_t service, uint32_t *out_node, uint32_t *out_port,
                                unsigned int timeout_ms) {
    int sock = qrtr_open(0);
    if (sock < 0)
        return false;
    if (qrtr_new_lookup(sock, service, 0, 0) < 0) {
        qrtr_close(sock);
        return false;
    }
    uint8_t buf[256];
    bool found = false;
    for (unsigned int elapsed = 0; elapsed < timeout_ms && !found; ) {
        int pr = qrtr_poll(sock, 200);
        if (pr < 0)
            break;
        if (pr == 0) {
            elapsed += 200;
            continue;
        }
        struct sockaddr_qrtr sq;
        socklen_t sl = sizeof(sq);
        ssize_t n = recvfrom(sock, buf, sizeof(buf), 0, (struct sockaddr *)&sq, &sl);
        if (n < 0)
            continue;
        struct qrtr_packet pkt;
        if (qrtr_decode(&pkt, buf, (size_t)n, &sq) < 0)
            continue;
        if (pkt.type == QRTR_TYPE_NEW_SERVER && pkt.service == service) {
            *out_node = pkt.node;
            *out_port = pkt.port;
            found = true;
        }
    }
    qrtr_close(sock);
    return found;
}

static bool fetch_dms_wlan_mac(bool has_dms, uint32_t dms_node, uint32_t dms_port,
                               uint8_t mac_out[6]) {
    if (!has_dms && !lookup_qrtr_service(QRTR_SVC_DMS, &dms_node, &dms_port, 2000)) {
        ALOGW("QMI DMS service not available for factory MAC lookup");
        return false;
    }

    int sock = qrtr_open(0);
    if (sock < 0)
        return false;

    struct qmi_buf req;
    uint8_t resp[256];
    qmi_init(&req, QMI_REQUEST, g_txn_id++, QMI_DMS_GET_MAC_ADDRESS_REQ);
    qmi_put_u32(&req, 0x01, DMS_DEVICE_MAC_WLAN);

    ssize_t n = qmi_txn_sync(sock, dms_node, dms_port, &req, resp, sizeof(resp), 3000);
    qrtr_close(sock);
    if (n < 0) {
        ALOGW("DMS get MAC failed: %zd", n);
        return false;
    }
    uint16_t qerr = 0;
    if (qmi_check_result(resp, (size_t)n, &qerr) < 0) {
        ALOGW("DMS get MAC returned QMI error %u", qerr);
        return false;
    }
    uint16_t tlen = 0;
    const uint8_t *v = qmi_find_tlv(resp, (size_t)n, 0x10, &tlen);
    if (!v || tlen < 7 || v[0] != 6) {
        ALOGW("DMS get MAC unexpected TLV len=%u", tlen);
        return false;
    }
    memcpy(mac_out, v + 1, 6);
    if ((mac_out[0] == 0 && mac_out[1] == 0 && mac_out[2] == 0 &&
         mac_out[3] == 0 && mac_out[4] == 0 && mac_out[5] == 0) ||
        (mac_out[0] & 0x01) != 0) {
        ALOGW("DMS returned invalid MAC %02x:%02x:%02x:%02x:%02x:%02x",
              mac_out[0], mac_out[1], mac_out[2], mac_out[3], mac_out[4], mac_out[5]);
        return false;
    }
    ALOGI("Read factory WLAN MAC from modem DMS: %02x:%02x:%02x:%02x:%02x:%02x",
          mac_out[0], mac_out[1], mac_out[2], mac_out[3], mac_out[4], mac_out[5]);
    return true;
}

static uint8_t *read_whole_file(const char *path, size_t *out_len) {
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return NULL;
    struct stat sb;
    if (fstat(fd, &sb) < 0 || sb.st_size <= 0 || sb.st_size > 2 * 1024 * 1024) {
        close(fd);
        return NULL;
    }
    uint8_t *buf = malloc((size_t)sb.st_size);
    if (!buf) {
        close(fd);
        return NULL;
    }
    size_t off = 0;
    while (off < (size_t)sb.st_size) {
        ssize_t r = read(fd, buf + off, (size_t)sb.st_size - off);
        if (r <= 0) {
            free(buf);
            close(fd);
            return NULL;
        }
        off += (size_t)r;
    }
    close(fd);
    *out_len = (size_t)sb.st_size;
    return buf;
}

static int wlfw_send_bdf(int sock, uint32_t node, uint32_t port, uint32_t board_id) {
    char path[PATH_MAX];
    size_t fsize = 0;
    uint8_t *fdata = NULL;
    uint32_t file_id = board_id;

    if (board_id < 0x100) {
        snprintf(path, sizeof(path), "%s/bdwlan.b%02x", BDF_DIR, board_id);
        fdata = read_whole_file(path, &fsize);
    } else {
        snprintf(path, sizeof(path), "%s/bdwlan.%03x", BDF_DIR, board_id);
        fdata = read_whole_file(path, &fsize);
    }
    if (!fdata) {
        snprintf(path, sizeof(path), "%s/bdwlan.bin", BDF_DIR);
        fdata = read_whole_file(path, &fsize);
        file_id = 0;
    }
    if (!fdata) {
        ALOGE("Failed to read BDF for board_id=0x%x in %s", board_id, BDF_DIR);
        return -ENOENT;
    }

    ALOGI("Downloading BDF %s (%zu bytes, board_id=0x%x)", path, fsize, board_id);

    struct qmi_buf req;
    uint8_t resp[256];
    size_t offset = 0;
    uint32_t seg_id = 0;
    int ret = 0;

    while (offset < fsize) {
        size_t rem = fsize - offset;
        uint16_t chunk = rem > WLFW_MAX_CHUNK ? WLFW_MAX_CHUNK : (uint16_t)rem;
        uint8_t is_end = (offset + chunk >= fsize) ? 1 : 0;

        qmi_init(&req, QMI_REQUEST, g_txn_id++, QMI_WLFW_BDF_DOWNLOAD_REQ);
        qmi_put_u8(&req, 0x01, 1);
        qmi_put_u32(&req, 0x10, file_id);
        qmi_put_u32(&req, 0x11, (uint32_t)fsize);
        qmi_put_u32(&req, 0x12, seg_id);
        qmi_put_var16(&req, 0x13, fdata + offset, chunk);
        qmi_put_u8(&req, 0x14, is_end);
        qmi_put_u8(&req, 0x15, WLFW_BDF_TYPE_BIN);

        ssize_t n = qmi_txn_sync(sock, node, port, &req, resp, sizeof(resp), 5000);
        if (n < 0) {
            ALOGE("BDF download seg %u failed: %zd", seg_id, n);
            ret = (int)n;
            break;
        }
        uint16_t qerr = 0;
        if (qmi_check_result(resp, (size_t)n, &qerr) < 0) {
            ALOGE("BDF download seg %u QMI error %u", seg_id, qerr);
            ret = -EIO;
            break;
        }
        offset += chunk;
        seg_id++;
    }

    free(fdata);
    if (ret == 0)
        ALOGI("BDF download complete (%u segments)", seg_id);
    return ret;
}

static int wlfw_send_mac_addr(int sock, uint32_t node, uint32_t port, const uint8_t mac[6]) {
    struct qmi_buf req;
    uint8_t resp[256];
    qmi_init(&req, QMI_REQUEST, g_txn_id++, QMI_WLFW_MAC_ADDR_REQ);
    qmi_put_tlv(&req, 0x10, mac, 6);

    ssize_t n = qmi_txn_sync(sock, node, port, &req, resp, sizeof(resp), 3000);
    if (n < 0) {
        ALOGW("WLFW MAC addr req failed: %zd", n);
        return (int)n;
    }
    uint16_t qerr = 0;
    if (qmi_check_result(resp, (size_t)n, &qerr) < 0) {
        ALOGW("WLFW MAC addr req QMI error %u", qerr);
        return -EIO;
    }
    ALOGI("Sent factory WLAN MAC to firmware");
    return 0;
}

static int wlfw_send_cal_report(int sock, uint32_t node, uint32_t port) {
    uint8_t meta_buf[1 + 4 * WLFW_MAX_CAL_IDS];
    uint8_t count = 0;

    for (uint32_t id = 0; id < WLFW_MAX_CAL_IDS; id++) {
        char path[PATH_MAX];
        struct stat sb;
        snprintf(path, sizeof(path), "%s/wlfw_cal_%02u.bin", CAL_DIR, id);
        if (stat(path, &sb) == 0 && sb.st_size > 0) {
            memcpy(meta_buf + 1 + 4 * count, &id, 4);
            count++;
        }
    }
    meta_buf[0] = count;

    struct qmi_buf req;
    uint8_t resp[256];
    qmi_init(&req, QMI_REQUEST, g_txn_id++, QMI_WLFW_CAL_REPORT_REQ);
    qmi_put_tlv(&req, 0x01, meta_buf, (uint16_t)(1 + 4 * count));

    ssize_t n = qmi_txn_sync(sock, node, port, &req, resp, sizeof(resp), 5000);
    if (n < 0) {
        ALOGE("WLFW cal report failed: %zd", n);
        return (int)n;
    }
    uint16_t qerr = 0;
    if (qmi_check_result(resp, (size_t)n, &qerr) < 0) {
        ALOGE("WLFW cal report QMI error %u", qerr);
        return -EIO;
    }
    ALOGI("WLFW cal report sent (%u cached cal files)", count);
    return 0;
}

static void wlfw_handle_cal_download(int sock, uint32_t node, uint32_t port, uint32_t cal_id) {
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/wlfw_cal_%02u.bin", CAL_DIR, cal_id);
    size_t fsize = 0;
    uint8_t *fdata = read_whole_file(path, &fsize);

    struct qmi_buf req;
    uint8_t resp[256];

    if (!fdata) {
        qmi_init(&req, QMI_REQUEST, g_txn_id++, QMI_WLFW_CAL_DOWNLOAD_REQ);
        qmi_put_u8(&req, 0x01, 0);
        qmi_put_u32(&req, 0x10, cal_id);
        qmi_put_u8(&req, 0x14, 1);
        ssize_t n = qmi_txn_sync(sock, node, port, &req, resp, sizeof(resp), 5000);
        if (n < 0 || qmi_check_result(resp, (size_t)n, NULL) < 0)
            ALOGW("CAL download id=%u: no %s, and the empty reply failed", cal_id, path);
        else
            ALOGI("CAL download id=%u: no %s, sent an empty reply", cal_id, path);
        return;
    }

    size_t offset = 0;
    uint32_t seg_id = 0;
    while (offset < fsize) {
        size_t rem = fsize - offset;
        uint16_t chunk = rem > WLFW_MAX_CHUNK ? WLFW_MAX_CHUNK : (uint16_t)rem;
        uint8_t is_end = (offset + chunk >= fsize) ? 1 : 0;

        qmi_init(&req, QMI_REQUEST, g_txn_id++, QMI_WLFW_CAL_DOWNLOAD_REQ);
        qmi_put_u8(&req, 0x01, 1);
        qmi_put_u32(&req, 0x10, cal_id);
        qmi_put_u32(&req, 0x11, (uint32_t)fsize);
        qmi_put_u32(&req, 0x12, seg_id);
        qmi_put_var16(&req, 0x13, fdata + offset, chunk);
        qmi_put_u8(&req, 0x14, is_end);

        ssize_t n = qmi_txn_sync(sock, node, port, &req, resp, sizeof(resp), 5000);
        if (n < 0 || qmi_check_result(resp, (size_t)n, NULL) < 0) {
            ALOGE("CAL download id=%u seg=%u failed: %s", cal_id, seg_id,
                  n < 0 ? strerror((int)-n) : "error in the response");
            break;
        }
        offset += chunk;
        seg_id++;
    }
    free(fdata);
    if (offset >= fsize)
        ALOGI("CAL download id=%u complete (%zu bytes)", cal_id, fsize);
    else
        ALOGE("CAL download id=%u stopped at %zu of %zu bytes", cal_id, offset, fsize);
}

static void wlfw_handle_cal_update(int sock, uint32_t node, uint32_t port,
                                   uint32_t cal_id, uint32_t total_size) {
    char tmp_path[PATH_MAX];
    char final_path[PATH_MAX];
    snprintf(tmp_path, sizeof(tmp_path), "%s/wlfw_cal_%02u.bin.tmp", CAL_DIR, cal_id);
    snprintf(final_path, sizeof(final_path), "%s/wlfw_cal_%02u.bin", CAL_DIR, cal_id);

    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0660);
    if (fd < 0) {
        ALOGW("Failed to create %s: %s", tmp_path, strerror(errno));
        return;
    }

    struct qmi_buf req;
    uint8_t resp[8192];
    uint32_t seg_id = 0;
    size_t written = 0;
    bool ok = true;

    for (;;) {
        qmi_init(&req, QMI_REQUEST, g_txn_id++, QMI_WLFW_CAL_UPDATE_REQ);
        qmi_put_u32(&req, 0x01, cal_id);
        qmi_put_u32(&req, 0x02, seg_id);

        ssize_t n = qmi_txn_sync(sock, node, port, &req, resp, sizeof(resp), 5000);
        if (n < 0 || qmi_check_result(resp, (size_t)n, NULL) < 0) {
            ALOGW("CAL update id=%u seg=%u failed", cal_id, seg_id);
            ok = false;
            break;
        }
        uint16_t dlen = 0;
        const uint8_t *dv = qmi_find_tlv(resp, (size_t)n, 0x13, &dlen);
        if (dv && dlen >= 2) {
            uint16_t clen = (uint16_t)dv[0] | ((uint16_t)dv[1] << 8);
            if (2 + clen <= dlen && clen > 0) {
                if (write(fd, dv + 2, clen) != clen) {
                    ok = false;
                    break;
                }
                written += clen;
            }
        }
        uint16_t elen = 0;
        const uint8_t *ev = qmi_find_tlv(resp, (size_t)n, 0x14, &elen);
        if (ev && elen >= 1 && ev[0] == 1)
            break;
        seg_id++;
        if (seg_id > 512) {
            ok = false;
            break;
        }
    }

    if (fsync(fd) != 0)
        ok = false;
    if (close(fd) != 0)
        ok = false;
    if (ok && written > 0 && rename(tmp_path, final_path) == 0) {
        int dfd = open(CAL_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dfd >= 0) {
            (void)fsync(dfd);
            close(dfd);
        }
        ALOGI("Saved calibration id=%u (%zu/%u bytes)", cal_id, written, total_size);
    } else {
        ALOGW("Calibration id=%u not saved (%zu/%u bytes): %s", cal_id, written, total_size,
              ok && written > 0 ? strerror(errno) : "update failed");
        unlink(tmp_path);
    }
}

static bool wlfw_bootstrap(int ind_sock, uint32_t wlfw_node, uint32_t wlfw_port,
                           bool has_dms, uint32_t dms_node, uint32_t dms_port) {
    struct qmi_buf req;
    uint8_t resp[512];
    uint16_t qerr = 0;

    /* 1. Register indications on the long-lived ind_sock. */
    qmi_init(&req, QMI_REQUEST, g_txn_id++, QMI_WLFW_IND_REGISTER_REQ);
    qmi_put_u8(&req, 0x10, 1); /* fw_ready_enable */
    qmi_put_u8(&req, 0x11, 1); /* initiate_cal_download_enable */
    qmi_put_u8(&req, 0x12, 1); /* initiate_cal_update_enable */
    qmi_put_u8(&req, 0x13, 1); /* msa_ready_enable */

    ssize_t n = qmi_txn_sync(ind_sock, wlfw_node, wlfw_port, &req, resp, sizeof(resp), 5000);
    if (n < 0 || qmi_check_result(resp, (size_t)n, &qerr) < 0) {
        ALOGE("WLFW ind_register failed: n=%zd qerr=%u", n, qerr);
        return false;
    }

    /* 2. Query capability to get board_id. */
    qmi_init(&req, QMI_REQUEST, g_txn_id++, QMI_WLFW_CAP_REQ);
    n = qmi_txn_sync(ind_sock, wlfw_node, wlfw_port, &req, resp, sizeof(resp), 5000);
    if (n < 0 || qmi_check_result(resp, (size_t)n, &qerr) < 0) {
        ALOGE("WLFW cap_req failed: n=%zd qerr=%u", n, qerr);
        return false;
    }

    uint32_t board_id = 0xFF;
    uint16_t blen = 0;
    const uint8_t *bv = qmi_find_tlv(resp, (size_t)n, 0x11, &blen);
    if (bv && blen >= 4)
        memcpy(&board_id, bv, 4);
    ALOGI("WLFW capability: board_id=0x%x", board_id);

    /* 3. Download BDF. */
    if (wlfw_send_bdf(ind_sock, wlfw_node, wlfw_port, board_id) < 0)
        return false;

    /* 4. Send factory MAC address read from modem DMS. */
    {
        uint8_t mac[6];
        if (fetch_dms_wlan_mac(has_dms, dms_node, dms_port, mac))
            wlfw_send_mac_addr(ind_sock, wlfw_node, wlfw_port, mac);
    }

    /* 5. Send calibration report so firmware completes init and emits FW_READY_IND. */
    if (wlfw_send_cal_report(ind_sock, wlfw_node, wlfw_port) < 0)
        return false;

    return true;
}

static int run_daemon(void) {
    int sock = qrtr_open(0);
    if (sock < 0) {
        ALOGE("qrtr_open failed: %s", strerror(errno));
        return -1;
    }
    g_daemon_sock = sock;
    g_pending_count = 0;

    if (qrtr_new_lookup(sock, QRTR_SVC_WLFW, 0, 0) < 0 ||
        qrtr_new_lookup(sock, QRTR_SVC_DMS, 0, 0) < 0) {
        ALOGE("qrtr_new_lookup failed");
        qrtr_close(sock);
        return -1;
    }

    bool has_wlfw = false;
    bool bootstrapped = false;
    unsigned int retry_ms = WLFW_RETRY_MIN_MS;
    uint32_t wlfw_node = 0, wlfw_port = 0;

    bool has_dms = false;
    uint32_t dms_node = 0, dms_port = 0;

    uint8_t buf[8192];
    int ret = 0;

    for (;;) {
        struct sockaddr_qrtr sq;
        socklen_t sl = sizeof(sq);
        ssize_t n;
        if (!pending_pop(&sq, buf, sizeof(buf), &n)) {
            /* A timer only while a bootstrap retry is pending; otherwise sleep until a packet. */
            struct pollfd pfd = {.fd = sock, .events = POLLIN | POLLERR};
            int pr = poll(&pfd, 1, (has_wlfw && !bootstrapped) ? (int)retry_ms : -1);
            if (pr < 0) {
                if (errno == EINTR)
                    continue;
                ret = -errno;
                break;
            }
            if (pr == 0) {
                if (has_wlfw && !bootstrapped) {
                    bootstrapped = wlfw_bootstrap(sock, wlfw_node, wlfw_port,
                                                  has_dms, dms_node, dms_port);
                    if (bootstrapped) {
                        retry_ms = WLFW_RETRY_MIN_MS;
                    } else {
                        retry_ms = retry_ms >= WLFW_RETRY_MAX_MS / 2 ? WLFW_RETRY_MAX_MS : retry_ms * 2;
                        ALOGW("WLFW bootstrap failed; next retry in %u s", retry_ms / 1000);
                    }
                }
                continue;
            }

            n = recvfrom(sock, buf, sizeof(buf), 0, (struct sockaddr *)&sq, &sl);
            if (n < 0) {
                ret = -errno;
                if (ret == -EINTR)
                    continue;
                if (ret != -ENETRESET)
                    ALOGE("recvfrom failed: %s", strerror(-ret));
                break;
            }
        }

        struct qrtr_packet pkt;
        if (qrtr_decode(&pkt, buf, (size_t)n, &sq) < 0)
            continue;

        if (pkt.type == QRTR_TYPE_NEW_SERVER) {
            if (pkt.service == QRTR_SVC_DMS) {
                dms_node = pkt.node;
                dms_port = pkt.port;
                has_dms = true;
                ALOGI("Found QMI DMS at %u:%u", dms_node, dms_port);
            } else if (pkt.service == QRTR_SVC_WLFW) {
                wlfw_node = pkt.node;
                wlfw_port = pkt.port;
                has_wlfw = true;
                bootstrapped = false;
                ALOGI("Found QMI WLFW at %u:%u", wlfw_node, wlfw_port);
                retry_ms = WLFW_RETRY_MIN_MS;
                /* Give icnss a brief moment to complete MSA_READY before CAP/BDF. */
                usleep(200000);
                bootstrapped = wlfw_bootstrap(sock, wlfw_node, wlfw_port,
                                              has_dms, dms_node, dms_port);
            }
        } else if (pkt.type == QRTR_TYPE_DEL_SERVER) {
            if (pkt.service == QRTR_SVC_WLFW &&
                pkt.node == wlfw_node && pkt.port == wlfw_port) {
                ALOGI("QMI WLFW disconnected");
                has_wlfw = false;
                bootstrapped = false;
            } else if (pkt.service == QRTR_SVC_DMS &&
                       pkt.node == dms_node && pkt.port == dms_port) {
                has_dms = false;
            }
        } else if (pkt.type == QRTR_TYPE_DATA && (size_t)n >= sizeof(struct qmi_hdr)) {
            const struct qmi_hdr *h = (const struct qmi_hdr *)buf;
            if (h->flags != QMI_INDICATION)
                continue;

            if (h->msg_id == QMI_WLFW_FW_READY_IND) {
                ALOGI("WLAN firmware ready!");
            } else if (h->msg_id == QMI_WLFW_MSA_READY_IND) {
                ALOGI("Received MSA_READY_IND");
                retry_ms = WLFW_RETRY_MIN_MS;
                if (has_wlfw && !bootstrapped) {
                    bootstrapped = wlfw_bootstrap(sock, wlfw_node, wlfw_port,
                                                  has_dms, dms_node, dms_port);
                }
            } else if (h->msg_id == QMI_WLFW_INITIATE_CAL_DL_IND) {
                uint16_t clen = 0;
                const uint8_t *cv = qmi_find_tlv(buf, (size_t)n, 0x01, &clen);
                if (cv && clen >= 4) {
                    uint32_t cal_id = 0;
                    memcpy(&cal_id, cv, 4);
                    wlfw_handle_cal_download(sock, wlfw_node, wlfw_port, cal_id);
                }
            } else if (h->msg_id == QMI_WLFW_INITIATE_CAL_UPD_IND) {
                uint16_t clen = 0, slen = 0;
                const uint8_t *cv = qmi_find_tlv(buf, (size_t)n, 0x01, &clen);
                const uint8_t *sv = qmi_find_tlv(buf, (size_t)n, 0x02, &slen);
                if (cv && clen >= 4 && sv && slen >= 4) {
                    uint32_t cal_id = 0, tsz = 0;
                    memcpy(&cal_id, cv, 4);
                    memcpy(&tsz, sv, 4);
                    wlfw_handle_cal_update(sock, wlfw_node, wlfw_port, cal_id, tsz);
                }
            }
        }
    }

    qrtr_close(sock);
    g_daemon_sock = -1;
    return ret;
}

int main(void) {
    int ret;
    do {
        ret = run_daemon();
        if (ret == -ENETRESET)
            usleep(100000);
    } while (ret == -ENETRESET);
    return ret < 0 ? 1 : 0;
}
