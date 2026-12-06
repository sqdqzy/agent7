#include "agent7.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include <wincrypt.h>

#define WM_APP_LOG   (WM_APP + 1)
#define WM_APP_DONE  (WM_APP + 2)

#define IDC_URL   10
#define IDC_KEY   11
#define IDC_MODEL 12
#define IDC_SAVE  13
#define IDC_TASK  14
#define IDC_SEND  15
#define IDC_LOG   16
#define IDC_TEST  17

Config g_cfg;
HWND g_hwnd;
HANDLE g_stop_event;
char g_sandbox[MAX_PATH];

static HWND hUrl, hKey, hModel, hTask, hLog, hSend, hTest;
static char g_task[16384];

/* ------------------------------------------------------------------ */
/* UTF-8 <-> UTF-16 helpers.                                           */
/* Internal representation of every string in this program is UTF-8.    */
/* The Win32 UI is Unicode (W) so the Chinese text renders correctly   */
/* on any system locale, while JSON payloads stay standard UTF-8.       */
/* ------------------------------------------------------------------ */

static wchar_t *utf8_to_w(const char *s)
{
    int n;
    wchar_t *w;
    if (!s) return NULL;
    n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (!w) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

static char *utf16_to_utf8(const wchar_t *s)
{
    int n;
    char *o;
    if (!s) return NULL;
    n = WideCharToMultiByte(CP_UTF8, 0, s, -1, NULL, 0, NULL, NULL);
    if (n <= 0) return NULL;
    o = (char *)malloc((size_t)n);
    if (!o) return NULL;
    WideCharToMultiByte(CP_UTF8, 0, s, -1, o, n, NULL, NULL);
    return o;
}

/* Static-literal converter: cycles through a small pool of buffers. */
static const wchar_t *W(const char *utf8)
{
    static wchar_t pool[16][1024];
    static int idx = 0;
    wchar_t *buf = pool[idx];
    int n;
    idx = (idx + 1) % 16;
    n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, buf, 1024);
    if (n <= 0) { buf[0] = 0; }
    return buf;
}

/* ------------------------------------------------------------------ */
/* Minimal JSON scanning helpers (structure aware, no allocation).      */
/* ------------------------------------------------------------------ */

static const char *json_skip_ws(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

/* Returns the position just after the value that starts at p. */
static const char *json_skip_value(const char *p, const char *end)
{
    p = json_skip_ws(p, end);
    if (p >= end) return p;

    if (*p == '"') {
        p++;
        while (p < end) {
            if (*p == '\\') { p += 2; continue; }
            if (*p == '"') return p + 1;
            p++;
        }
        return end;
    }
    if (*p == '{' || *p == '[') {
        char open = *p;
        char close = (open == '{') ? '}' : ']';
        int depth = 0;
        while (p < end) {
            if (*p == '"') { p = json_skip_value(p, end); continue; }
            if (*p == open) depth++;
            else if (*p == close) { depth--; if (depth == 0) return p + 1; }
            p++;
        }
        return end;
    }
    while (p < end && *p != ',' && *p != '}' && *p != ']' &&
           *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
    return p;
}

/* Find a member of the object starting at obj (obj must point at '{'). */
static const char *obj_member(const char *obj, const char *end, const char *key)
{
    const char *p = obj;
    char tmp[64];
    size_t klen;

    if (!obj || obj >= end || *obj != '{') return NULL;
    p = obj + 1;
    while (p < end) {
        const char *kstart, *kend, *vstart, *vend;
        int n;
        p = json_skip_ws(p, end);
        if (p >= end) break;
        if (*p == '}') break;
        if (*p == ',') { p++; continue; }
        if (*p != '"') break;
        kstart = p;
        kend = json_skip_value(p, end);
        p = json_skip_ws(kend, end);
        if (p >= end || *p != ':') break;
        p++;
        vstart = json_skip_ws(p, end);
        vend = json_skip_value(vstart, end);
        n = (int)(kend - kstart) - 2;
        if (n > 63) n = 63;
        if (n < 0) n = 0;
        memcpy(tmp, kstart + 1, (size_t)n);
        tmp[n] = 0;
        if (strcmp(tmp, key) == 0) return vstart;
        p = vend;
    }
    return NULL;
}

/* Copy a raw JSON string literal (v points at the opening quote).
 * Escape sequences are preserved verbatim so the caller can decode them
 * with json_unescape exactly once. */
static void json_raw_string(const char *v, const char *end, char *out, size_t outsz)
{
    size_t j = 0;
    const char *p = v;
    if (!p || p >= end || *p != '"') { if (outsz) out[0] = 0; return; }
    p++;
    while (p < end && *p != '"' && j + 1 < outsz) {
        if (*p == '\\' && p + 1 < end) {
            out[j++] = *p++;   /* keep the backslash */
            out[j++] = *p++;   /* keep the escaped char */
            continue;
        }
        out[j++] = *p++;
    }
    out[j] = 0;
}

/* Extract a string member of an object into out (UTF-8, unescaped). */
static int obj_get_string(const char *obj, const char *end, const char *key,
                           char *out, size_t outsz)
{
    const char *v = obj_member(obj, end, key);
    char raw[16384];
    if (!v || v >= end || *v != '"') return 0;
    json_raw_string(v, end, raw, sizeof(raw));
    json_unescape(raw, out, outsz);
    return 1;
}

/* Locate the object member and return its bounds. */
static int obj_get_obj(const char *obj, const char *end, const char *key,
                       const char **ostart, const char **oend)
{
    const char *v = obj_member(obj, end, key);
    if (!v) return 0;
    *ostart = v;
    *oend = json_skip_value(v, end);
    return 1;
}

/* ------------------------------------------------------------------ */
/* Basic helpers                                                       */
/* ------------------------------------------------------------------ */

char *dup_str(const char *s)
{
    char *p = (char *)malloc(strlen(s) + 1);
    if (p) strcpy(p, s);
    return p;
}

void json_escape(const char *in, char *out, size_t outsz)
{
    size_t j = 0;
    while (*in && j + 6 < outsz) {
        unsigned char c = (unsigned char)*in++;
        if (c == '"') { out[j++] = '\\'; out[j++] = '"'; }
        else if (c == '\\') { out[j++] = '\\'; out[j++] = '\\'; }
        else if (c == '\n') { out[j++] = '\\'; out[j++] = 'n'; }
        else if (c == '\r') { out[j++] = '\\'; out[j++] = 'r'; }
        else if (c == '\t') { out[j++] = '\\'; out[j++] = 't'; }
        else if (c < 0x20) { j += sprintf(out + j, "\\u%04x", c); }
        else out[j++] = (char)c;
    }
    out[j] = 0;
}

/* Handles \uXXXX (including surrogate pairs) and produces UTF-8. */
static void utf8_put(char *out, size_t outsz, size_t *j, unsigned int cp)
{
    if (cp < 0x80) {
        if (*j + 1 < outsz) out[(*j)++] = (char)cp;
    } else if (cp < 0x800) {
        if (*j + 2 < outsz) {
            out[(*j)++] = (char)(0xC0 | (cp >> 6));
            out[(*j)++] = (char)(0x80 | (cp & 0x3F));
        }
    } else if (cp < 0x10000) {
        if (*j + 3 < outsz) {
            out[(*j)++] = (char)(0xE0 | (cp >> 12));
            out[(*j)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[(*j)++] = (char)(0x80 | (cp & 0x3F));
        }
    } else {
        if (*j + 4 < outsz) {
            out[(*j)++] = (char)(0xF0 | (cp >> 18));
            out[(*j)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            out[(*j)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[(*j)++] = (char)(0x80 | (cp & 0x3F));
        }
    }
}

static int hex4(const char *p, unsigned int *out)
{
    int i;
    unsigned int v = 0;
    for (i = 0; i < 4; i++) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
        else return 0;
    }
    *out = v;
    return 1;
}

void json_unescape(const char *in, char *out, size_t outsz)
{
    size_t j = 0;
    while (*in && j + 2 < outsz) {
        if (*in == '\\' && *(in + 1)) {
            in++;
            if (*in == 'n') out[j++] = '\n';
            else if (*in == 'r') out[j++] = '\r';
            else if (*in == 't') out[j++] = '\t';
            else if (*in == 'b') out[j++] = '\b';
            else if (*in == 'f') out[j++] = '\f';
            else if (*in == '/') out[j++] = '/';
            else if (*in == 'u') {
                unsigned int cp = 0;
                if (hex4(in + 1, &cp)) {
                    in += 4; /* now on the last hex digit */
                    if (cp >= 0xD800 && cp <= 0xDBFF && in[1] == '\\' && in[2] == 'u') {
                        unsigned int lo = 0;
                        if (hex4(in + 3, &lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            in += 6; /* now on the last hex digit of the low half */
                        }
                    }
                    utf8_put(out, outsz, &j, cp);
                } else {
                    out[j++] = *in;
                }
            } else {
                out[j++] = *in;
            }
            in++; /* step past the last byte of this escape sequence */
        } else {
            out[j++] = *in++;
        }
    }
    out[j] = 0;
}

/* Legacy helper kept for compatibility: find first "key":"value" in json. */
int json_find_string(const char *json, const char *key, char *out, size_t outsz)
{
    const char *end;
    const char *v;
    if (!json || !key) return 0;
    end = json + strlen(json);
    v = obj_member(json, end, key);
    if (!v || v >= end || *v != '"') return 0;
    return obj_get_string(json, end, key, out, outsz);
}

void log_line(const char *fmt, ...)
{
    char buf[8192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (g_hwnd) {
        char *s = dup_str(buf);
        if (s) SendMessageA(g_hwnd, WM_APP_LOG, 0, (LPARAM)s);
    } else {
        OutputDebugStringA(buf);
        OutputDebugStringA("\n");
    }
}

/* ------------------------------------------------------------------ */
/* Configuration (registry + DPAPI for the key)                        */
/* ------------------------------------------------------------------ */

static int reg_read_str(HKEY h, const char *name, char *buf, size_t sz)
{
    DWORD type = 0, len = (DWORD)sz;
    if (RegQueryValueExA(h, name, NULL, &type, (BYTE *)buf, &len) != ERROR_SUCCESS)
        return 0;
    if (type != REG_SZ) return 0;
    buf[sz - 1] = 0;
    return 1;
}

void cfg_load(void)
{
    HKEY h;
    memset(&g_cfg, 0, sizeof(g_cfg));
    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Agent7", 0, KEY_READ, &h) != ERROR_SUCCESS)
        return;
    reg_read_str(h, "Url", g_cfg.url, sizeof(g_cfg.url));
    reg_read_str(h, "Model", g_cfg.model, sizeof(g_cfg.model));

    {
        DWORD type = 0, len = 0;
        BYTE *enc = NULL;
        if (RegQueryValueExA(h, "Key", NULL, &type, NULL, &len) == ERROR_SUCCESS &&
            type == REG_BINARY && len > 0) {
            enc = (BYTE *)malloc(len);
            if (enc && RegQueryValueExA(h, "Key", NULL, &type, enc, &len) == ERROR_SUCCESS) {
                DATA_BLOB in, out;
                in.pbData = enc;
                in.cbData = len;
                out.pbData = NULL;
                out.cbData = 0;
                if (CryptUnprotectData(&in, NULL, NULL, NULL, NULL, 0, &out)) {
                    strncpy(g_cfg.key, (char *)out.pbData, sizeof(g_cfg.key) - 1);
                    g_cfg.key[sizeof(g_cfg.key) - 1] = 0;
                    if (out.pbData) LocalFree(out.pbData);
                }
            }
            if (enc) free(enc);
        }
    }
    RegCloseKey(h);
}

void cfg_save(void)
{
    HKEY h;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, "Software\\Agent7", 0, NULL, 0,
                        KEY_WRITE, NULL, &h, NULL) != ERROR_SUCCESS) {
        log_line("保存失败：无法打开注册表项");
        return;
    }
    RegSetValueExA(h, "Url", 0, REG_SZ, (BYTE *)g_cfg.url, (DWORD)strlen(g_cfg.url) + 1);
    RegSetValueExA(h, "Model", 0, REG_SZ, (BYTE *)g_cfg.model, (DWORD)strlen(g_cfg.model) + 1);
    {
        DATA_BLOB in, out;
        in.pbData = (BYTE *)g_cfg.key;
        in.cbData = (DWORD)strlen(g_cfg.key) + 1;
        out.pbData = NULL;
        out.cbData = 0;
        if (CryptProtectData(&in, L"Agent7 API Key", NULL, NULL, NULL, 0, &out)) {
            RegSetValueExA(h, "Key", 0, REG_BINARY, out.pbData, out.cbData);
            if (out.pbData) LocalFree(out.pbData);
        } else {
            log_line("警告：API Key 加密失败，未保存 Key");
        }
    }
    RegCloseKey(h);
    log_line("设置已保存到注册表");
    if (strchr(g_cfg.model, '\\'))
        log_line("提示：模型名里有反斜杠。若接口报“模型不存在”，请改成斜杠 / ");
}

static int stop_requested(void)
{
    return WaitForSingleObject(g_stop_event, 0) == WAIT_OBJECT_0;
}

/* ------------------------------------------------------------------ */
/* Endpoint normalisation: a bare base URL gets /chat/completions.      */
/* ------------------------------------------------------------------ */

static void build_endpoint(const char *url, char *out, size_t outsz)
{
    const char *scheme, *host, *path;
    size_t n;

    while (url[0] && url[strlen(url) - 1] == '/') url++;
    scheme = strstr(url, "://");
    host = scheme ? scheme + 3 : url;
    path = strchr(host, '/');

    n = strlen(url);
    if (n + 17 >= outsz) n = outsz - 18;
    memcpy(out, url, n);
    out[n] = 0;

    if (!path || path[0] == 0 || strcmp(path, "/v1") == 0) {
        strcat(out, "/chat/completions");
    }
}

/* ------------------------------------------------------------------ */
/* Tools                                                               */
/* ------------------------------------------------------------------ */

static void safe_path(const char *rel, char *full, size_t fullsz)
{
    if (!rel[0] || strstr(rel, "..") || rel[1] == ':' || rel[0] == '/' ||
        rel[0] == '\\') {
        snprintf(full, fullsz, "%s\\INVALID", g_sandbox);
        return;
    }
    snprintf(full, fullsz, "%s\\%s", g_sandbox, rel);
}

static void tool_file(const char *args, char *out, size_t outsz)
{
    char action[64], path[512], content[8192], full[MAX_PATH];

    if (!json_find_string(args, "action", action, sizeof(action))) action[0] = 0;
    if (!json_find_string(args, "path", path, sizeof(path))) path[0] = 0;
    if (!json_find_string(args, "content", content, sizeof(content))) content[0] = 0;
    safe_path(path, full, sizeof(full));
    if (strstr(full, "INVALID")) {
        snprintf(out, outsz, "拒绝：路径非法（只允许工作目录内的相对路径）");
        return;
    }
    if (stop_requested()) { strcpy(out, "已停止"); return; }

    if (strcmp(action, "write") == 0 || strcmp(action, "create") == 0) {
        FILE *f = fopen(full, "wb");
        if (!f) { snprintf(out, outsz, "写入失败：%s", full); return; }
        fwrite(content, 1, strlen(content), f);
        fclose(f);
        snprintf(out, outsz, "已写入 %s（%u 字节）", full, (unsigned)strlen(content));
    } else if (strcmp(action, "read") == 0) {
        FILE *f = fopen(full, "rb");
        size_t n;
        if (!f) { snprintf(out, outsz, "读取失败：%s", full); return; }
        n = fread(out, 1, outsz - 1, f);
        out[n] = 0;
        fclose(f);
        snprintf(out + strlen(out), outsz - strlen(out), "（已读取 %u 字节）", (unsigned)n);
    } else if (strcmp(action, "delete") == 0) {
        if (DeleteFileA(full)) snprintf(out, outsz, "已删除 %s", full);
        else snprintf(out, outsz, "删除失败：%s", full);
    } else {
        snprintf(out, outsz, "未知的文件操作：%s", action);
    }
}

static void tool_cmd(const char *args, char *out, size_t outsz)
{
    char command[4096], cmdline[4200];
    SECURITY_ATTRIBUTES sa;
    HANDLE r = NULL, w = NULL;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    DWORD got, total = 0;
    char buf[1024];

    if (!json_find_string(args, "command", command, sizeof(command))) {
        strcpy(out, "缺少 command 参数");
        return;
    }
    if (stop_requested()) { strcpy(out, "已停止"); return; }

    snprintf(cmdline, sizeof(cmdline), "cmd.exe /c %s", command);
    memset(&sa, 0, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    if (!CreatePipe(&r, &w, &sa, 0)) { strcpy(out, "创建管道失败"); return; }
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = w;
    si.hStdError = w;
    memset(&pi, 0, sizeof(pi));
    if (!CreateProcessA(NULL, cmdline, NULL, NULL, TRUE, CREATE_NO_WINDOW,
                        NULL, g_sandbox, &si, &pi)) {
        snprintf(out, outsz, "启动命令失败：%lu", GetLastError());
        CloseHandle(r); CloseHandle(w);
        return;
    }
    CloseHandle(w);
    if (WaitForSingleObject(pi.hProcess, 10000) == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 1);
        snprintf(out, outsz, "命令超时（10 秒），已终止");
    } else {
        out[0] = 0;
        while (total < outsz - 1 && ReadFile(r, buf, sizeof(buf), &got, NULL) && got) {
            size_t n = (got < outsz - 1 - total) ? got : outsz - 1 - total;
            memcpy(out + total, buf, n);
            total += n;
        }
        out[total] = 0;
    }
    CloseHandle(r);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

static void tool_search(const char *args, char *out, size_t outsz)
{
    char query[1024], enc[3072], url[4096];
    char *html = NULL;
    int len = 0, i, j = 0;
    int in_tag = 0;

    if (!json_find_string(args, "query", query, sizeof(query))) {
        strcpy(out, "缺少 query 参数");
        return;
    }
    if (stop_requested()) { strcpy(out, "已停止"); return; }

    enc[0] = 0;
    for (i = 0; query[i] && strlen(enc) < sizeof(enc) - 4; i++) {
        unsigned char c = (unsigned char)query[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            size_t n = strlen(enc);
            enc[n] = (char)c;
            enc[n + 1] = 0;
        } else {
            sprintf(enc + strlen(enc), "%%%02X", c);
        }
    }
    snprintf(url, sizeof(url), "https://www.bing.com/search?q=%s&setlang=zh-cn", enc);
    if (!http_get_text(url, &html, &len)) {
        snprintf(out, outsz, "搜索请求失败（网络或 TLS 问题）");
        return;
    }
    for (i = 0; i < len && j < outsz - 1; i++) {
        if (html[i] == '<') { in_tag = 1; continue; }
        if (html[i] == '>') { in_tag = 0; continue; }
        if (in_tag) continue;
        if (html[i] == '\n' || html[i] == '\r') continue;
        if ((unsigned char)html[i] < 0x20) continue;
        out[j++] = html[i];
    }
    out[j] = 0;
    free(html);
}

static int save_screen_bmp(const char *file)
{
    int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
    int stride = ((w * 3 + 3) / 4) * 4;
    HDC dc = GetDC(NULL), mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, w, h);
    BITMAPINFO bi;
    BITMAPFILEHEADER fh;
    BYTE *bits;
    FILE *f;
    int ok = 0;

    if (!bmp) { DeleteDC(mem); ReleaseDC(NULL, dc); return 0; }
    SelectObject(mem, bmp);
    BitBlt(mem, 0, 0, w, h, dc, 0, 0, SRCCOPY);
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 24;
    bi.bmiHeader.biCompression = BI_RGB;
    bits = (BYTE *)malloc((size_t)stride * h);
    if (!bits) goto done;
    if (!GetDIBits(mem, bmp, 0, h, bits, &bi, DIB_RGB_COLORS)) goto done;

    ZeroMemory(&fh, sizeof(fh));
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    fh.bfSize = fh.bfOffBits + (DWORD)stride * h;
    f = fopen(file, "wb");
    if (f) {
        fwrite(&fh, sizeof(fh), 1, f);
        fwrite(&bi.bmiHeader, sizeof(BITMAPINFOHEADER), 1, f);
        fwrite(bits, 1, (size_t)stride * h, f);
        fclose(f);
        ok = 1;
    }
done:
    if (bits) free(bits);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(NULL, dc);
    return ok;
}

static void tool_computer(const char *args, char *out, size_t outsz)
{
    char action[64], file[MAX_PATH];
    int x, y;
    BOOL was_visible = IsWindowVisible(g_hwnd);

    if (!json_find_string(args, "action", action, sizeof(action))) {
        strcpy(out, "缺少 action 参数");
        return;
    }
    if (stop_requested()) { strcpy(out, "已停止"); return; }

    if (strcmp(action, "screenshot") == 0) {
        if (was_visible) ShowWindow(g_hwnd, SW_HIDE);
        Sleep(150);
        if (stop_requested()) {
            if (was_visible) ShowWindow(g_hwnd, SW_SHOW);
            strcpy(out, "已停止");
            return;
        }
        snprintf(file, sizeof(file), "%s\\screen.bmp", g_sandbox);
        if (save_screen_bmp(file)) snprintf(out, outsz, "截图已保存：%s", file);
        else snprintf(out, outsz, "截图失败");
        if (was_visible) ShowWindow(g_hwnd, SW_SHOW);
    } else if (strcmp(action, "click") == 0) {
        char xs[64], ys[64];
        if (!json_find_string(args, "x", xs, sizeof(xs))) xs[0] = 0;
        if (!json_find_string(args, "y", ys, sizeof(ys))) ys[0] = 0;
        x = atoi(xs);
        y = atoi(ys);
        if (was_visible) ShowWindow(g_hwnd, SW_HIDE);
        Sleep(150);
        if (!stop_requested()) {
            SetCursorPos(x, y);
            mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
            Sleep(50);
            mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
        }
        if (was_visible) ShowWindow(g_hwnd, SW_SHOW);
        snprintf(out, outsz, stop_requested() ? "已停止" : "已点击 (%d,%d)", x, y);
    } else {
        snprintf(out, outsz, "未知的电脑操作：%s", action);
    }
}

static void dispatch_tool(const char *name, const char *args, char *out, size_t outsz)
{
    out[0] = 0;
    if (strcmp(name, "file") == 0) tool_file(args, out, outsz);
    else if (strcmp(name, "cmd") == 0) tool_cmd(args, out, outsz);
    else if (strcmp(name, "search") == 0) tool_search(args, out, outsz);
    else if (strcmp(name, "computer") == 0) tool_computer(args, out, outsz);
    else snprintf(out, outsz, "未知工具：%s", name);
}

static const char *tools_json(void)
{
    return
    "["
    "{\"type\":\"function\",\"function\":{\"name\":\"file\","
    "\"description\":\"在工作目录内创建、读取或删除文件\","
    "\"parameters\":{\"type\":\"object\",\"properties\":{"
    "\"action\":{\"type\":\"string\",\"enum\":[\"write\",\"read\",\"delete\"]},"
    "\"path\":{\"type\":\"string\"},\"content\":{\"type\":\"string\"}},"
    "\"required\":[\"action\",\"path\"]}}},"
    "{\"type\":\"function\",\"function\":{\"name\":\"cmd\","
    "\"description\":\"执行 CMD 命令并返回输出\","
    "\"parameters\":{\"type\":\"object\",\"properties\":{"
    "\"command\":{\"type\":\"string\"}},\"required\":[\"command\"]}}},"
    "{\"type\":\"function\",\"function\":{\"name\":\"search\","
    "\"description\":\"搜索网页并返回文本摘要\","
    "\"parameters\":{\"type\":\"object\",\"properties\":{"
    "\"query\":{\"type\":\"string\"}},\"required\":[\"query\"]}}},"
    "{\"type\":\"function\",\"function\":{\"name\":\"computer\","
    "\"description\":\"截图或点击屏幕；操作时窗口会自动隐藏\","
    "\"parameters\":{\"type\":\"object\",\"properties\":{"
    "\"action\":{\"type\":\"string\",\"enum\":[\"screenshot\",\"click\"]},"
    "\"x\":{\"type\":\"integer\"},\"y\":{\"type\":\"integer\"}},"
    "\"required\":[\"action\"]}}}"
    "]";
}

/* ------------------------------------------------------------------ */
/* Message buffer (JSON array of chat messages, stored without brackets) */
/* ------------------------------------------------------------------ */

typedef struct {
    char *buf;
    size_t len, cap;
} MsgBuf;

static int mb_init(MsgBuf *m, size_t cap)
{
    m->buf = (char *)malloc(cap);
    if (!m->buf) return 0;
    m->buf[0] = 0;
    m->len = 0;
    m->cap = cap;
    return 1;
}

static int mb_append(MsgBuf *m, const char *s)
{
    size_t n = strlen(s);
    if (m->len + n + 2 >= m->cap) {
        size_t nc = m->cap * 2;
        char *nb;
        while (m->len + n + 2 >= nc) nc *= 2;
        nb = (char *)realloc(m->buf, nc);
        if (!nb) return 0;
        m->buf = nb;
        m->cap = nc;
    }
    if (m->len) m->buf[m->len++] = ',';
    memcpy(m->buf + m->len, s, n);
    m->len += n;
    m->buf[m->len] = 0;
    return 1;
}

/* ------------------------------------------------------------------ */
/* Agent loop                                                          */
/* ------------------------------------------------------------------ */

static DWORD WINAPI agent_thread(LPVOID param)
{
    MsgBuf msgs;
    char esc[32768];
    char endpoint[1024];
    char *resp = NULL;
    int len = 0, round, status = 0;

    (void)param;

    if (!mb_init(&msgs, 65536)) { log_line("内存不足"); return 0; }

    json_escape(g_task, esc, sizeof(esc));
    mb_append(&msgs, "{\"role\":\"system\",\"content\":\"你是桌面 AI Agent。"
                    "使用工具完成任务，output 用简体中文。\"}");
    {
        char user[32768];
        snprintf(user, sizeof(user), "{\"role\":\"user\",\"content\":\"%s\"}", esc);
        mb_append(&msgs, user);
    }

    build_endpoint(g_cfg.url, endpoint, sizeof(endpoint));

    for (round = 0; round < 8; round++) {
        char body[131072];
        char modelesc[512];
        const char *rend, *choices, *carr_end, *p, *choice = NULL;
        const char *msgobj = NULL, *msgend = NULL;
        char content[16384];
        const char *tc = NULL, *tcend = NULL;

        if (stop_requested()) { log_line("任务已强制停止"); break; }

        json_escape(g_cfg.model, modelesc, sizeof(modelesc));
        snprintf(body, sizeof(body),
                 "{\"model\":\"%s\",\"messages\":[%s],\"tools\":%s,"
                 "\"tool_choice\":\"auto\",\"stream\":false}",
                 modelesc, msgs.buf, tools_json());

        if (!http_post_json(endpoint, g_cfg.key, body, &resp, &len, &status)) {
            log_line("API 请求失败（无法连接或 TLS 握手失败），请检查 URL / 网络 / TLS1.2");
            break;
        }
        if (status != 200) {
            log_line("API 返回 HTTP %d", status);
            log_line("返回体：%.400s", resp ? resp : "");
            break;
        }
        log_line("第 %d 轮：API 返回 %d 字节", round + 1, len);

        rend = resp + strlen(resp);
        choices = obj_member(resp, rend, "choices");
        if (!choices || choices >= rend || *choices != '[') {
            log_line("响应里没有 choices 字段，返回体：%.400s", resp);
            break;
        }
        carr_end = json_skip_value(choices, rend);
        p = json_skip_ws(choices + 1, carr_end);
        if (p < carr_end && *p == '{') choice = p;
        if (!choice) { log_line("choices 为空"); break; }

        if (!obj_get_obj(choice, carr_end, "message", &msgobj, &msgend)) {
            log_line("响应里没有 message 字段");
            break;
        }

        content[0] = 0;
        obj_get_string(msgobj, msgend, "content", content, sizeof(content));

        /* Append the assistant message verbatim so the API sees a valid history. */
        {
            size_t mlen = (size_t)(msgend - msgobj);
            char *raw = (char *)malloc(mlen + 1);
            if (!raw) break;
            memcpy(raw, msgobj, mlen);
            raw[mlen] = 0;
            mb_append(&msgs, raw);
            free(raw);
        }

        if (content[0]) log_line("AI：%s", content);

        if (!obj_get_obj(msgobj, msgend, "tool_calls", &tc, &tcend)) {
            free(resp);
            resp = NULL;
            break; /* no tool call -> finished */
        }

        /* Walk every tool call in the array. */
        p = json_skip_ws(tc + 1, tcend);
        while (p < tcend && *p == '{') {
            const char *objend = json_skip_value(p, tcend);
            const char *fobj = NULL, *fend = NULL;
            char id[128], name[128], argstr[16384], args[16384];
            char result[8192], toolmsg[65536];
            char rescesc[32768];

            id[0] = name[0] = argstr[0] = 0;
            obj_get_string(p, objend, "id", id, sizeof(id));
            if (obj_get_obj(p, objend, "function", &fobj, &fend)) {
                obj_get_string(fobj, fend, "name", name, sizeof(name));
                /* "arguments" is a JSON-encoded string; obj_get_string already
                 * undoes one level of escaping, so no second unescape here. */
                obj_get_string(fobj, fend, "arguments", argstr, sizeof(argstr));
            }
            strncpy(args, argstr, sizeof(args) - 1);
            args[sizeof(args) - 1] = 0;

            log_line("调用工具：%s %s", name, id);
            dispatch_tool(name, args, result, sizeof(result));
            log_line("工具结果：%s", result);

            json_escape(result, rescesc, sizeof(rescesc));
            snprintf(toolmsg, sizeof(toolmsg),
                     "{\"role\":\"tool\",\"tool_call_id\":\"%s\",\"content\":\"%s\"}",
                     id, rescesc);
            mb_append(&msgs, toolmsg);

            p = json_skip_ws(objend, tcend);
            if (p < tcend && *p == ',') p = json_skip_ws(p + 1, tcend);
        }

        free(resp);
        resp = NULL;
    }

    if (resp) free(resp);
    free(msgs.buf);
    log_line("任务结束");
    PostMessageA(g_hwnd, WM_APP_DONE, 0, 0);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Connectivity self-test (runs off the UI thread).                    */
/* ------------------------------------------------------------------ */

static DWORD WINAPI test_thread(LPVOID param)
{
    char endpoint[1024], modelesc[512], body[4096];
    char *resp = NULL;
    int len = 0, status = 0;

    (void)param;

    build_endpoint(g_cfg.url, endpoint, sizeof(endpoint));
    log_line("测试目标：%s", endpoint);
    log_line("模型名：%s", g_cfg.model);

    json_escape(g_cfg.model, modelesc, sizeof(modelesc));
    snprintf(body, sizeof(body),
             "{\"model\":\"%s\",\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],"
             "\"stream\":false}",
             modelesc);

    if (!http_post_json(endpoint, g_cfg.key, body, &resp, &len, &status)) {
        DWORD e = http_last_error();
        log_line("连接失败：%s 失败，错误码 %u —— %s",
                 http_last_stage(), (unsigned)e, http_error_hint(e));
        PostMessageA(g_hwnd, WM_APP_DONE, 0, 0);
        return 0;
    }
    log_line("HTTP 状态码：%d（响应 %d 字节）", status, len);
    if (status != 200) {
        log_line("错误返回体：%.500s", resp ? resp : "(空)");
    } else {
        const char *rend = resp + strlen(resp);
        const char *choices = obj_member(resp, rend, "choices");
        const char *carr_end, *p, *choice = NULL, *msgobj = NULL, *msgend = NULL;
        char content[4096];
        carr_end = choices ? json_skip_value(choices, rend) : rend;
        p = choices ? json_skip_ws(choices + 1, carr_end) : rend;
        if (p < carr_end && *p == '{') choice = p;
        if (choice && obj_get_obj(choice, carr_end, "message", &msgobj, &msgend)) {
            obj_get_string(msgobj, msgend, "content", content, sizeof(content));
            log_line("模型回复：%s", content);
        } else {
            log_line("返回体：%.500s", resp);
        }
    }
    if (resp) free(resp);
    log_line("测试结束");
    PostMessageA(g_hwnd, WM_APP_DONE, 0, 0);
    return 0;
}

/* ------------------------------------------------------------------ */
/* UI                                                                  */
/* ------------------------------------------------------------------ */

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_APP_LOG: {
        char *s = (char *)lp;
        wchar_t *w = utf8_to_w(s ? s : "");
        int n = (int)SendMessageW(hLog, LB_GETCOUNT, 0, 0);
        if (n > 300) SendMessageW(hLog, LB_DELETESTRING, 0, 0);
        if (w) SendMessageW(hLog, LB_ADDSTRING, 0, (LPARAM)w);
        SendMessageW(hLog, LB_SETCURSEL,
                     (WPARAM)SendMessageW(hLog, LB_GETCOUNT, 0, 0) - 1, 0);
        if (w) free(w);
        free(s);
        return 0;
    }
    case WM_APP_DONE:
        EnableWindow(hSend, TRUE);
        EnableWindow(hTest, TRUE);
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == IDC_SAVE) {
            GetWindowTextA(hUrl, g_cfg.url, sizeof(g_cfg.url));
            GetWindowTextA(hKey, g_cfg.key, sizeof(g_cfg.key));
            GetWindowTextA(hModel, g_cfg.model, sizeof(g_cfg.model));
            cfg_save();
        } else if (LOWORD(wp) == IDC_TEST) {
            GetWindowTextA(hUrl, g_cfg.url, sizeof(g_cfg.url));
            GetWindowTextA(hKey, g_cfg.key, sizeof(g_cfg.key));
            GetWindowTextA(hModel, g_cfg.model, sizeof(g_cfg.model));
            if (!g_cfg.url[0] || !g_cfg.key[0] || !g_cfg.model[0]) {
                log_line("请先填写 URL、API Key 和模型名");
                break;
            }
            EnableWindow(hTest, FALSE);
            log_line("开始测试连接……");
            CloseHandle(CreateThread(NULL, 0, test_thread, NULL, 0, NULL));
        } else if (LOWORD(wp) == IDC_SEND) {
            wchar_t wt[8192];
            char *task;
            GetWindowTextW(hTask, wt, (int)(sizeof(wt) / sizeof(wt[0])));
            task = utf16_to_utf8(wt);
            if (!task) task = dup_str("");
            strncpy(g_task, task, sizeof(g_task) - 1);
            g_task[sizeof(g_task) - 1] = 0;
            free(task);

            if (!g_task[0]) { log_line("请先输入任务"); break; }
            if (!g_cfg.url[0] || !g_cfg.key[0] || !g_cfg.model[0]) {
                log_line("请先在设置区填写 URL、API Key 和模型名并保存");
                break;
            }
            ResetEvent(g_stop_event);
            EnableWindow(hSend, FALSE);
            log_line("任务开始：%s", g_task);
            CloseHandle(CreateThread(NULL, 0, agent_thread, NULL, 0, NULL));
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

static HWND add_edit(HWND parent, int id, int x, int y, int w, int h, BOOL password)
{
    DWORD style = WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL;
    if (password) style |= ES_PASSWORD;
    return CreateWindowExW(0, L"EDIT", L"", style, x, y, w, h, parent,
                           (HMENU)(intptr_t)id, NULL, NULL);
}

static HWND add_button(HWND parent, int id, const char *text, int x, int y, int w, int h)
{
    return CreateWindowExW(0, L"BUTTON", W(text), WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                           x, y, w, h, parent, (HMENU)(intptr_t)id, NULL, NULL);
}

static HWND add_label(HWND parent, const char *text, int x, int y, int w, int h)
{
    return CreateWindowExW(0, L"STATIC", W(text), WS_CHILD | WS_VISIBLE,
                           x, y, w, h, parent, NULL, NULL, NULL);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR cmd, int show)
{
    WNDCLASSEXW wc;
    MSG msg;
    char exe[MAX_PATH], *slash;
    const char *title = "Agent7 - Win7 单文件 AI Agent";

    (void)hPrev; (void)cmd; (void)show;

    g_stop_event = CreateEventA(NULL, TRUE, FALSE, "Agent7StopEvent");
    if (g_stop_event && GetLastError() == ERROR_ALREADY_EXISTS) {
        HANDLE h = OpenEventA(EVENT_MODIFY_STATE, FALSE, "Agent7StopEvent");
        if (h) { SetEvent(h); CloseHandle(h); }
        MessageBoxW(NULL, W("已向正在运行的 Agent 发送停止信号。"), W(title), MB_OK);
        return 0;
    }
    if (!g_stop_event) {
        MessageBoxW(NULL, W("无法创建停止事件。"), W(title), MB_OK);
        return 0;
    }

    GetModuleFileNameA(NULL, exe, MAX_PATH);
    slash = strrchr(exe, '\\');
    if (slash) *slash = 0;
    snprintf(g_sandbox, sizeof(g_sandbox), "%s\\workspace", exe);
    CreateDirectoryA(g_sandbox, NULL);

    cfg_load();

    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"Agent7Window";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassExW(&wc);

    g_hwnd = CreateWindowExW(0, L"Agent7Window", W(title),
                             WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                             100, 80, 700, 600, NULL, NULL, hInst, NULL);

    add_label(g_hwnd, "API URL:", 12, 18, 70, 18);
    hUrl = add_edit(g_hwnd, IDC_URL, 88, 16, 570, 20, FALSE);
    add_label(g_hwnd, "API Key:", 12, 44, 70, 18);
    hKey = add_edit(g_hwnd, IDC_KEY, 88, 42, 570, 20, TRUE);
    add_label(g_hwnd, "模型:", 12, 70, 70, 18);
    hModel = add_edit(g_hwnd, IDC_MODEL, 88, 68, 380, 20, FALSE);
    add_button(g_hwnd, IDC_SAVE, "保存设置", 480, 67, 90, 22);
    hTest = add_button(g_hwnd, IDC_TEST, "测试连接", 578, 67, 90, 22);
    add_label(g_hwnd, "再次双击 exe 可强制停止屏幕操作", 300, 95, 300, 20);

    add_label(g_hwnd, "任务:", 12, 125, 50, 18);
    hTask = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER |
                            ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
                            12, 146, 646, 80, g_hwnd, (HMENU)(intptr_t)IDC_TASK,
                            hInst, NULL);
    hSend = add_button(g_hwnd, IDC_SEND, "委派给 AI", 12, 236, 100, 26);
    hLog = CreateWindowExW(0, L"LISTBOX", NULL, WS_CHILD | WS_VISIBLE | WS_BORDER |
                           WS_VSCROLL | LBS_NOINTEGRALHEIGHT | LBS_NOTIFY,
                           12, 274, 646, 280, g_hwnd, (HMENU)(intptr_t)IDC_LOG,
                           hInst, NULL);

    SetWindowTextA(hUrl, g_cfg.url);
    SetWindowTextA(hKey, g_cfg.key);
    SetWindowTextA(hModel, g_cfg.model);

    log_line("工作目录：%s", g_sandbox);
    log_line("提示：设置填好后点保存；再次双击 exe 可强制停止屏幕操作任务。");

    while (GetMessageW(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CloseHandle(g_stop_event);
    return (int)msg.wParam;
}
