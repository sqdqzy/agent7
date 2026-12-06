#include "agent7.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define WINHTTP_ACCESS_TYPE_DEFAULT_PROXY 0
#define WINHTTP_NO_PROXY_NAME NULL
#define WINHTTP_NO_PROXY_BYPASS NULL
#define WINHTTP_FLAG_SECURE 0x00800000
#define WINHTTP_OPTION_SECURE_PROTOCOLS 84
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_0 0x00008000
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_1 0x00001000
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 0x00000800
#define WINHTTP_NO_REQUEST_DATA NULL
#define WINHTTP_NO_ADDITIONAL_HEADERS NULL
#define WINHTTP_QUERY_STATUS_CODE 19
#define WINHTTP_QUERY_FLAG_NUMBER 0x20000000
#define WINHTTP_NO_HEADER_NAME NULL

typedef void *HINTERNET_X;
typedef unsigned short PORT_X;

typedef HINTERNET_X(WINAPI *FnOpen)(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, DWORD);
typedef HINTERNET_X(WINAPI *FnConnect)(HINTERNET_X, LPCWSTR, PORT_X, DWORD);
typedef HINTERNET_X(WINAPI *FnOpenRequest)(HINTERNET_X, LPCSTR, LPCSTR, LPCSTR,
                                           LPCSTR, LPCSTR *, DWORD);
typedef BOOL(WINAPI *FnSetOption)(HINTERNET_X, DWORD, LPVOID, DWORD);
typedef BOOL(WINAPI *FnSendRequest)(HINTERNET_X, LPCWSTR, DWORD, LPVOID, DWORD,
                                    DWORD, DWORD_PTR);
typedef BOOL(WINAPI *FnReceiveResponse)(HINTERNET_X, LPVOID);
typedef BOOL(WINAPI *FnReadData)(HINTERNET_X, LPVOID, DWORD, LPDWORD);
typedef BOOL(WINAPI *FnCloseHandle)(HINTERNET_X);
typedef BOOL(WINAPI *FnQueryHeaders)(HINTERNET_X, DWORD, LPCWSTR, LPCWSTR,
                                     LPVOID, LPDWORD, LPDWORD);

typedef struct {
    HMODULE dll;
    FnOpen Open;
    FnConnect Connect;
    FnOpenRequest OpenRequest;
    FnSetOption SetOption;
    FnSendRequest SendRequest;
    FnReceiveResponse ReceiveResponse;
    FnReadData ReadData;
    FnCloseHandle CloseHandle;
    FnQueryHeaders QueryHeaders;
} HttpApi;

static HttpApi g_api;

/* Last failure bookkeeping so the UI can report a precise reason. */
static DWORD g_err;
static const char *g_stage = "";

DWORD http_last_error(void)
{
    return g_err;
}

const char *http_last_stage(void)
{
    return g_stage;
}

const char *http_error_hint(DWORD err)
{
    if (err == 0) return "";
    if (err == 12185) return "TLS/证书安全通道失败（Win7 需启用 TLS1.2 cipher suite）";
    if (err == 12007) return "域名解析失败（检查 DNS 与网络）";
    if (err == 12029) return "TLS 握手失败（协议或加密套件不被支持）";
    if (err == 12038) return "SSL/TLS 握手失败";
    if (err == 12152) return "连接被重置";
    if (err == 12029 || err == 12038) return "TLS 协商失败";
    if (err == 12114) return "服务器名称无法解析";
    if (err == 12015) return "证书信任失败";
    if (err == 12002) return "内存不足";
    return "请查看错误码";
}

static int load_api(void)
{
    if (g_api.dll) return 1;
    g_api.dll = LoadLibraryA("winhttp.dll");
    if (!g_api.dll) return 0;
    g_api.Open = (FnOpen)GetProcAddress(g_api.dll, "WinHttpOpen");
    g_api.Connect = (FnConnect)GetProcAddress(g_api.dll, "WinHttpConnect");
    g_api.OpenRequest = (FnOpenRequest)GetProcAddress(g_api.dll, "WinHttpOpenRequest");
    g_api.SetOption = (FnSetOption)GetProcAddress(g_api.dll, "WinHttpSetOption");
    g_api.SendRequest = (FnSendRequest)GetProcAddress(g_api.dll, "WinHttpSendRequest");
    g_api.ReceiveResponse = (FnReceiveResponse)GetProcAddress(g_api.dll, "WinHttpReceiveResponse");
    g_api.ReadData = (FnReadData)GetProcAddress(g_api.dll, "WinHttpReadData");
    g_api.CloseHandle = (FnCloseHandle)GetProcAddress(g_api.dll, "WinHttpCloseHandle");
    g_api.QueryHeaders = (FnQueryHeaders)GetProcAddress(g_api.dll, "WinHttpQueryHeaders");
    if (!g_api.Open || !g_api.Connect || !g_api.OpenRequest || !g_api.SetOption ||
        !g_api.SendRequest || !g_api.ReceiveResponse || !g_api.ReadData ||
        !g_api.CloseHandle) {
        FreeLibrary(g_api.dll);
        g_api.dll = NULL;
        return 0;
    }
    /* QueryHeaders is optional; status code simply stays 0 without it. */
    return 1;
}

static void parse_url(const char *url, char *host, size_t hostsz, PORT_X *port,
                      char *path, size_t pathsz, DWORD *flags)
{
    const char *p = url;
    const char *slash, *colon;
    size_t hlen, i;
    int secure = 0;

    if (_strnicmp(p, "http://", 7) == 0) {
        p += 7;
    } else if (_strnicmp(p, "https://", 8) == 0) {
        p += 8;
        secure = 1;
    }
    slash = strchr(p, '/');
    colon = strchr(p, ':');
    hlen = slash ? (size_t)(slash - p) : strlen(p);
    if (colon && (!slash || colon < slash)) hlen = (size_t)(colon - p);
    if (hlen >= hostsz) hlen = hostsz - 1;
    for (i = 0; i < hlen; i++) host[i] = p[i];
    host[hlen] = 0;

    if (colon && (!slash || colon < slash)) {
        *port = (PORT_X)atoi(colon + 1);
    } else {
        *port = secure ? 443 : 80;
    }
    if (slash) {
        strncpy(path, slash, pathsz - 1);
        path[pathsz - 1] = 0;
    } else {
        strcpy(path, "/");
    }
    *flags = secure ? WINHTTP_FLAG_SECURE : 0;
}

static int read_all(HINTERNET_X req, char **out, int *out_len)
{
    int cap = 4096, len = 0;
    char *buf = (char *)malloc(cap);
    char tmp[4096];
    DWORD got = 0;

    if (!buf) return 0;
    for (;;) {
        if (!g_api.ReadData(req, tmp, sizeof(tmp), &got) || got == 0) break;
        if (len + (int)got + 1 > cap) {
            int ncap = cap * 2;
            char *nb;
            while (len + (int)got + 1 > ncap) ncap *= 2;
            nb = (char *)realloc(buf, ncap);
            if (!nb) { free(buf); return 0; }
            buf = nb;
            cap = ncap;
        }
        memcpy(buf + len, tmp, got);
        len += (int)got;
    }
    buf[len] = 0;
    *out = buf;
    *out_len = len;
    return 1;
}

static void close_all(HINTERNET_X req, HINTERNET_X conn, HINTERNET_X sess)
{
    if (req) g_api.CloseHandle(req);
    if (conn) g_api.CloseHandle(conn);
    if (sess) g_api.CloseHandle(sess);
}

static DWORD query_status(HINTERNET_X req)
{
    DWORD code = 0, len = sizeof(code);
    if (!g_api.QueryHeaders) return 0;
    if (!g_api.QueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_NO_HEADER_NAME, NULL, &code, &len, NULL))
        return 0;
    return code;
}

static int post_once(const char *url, const char *key, const char *body,
                     char **out, int *out_len, int *status, DWORD proto)
{
    char host[256], path[1024];
    wchar_t whost[256], headers[2048], wkey[1024];
    PORT_X port;
    DWORD flags;
    HINTERNET_X sess = NULL, conn = NULL, req = NULL;
    int ok = 0;

    parse_url(url, host, sizeof(host), &port, path, sizeof(path), &flags);
    MultiByteToWideChar(CP_ACP, 0, host, -1, whost, 256);

    g_stage = "打开 WinHTTP 会话";
    sess = g_api.Open(L"Agent7", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!sess) { g_err = GetLastError(); goto done; }
    g_api.SetOption(sess, WINHTTP_OPTION_SECURE_PROTOCOLS, &proto, sizeof(proto));

    g_stage = "连接服务器";
    conn = g_api.Connect(sess, whost, port, 0);
    if (!conn) { g_err = GetLastError(); goto done; }

    g_stage = "创建 HTTPS 请求";
    req = g_api.OpenRequest(conn, "POST", path, NULL, NULL, NULL, flags);
    if (!req) { g_err = GetLastError(); goto done; }

    MultiByteToWideChar(CP_ACP, 0, key, -1, wkey, 1024);
    swprintf(headers, 2048,
             L"Content-Type: application/json; charset=utf-8\r\n"
             L"Accept: application/json\r\n"
             L"Authorization: Bearer %s\r\n",
             wkey);

    g_stage = "发送请求（TLS 握手）";
    if (!g_api.SendRequest(req, headers, (DWORD)-1, (LPVOID)body,
                           (DWORD)strlen(body), (DWORD)strlen(body), 0)) {
        g_err = GetLastError();
        goto done;
    }
    g_stage = "接收响应";
    if (!g_api.ReceiveResponse(req, NULL)) { g_err = GetLastError(); goto done; }
    *status = (int)query_status(req);
    g_stage = "读取响应体";
    ok = read_all(req, out, out_len);

done:
    close_all(req, conn, sess);
    return ok;
}

int http_post_json(const char *url, const char *key, const char *body,
                   char **out, int *out_len, int *status)
{
    /* Prefer TLS 1.2; fall back to 1.2+1.1+1.0 for older servers. */
    static const DWORD masks[2] = {
        WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2,
        WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_1 |
            WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_0
    };
    int i;

    *out = NULL;
    *out_len = 0;
    *status = 0;
    g_err = 0;
    g_stage = "";
    if (!load_api()) { g_err = 121; g_stage = "加载 winhttp.dll 失败"; return 0; }

    for (i = 0; i < 2; i++) {
        if (post_once(url, key, body, out, out_len, status, masks[i])) return 1;
    }
    return 0;
}

static int get_once(const char *url, char **out, int *out_len, DWORD proto)
{
    char host[256], path[1024];
    wchar_t whost[256];
    PORT_X port;
    DWORD flags;
    HINTERNET_X sess = NULL, conn = NULL, req = NULL;
    int ok = 0;

    parse_url(url, host, sizeof(host), &port, path, sizeof(path), &flags);
    MultiByteToWideChar(CP_ACP, 0, host, -1, whost, 256);

    g_stage = "打开 WinHTTP 会话";
    sess = g_api.Open(L"Agent7", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!sess) { g_err = GetLastError(); goto done; }
    g_api.SetOption(sess, WINHTTP_OPTION_SECURE_PROTOCOLS, &proto, sizeof(proto));

    g_stage = "连接服务器";
    conn = g_api.Connect(sess, whost, port, 0);
    if (!conn) { g_err = GetLastError(); goto done; }

    g_stage = "创建请求";
    req = g_api.OpenRequest(conn, "GET", path, NULL, NULL, NULL, flags);
    if (!req) { g_err = GetLastError(); goto done; }

    g_stage = "发送请求（TLS 握手）";
    if (!g_api.SendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                           WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        g_err = GetLastError();
        goto done;
    }
    g_stage = "接收响应";
    if (!g_api.ReceiveResponse(req, NULL)) { g_err = GetLastError(); goto done; }
    g_stage = "读取响应体";
    ok = read_all(req, out, out_len);

done:
    close_all(req, conn, sess);
    return ok;
}

int http_get_text(const char *url, char **out, int *out_len)
{
    static const DWORD masks[2] = {
        WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2,
        WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_1 |
            WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_0
    };
    int i;

    *out = NULL;
    *out_len = 0;
    g_err = 0;
    g_stage = "";
    if (!load_api()) { g_err = 121; g_stage = "加载 winhttp.dll 失败"; return 0; }

    for (i = 0; i < 2; i++) {
        if (get_once(url, out, out_len, masks[i])) return 1;
    }
    return 0;
}
