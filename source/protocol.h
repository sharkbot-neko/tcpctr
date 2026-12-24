#pragma once

#include <3ds.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include "config.h"

/// Error codes reported as "ERR <n>" on the first response line.
enum {
    PROTO_OK              = 0,
    PROTO_ERR_ARGS        = 1,  ///< Missing / invalid arguments
    PROTO_ERR_PARSE       = 2,  ///< Malformed line or AR code
    PROTO_ERR_SVC         = 3,  ///< svc* failed
    PROTO_ERR_MEM         = 4,  ///< Target memory read/write failed
    PROTO_ERR_UNSUPPORTED = 5,  ///< Operation not supported by this sysmodule
    PROTO_ERR_LIMIT       = 6,  ///< Too many codes / words / bytes
    PROTO_ERR_IO          = 7,  ///< Socket send/recv failure
    PROTO_ERR_NO_TARGET   = 8,  ///< No process attached yet
};

typedef struct {
    int    sock;
    int    err;
    char  *buf;
    size_t cap;
    size_t len;
} resp_t;

static inline void respInit(resp_t *r, int sock, char *buf, size_t cap)
{
    r->sock = sock;
    r->err  = PROTO_OK;
    r->buf  = buf;
    r->cap  = cap;
    r->len  = 0;
    if (cap > 0)
        buf[0] = '\0';
}

static inline void respSetError(resp_t *r, int err, const char *fmt, ...)
{
    if (r->err == PROTO_OK)
        r->err = err;
    va_list ap;
    if (r->len >= r->cap)
        return;
    va_start(ap, fmt);
    vsnprintf(r->buf + r->len, r->cap - r->len, fmt, ap);
    va_end(ap);
    r->len += strlen(r->buf + r->len);
    if (r->len < r->cap && r->len > 0 && r->buf[r->len - 1] != '\n')
    {
        r->buf[r->len++] = '\n';
        if (r->len < r->cap)
            r->buf[r->len] = '\0';
    }
}

static inline void respPrintf(resp_t *r, const char *fmt, ...)
{
    if (r->len >= r->cap)
        return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->buf + r->len, r->cap - r->len, fmt, ap);
    va_end(ap);
    r->len += strlen(r->buf + r->len);
}

static inline int respSendAll(int sock, const char *data, size_t len)
{
    while (len > 0)
    {
        int sent = send(sock, data, len, 0);
        if (sent <= 0)
            return -1;
        data += sent;
        len  -= (size_t)sent;
    }
    return 0;
}

/// Flushes the response in the form: "OK\n" or "ERR <n>\n", body, ".\n".
static inline int respFlush(resp_t *r)
{
    char head[24];
    int n = snprintf(head, sizeof(head), r->err == PROTO_OK ? "OK\n" : "ERR %d\n", r->err);
    if (respSendAll(r->sock, head, (size_t)n) < 0)
        return -1;
    if (r->len > 0 && respSendAll(r->sock, r->buf, r->len) < 0)
        return -1;
    return respSendAll(r->sock, ".\n", 2);
}

/// Returns 1 on a complete line, 0 on timeout, -1 on EOF/error, -2 if too long.
/// 3DS SOC does not implement SO_RCVTIMEO, so use select() for each byte.
static inline int protoReadLine(int sock, char *buf, size_t cap, int timeoutMs)
{
    size_t len = 0;
    while (len < cap)
    {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(sock, &rfds);
        struct timeval tv;
        tv.tv_sec  = timeoutMs / 1000;
        tv.tv_usec = (timeoutMs % 1000) * 1000;
        if (select(sock + 1, &rfds, NULL, NULL, &tv) <= 0)
        {
            buf[len] = '\0';
            return 0;
        }

        char ch;
        int n = recv(sock, &ch, 1, 0);
        if (n == 1)
        {
            if (ch == '\n')
            {
                buf[len] = '\0';
                if (len > 0 && buf[len - 1] == '\r')
                    buf[len - 1] = '\0';
                return 1;
            }
            buf[len++] = ch;
        }
        else if (n == 0)
        {
            buf[len] = '\0';
            return -1; /* peer closed */
        }
        else
        {
            buf[len] = '\0';
            return 0; /* timeout or error */
        }
    }
    buf[cap - 1] = '\0';
    return -2;
}
