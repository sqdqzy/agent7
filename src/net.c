/*
 * net.c -- HTTPS transport built on mbedTLS (statically linked).
 *
 * Why not WinHTTP/Schannel: Windows 7's Schannel cannot negotiate the
 * cipher suites modern API endpoints require (NVIDIA forces TLS 1.2 with
 * ECDHE + AES-GCM; Win7 only ships CBC suites and its TLS 1.2 support is
 * incomplete without KB3140245).  mbedTLS brings its own TLS stack, so the
 * exe keeps working on Win7 with zero external dependencies.
 */
#include "agent7.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mbedtls/ssl.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/error.h"

/* Generated from the Mozilla CA bundle; see tools/gen_cacert.py */
extern const char agent7_ca_pem[];

static char g_tls_stage[64] = "";
static int g_tls_err = 0;

const char *http_last_stage(void) { return g_tls_stage; }
DWORD http_last_error(void) { return (DWORD)g_tls_err; }

const char *http_last_error_text(void)
{
    static char buf[192];
    if (g_tls_err == 0) { buf[0] = 0; return buf; }
    mbedtls_strerror(g_tls_err, buf, sizeof(buf));
    return buf;
}

const char *http_error_hint(DWORD err)
{
    int e = (int)err;
    if (e == 0) return "";
    if (e == -0x7100) return "TLS 配置无效（版本/加密套件列表不匹配）";
    if (e == -0x7280) return "服务器提前关闭连接";
    if (e == -0x7780) return "服务器拒绝握手（fatal alert）";
    if (e == -0x7800) return "服务器证书校验失败";
    if (e == -0x6F00) return "TLS 握手失败";
    if (e == -0x6F80) return "没有可用的加密套件";
    if (e == -0x0044) return "TCP 连接失败（网络不可达）";
    if (e == -0x0052) return "域名解析失败（检查 DNS）";
    if (e == 12185) return "TLS/证书安全通道失败";
    if (e == 12007) return "域名解析失败（检查 DNS 与网络）";
    if (e == 12015) return "证书信任失败";
    return "见详细错误信息";
}

static void set_stage(const char *s) { lstrcpynA(g_tls_stage, s, 64); }

/* ------------------------------------------------------------------ */

typedef struct {
    char host[256];
    char port[8];
    char path[1024];
    int secure;
} UrlParts;

static void split_url(const char *url, UrlParts *u)
{
    const char *p = url;
    const char *slash, *colon;
    size_t hlen;

    memset(u, 0, sizeof(*u));
    if (_strnicmp(p, "https://", 8) == 0) { p += 8; u->secure = 1; }
    else if (_strnicmp(p, "http://", 7) == 0) { p += 7; }

    slash = strchr(p, '/');
    colon = strchr(p, ':');
    hlen = slash ? (size_t)(slash - p) : strlen(p);
    if (colon && (!slash || colon < slash)) hlen = (size_t)(colon - p);
    if (hlen >= sizeof(u->host)) hlen = sizeof(u->host) - 1;
    memcpy(u->host, p, hlen);
    u->host[hlen] = 0;

    if (colon && (!slash || colon < slash)) {
        size_t plen = slash ? (size_t)(slash - colon - 1) : strlen(colon + 1);
        if (plen >= sizeof(u->port)) plen = sizeof(u->port) - 1;
        memcpy(u->port, colon + 1, plen);
        u->port[plen] = 0;
    } else {
        strcpy(u->port, u->secure ? "443" : "80");
    }

    if (slash) {
        strncpy(u->path, slash, sizeof(u->path) - 1);
        u->path[sizeof(u->path) - 1] = 0;
    } else {
        strcpy(u->path, "/");
    }
}

static int is_ip_literal(const char *h)
{
    int dots = 0;
    const char *p;
    for (p = h; *p; p++) {
        if (*p == ':') return 1;      /* IPv6 */
        if (*p == '.') dots++;
        else if (*p < '0' || *p > '9') return 0;
    }
    return dots == 3;
}

/* ------------------------------------------------------------------ */

typedef struct {
    char *data;
    int len;
    int cap;
} Buf;

static int buf_reserve(Buf *b, int extra)
{
    if (b->len + extra + 1 > b->cap) {
        int ncap = b->cap ? b->cap : 8192;
        char *nb;
        while (b->len + extra + 1 > ncap) ncap *= 2;
        nb = (char *)realloc(b->data, ncap);
        if (!nb) return 0;
        b->data = nb;
        b->cap = ncap;
    }
    return 1;
}

static int buf_append(Buf *b, const char *p, int n)
{
    if (!buf_reserve(b, n)) return 0;
    memcpy(b->data + b->len, p, n);
    b->len += n;
    b->data[b->len] = 0;
    return 1;
}

/* ------------------------------------------------------------------ */

/* Minimal HTTP response reader: status line, headers, body (identity or chunked). */
static int parse_response(const char *raw, int raw_len, int *status,
                           char **body_out, int *body_len)
{
    const char *hdr_end, *p, *body;
    int hlen, blen;
    int chunked = 0;
    const char *cl;

    if (raw_len < 12) return 0;
    if (strncmp(raw, "HTTP/1.", 7) != 0) return 0;

    *status = 0;
    p = strchr(raw, ' ');
    if (p) *status = atoi(p + 1);

    hdr_end = strstr(raw, "\r\n\r\n");
    if (!hdr_end) return 0;
    hlen = (int)(hdr_end - raw) + 4;
    body = raw + hlen;
    blen = raw_len - hlen;

    cl = strstr(raw, "\r\nContent-Length:");
    if (!cl) cl = strstr(raw, "\r\ncontent-length:");
    if (strstr(raw, "\r\nTransfer-Encoding: chunked") ||
        strstr(raw, "\r\ntransfer-encoding: chunked"))
        chunked = 1;

    if (chunked) {
        Buf out;
        const char *p = body;
        const char *end = body + blen;
        memset(&out, 0, sizeof(out));
        while (p < end) {
            const char *eol = (const char *)memchr(p, '\n', (size_t)(end - p));
            char *semi;
            long csz;
            if (!eol) break;
            csz = strtol(p, &semi, 16);
            if (csz <= 0) break;              /* 0-length chunk => end of body */
            p = eol + 1;
            if (p + csz > end) break;
            if (!buf_append(&out, p, (int)csz)) { free(out.data); return 0; }
            p += csz + 2;                    /* skip the trailing CRLF */
        }
        if (!out.data) {
            out.data = (char *)calloc(1, 1);
            out.len = 0;
        }
        *body_out = out.data;
        *body_len = out.len;
        return 1;
    }

    if (cl) {
        int want = atoi(cl + strlen("\r\nContent-Length:"));
        if (want > 0 && want < blen) blen = want;
    }
    *body_out = (char *)malloc(blen > 0 ? blen : 1);
    if (!*body_out) return 0;
    if (blen > 0) memcpy(*body_out, body, blen);
    (*body_out)[blen > 0 ? blen : 0] = 0;
    *body_len = blen;
    return 1;
}

/* ------------------------------------------------------------------ */

typedef struct {
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_x509_crt cacert;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_net_context net;
    int inited;
} Tls;

static void tls_init(Tls *t)
{
    memset(t, 0, sizeof(*t));
    mbedtls_ssl_init(&t->ssl);
    mbedtls_ssl_config_init(&t->conf);
    mbedtls_x509_crt_init(&t->cacert);
    mbedtls_entropy_init(&t->entropy);
    mbedtls_ctr_drbg_init(&t->ctr_drbg);
    mbedtls_net_init(&t->net);
    t->inited = 1;
}

static void tls_free(Tls *t)
{
    if (!t->inited) return;
    mbedtls_net_free(&t->net);
    mbedtls_ssl_free(&t->ssl);
    mbedtls_ssl_config_free(&t->conf);
    mbedtls_x509_crt_free(&t->cacert);
    mbedtls_ctr_drbg_free(&t->ctr_drbg);
    mbedtls_entropy_free(&t->entropy);
    t->inited = 0;
}

static int tls_setup(Tls *t, const UrlParts *u)
{
    int ret;

    set_stage("初始化 TLS 引擎");
    ret = mbedtls_ctr_drbg_seed(&t->ctr_drbg, mbedtls_entropy_func, &t->entropy,
                               (const unsigned char *)"agent7", 6);
    if (ret != 0) { g_tls_err = ret; return 0; }

    set_stage("加载根证书");
    ret = mbedtls_x509_crt_parse(&t->cacert, (const unsigned char *)agent7_ca_pem,
                                 strlen(agent7_ca_pem) + 1);
    if (ret != 0) { g_tls_err = ret; return 0; }

    set_stage("配置 TLS 会话");
    ret = mbedtls_ssl_config_defaults(&t->conf,
                                      MBEDTLS_SSL_IS_CLIENT,
                                      MBEDTLS_SSL_TRANSPORT_STREAM,
                                      MBEDTLS_SSL_PRESET_DEFAULT);
    if (ret != 0) { g_tls_err = ret; return 0; }

    mbedtls_ssl_conf_rng(&t->conf, mbedtls_ctr_drbg_random, &t->ctr_drbg);
    mbedtls_ssl_conf_authmode(&t->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&t->conf, &t->cacert, NULL);
    mbedtls_ssl_conf_min_version(&t->conf, MBEDTLS_SSL_MAJOR_VERSION_3,
                                 MBEDTLS_SSL_MINOR_VERSION_3);
    mbedtls_ssl_conf_max_version(&t->conf, MBEDTLS_SSL_MAJOR_VERSION_3,
                                 MBEDTLS_SSL_MINOR_VERSION_3);

    set_stage("建立 TCP 连接");
    ret = mbedtls_net_connect(&t->net, u->host, u->port, MBEDTLS_NET_PROTO_TCP);
    if (ret != 0) { g_tls_err = ret; return 0; }

    set_stage("创建 SSL 会话");
    ret = mbedtls_ssl_setup(&t->ssl, &t->conf);
    if (ret != 0) { g_tls_err = ret; return 0; }

    mbedtls_ssl_set_bio(&t->ssl, &t->net,
                        mbedtls_net_send, mbedtls_net_recv, mbedtls_net_recv_timeout);

    if (!is_ip_literal(u->host))
        mbedtls_ssl_set_hostname(&t->ssl, u->host);

    set_stage("执行 TLS 握手");
    ret = mbedtls_ssl_handshake(&t->ssl);
    if (ret != 0) { g_tls_err = ret; return 0; }

    return 1;
}

/* Perform one request; returns 1 on success (HTTP response received). */
static int tls_request(const char *url, const char *method, const char *key,
                        const char *body, char **out, int *out_len, int *status)
{
    UrlParts u;
    Tls t;
    char req[4096];
    int req_len, ret;
    Buf raw;
    char *resp_body = NULL;
    int resp_len = 0;

    *out = NULL;
    *out_len = 0;
    *status = 0;
    g_tls_err = 0;
    set_stage("");

    split_url(url, &u);
    if (!u.secure) {
        set_stage("仅支持 https:// 地址");
        g_tls_err = 12007;
        return 0;
    }

    tls_init(&t);
    memset(&raw, 0, sizeof(raw));

    if (!tls_setup(&t, &u)) {
        tls_free(&t);
        return 0;
    }

    req_len = snprintf(req, sizeof(req),
                       "%s %s HTTP/1.1\r\n"
                       "Host: %s\r\n"
                       "User-Agent: agent7/1.0\r\n"
                       "Accept: application/json\r\n"
                       "Connection: close\r\n"
                       "%s%s%s"
                       "Content-Length: %d\r\n"
                       "\r\n",
                       method, u.path, u.host,
                       key ? "Authorization: Bearer " : "",
                       key ? key : "",
                       key ? "\r\n" : "",
                       body ? (int)strlen(body) : 0);
    if (req_len < 0 || req_len >= (int)sizeof(req)) {
        set_stage("请求头过长");
        tls_free(&t);
        return 0;
    }

    set_stage("发送请求");
    ret = mbedtls_ssl_write(&t.ssl, (const unsigned char *)req, req_len);
    if (ret != req_len) { g_tls_err = ret; goto fail; }
    if (body && *body) {
        int blen = (int)strlen(body);
        ret = mbedtls_ssl_write(&t.ssl, (const unsigned char *)body, blen);
        if (ret != blen) { g_tls_err = ret; goto fail; }
    }

    set_stage("读取响应");
    for (;;) {
        char tmp[8192];
        int got;
        ret = mbedtls_ssl_read(&t.ssl, (unsigned char *)tmp, sizeof(tmp));
        if (ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) break;
        if (ret < 0) { g_tls_err = ret; goto fail; }
        if (ret == 0) break;
        if (!buf_append(&raw, tmp, ret)) { g_tls_err = -0x3F00; goto fail; }
    }

    if (!parse_response(raw.data ? raw.data : "", raw.len, status,
                        &resp_body, &resp_len)) {
        set_stage("解析 HTTP 响应失败");
        g_tls_err = -0x3F00;
        goto fail;
    }

    *out = resp_body;
    *out_len = resp_len;
    free(raw.data);
    mbedtls_ssl_close_notify(&t.ssl);
    tls_free(&t);
    return 1;

fail:
    free(raw.data);
    free(resp_body);
    tls_free(&t);
    return 0;
}

int http_post_json(const char *url, const char *key, const char *body,
                   char **out, int *out_len, int *status)
{
    return tls_request(url, "POST", key, body, out, out_len, status);
}

int http_get_text(const char *url, char **out, int *out_len)
{
    int status = 0;
    return tls_request(url, "GET", NULL, NULL, out, out_len, &status);
}
