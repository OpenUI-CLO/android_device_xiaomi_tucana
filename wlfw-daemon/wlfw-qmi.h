/*
 * Copyright (C) 2026 OpenUI Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 */

/* QMI message building and parsing for wlfw-daemon; no I/O, so it is tested on the host. */
#pragma once

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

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

static inline void qmi_init(struct qmi_buf *b, uint8_t flags, uint16_t txn, uint16_t msg_id) {
    struct qmi_hdr *h = (struct qmi_hdr *)b->data;
    h->flags = flags;
    h->txn_id = txn;
    h->msg_id = msg_id;
    h->msg_len = 0;
    b->len = sizeof(*h);
}

static inline bool qmi_put_tlv(struct qmi_buf *b, uint8_t type, const void *val, uint16_t vlen) {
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

static inline bool qmi_put_u8(struct qmi_buf *b, uint8_t type, uint8_t v) {
    return qmi_put_tlv(b, type, &v, 1);
}

static inline bool qmi_put_u32(struct qmi_buf *b, uint8_t type, uint32_t v) {
    return qmi_put_tlv(b, type, &v, 4);
}

static inline bool qmi_put_var16(struct qmi_buf *b, uint8_t type, const void *val, uint16_t vlen) {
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

static inline const uint8_t *qmi_find_tlv(const uint8_t *msg, size_t msg_len, uint8_t type,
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

static inline int qmi_check_result(const uint8_t *msg, size_t len, uint16_t *out_err) {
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
