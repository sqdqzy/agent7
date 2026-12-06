/* Standalone check of the JSON scanner used by agent7.c.
 * Compiled and run on the host to make sure the parsing is correct
 * before shipping the exe into the Win7 VM. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

typedef unsigned short wchar_t_dummy;

#define AGENT7_TEST_ONLY 1

/* --- copies of the parsing helpers from agent7.c --- */
static const char *json_skip_ws(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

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

static void utf8_put(char *out, size_t outsz, size_t *j, unsigned int cp)
{
    if (cp < 0x80) { if (*j + 1 < outsz) out[(*j)++] = (char)cp; }
    else if (cp < 0x800) {
        if (*j + 2 < outsz) { out[(*j)++] = (char)(0xC0 | (cp >> 6)); out[(*j)++] = (char)(0x80 | (cp & 0x3F)); }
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
    int i; unsigned int v = 0;
    for (i = 0; i < 4; i++) {
        char c = p[i]; v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
        else return 0;
    }
    *out = v; return 1;
}

static void json_unescape(const char *in, char *out, size_t outsz)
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
                    in += 4;
                    if (cp >= 0xD800 && cp <= 0xDBFF && in[1] == '\\' && in[2] == 'u') {
                        unsigned int lo = 0;
                        if (hex4(in + 3, &lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            in += 6;
                        }
                    }
                    utf8_put(out, outsz, &j, cp);
                } else {
                    out[j++] = *in;
                }
            } else {
                out[j++] = *in;
            }
            in++;
        } else {
            out[j++] = *in++;
        }
    }
    out[j] = 0;
}

static void json_raw_string(const char *v, const char *end, char *out, size_t outsz)
{
    size_t j = 0; const char *p = v;
    if (!p || p >= end || *p != '"') { if (outsz) out[0] = 0; return; }
    p++;
    while (p < end && *p != '"' && j + 1 < outsz) {
        if (*p == '\\' && p + 1 < end) { out[j++] = *p++; out[j++] = *p++; continue; }
        out[j++] = *p++;
    }
    out[j] = 0;
}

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

static int obj_get_obj(const char *obj, const char *end, const char *key,
                       const char **ostart, const char **oend)
{
    const char *v = obj_member(obj, end, key);
    if (!v) return 0;
    *ostart = v;
    *oend = json_skip_value(v, end);
    return 1;
}

/* --- test cases --- */
static int fails = 0;

static void check(const char *name, const char *got, const char *want)
{
    if (strcmp(got, want) == 0) {
        printf("  PASS  %s\n", name);
    } else {
        printf("  FAIL  %s\n        got : %s\n        want: %s\n", name, got, want);
        fails++;
    }
}

int main(void)
{
    const char *resp;
    const char *rend, *choices, *carr_end, *p, *choice, *msgobj, *msgend;
    char content[4096];
    char id[128], name[128], argstr[4096];
    const char *tc, *tcend, *fobj, *fend;

    printf("== 1. plain text reply ==\n");
    resp = "{\"id\":\"chatcmpl-1\",\"choices\":[{\"index\":0,\"message\":"
           "{\"role\":\"assistant\",\"content\":\"\\u4f60\\u597d\\uff0c\\u6211\\u662f\\u52a9\\u624b\"},"
           "\"finish_reason\":\"stop\"}]}";
    rend = resp + strlen(resp);
    choices = obj_member(resp, rend, "choices");
    carr_end = json_skip_value(choices, rend);
    p = json_skip_ws(choices + 1, carr_end);
    choice = (p < carr_end && *p == '{') ? p : NULL;
    obj_get_obj(choice, carr_end, "message", &msgobj, &msgend);
    obj_get_string(msgobj, msgend, "content", content, sizeof(content));
    check("unicode escapes decoded", content, "\xe4\xbd\xa0\xe5\xa5\xbd\xef\xbc\x8c\xe6\x88\x91\xe6\x98\xaf\xe5\x8a\xa9\xe6\x89\x8b");

    printf("== 2. tool_calls reply ==\n");
    resp = "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":null,"
           "\"tool_calls\":[{\"id\":\"call_abc\",\"type\":\"function\","
           "\"function\":{\"name\":\"cmd\",\"arguments\":\"{\\\"command\\\":\\\"dir C:\\\\\\\\\\\"}\"}}]}}]}";
    rend = resp + strlen(resp);
    choices = obj_member(resp, rend, "choices");
    carr_end = json_skip_value(choices, rend);
    p = json_skip_ws(choices + 1, carr_end);
    choice = (p < carr_end && *p == '{') ? p : NULL;
    obj_get_obj(choice, carr_end, "message", &msgobj, &msgend);
    printf("  (content is null -> obj_get_string returns %d, expected 0)\n",
           obj_get_string(msgobj, msgend, "content", content, sizeof(content)));
    obj_get_obj(msgobj, msgend, "tool_calls", &tc, &tcend);
    p = json_skip_ws(tc + 1, tcend);
    obj_get_string(p, tcend, "id", id, sizeof(id));
    check("tool id", id, "call_abc");
    obj_get_obj(p, tcend, "function", &fobj, &fend);
    obj_get_string(fobj, fend, "name", name, sizeof(name));
    check("tool name", name, "cmd");
    obj_get_string(fobj, fend, "arguments", argstr, sizeof(argstr));
    check("tool arguments single-unescaped", argstr, "{\"command\":\"dir C:\\\\\"}");

    printf("== 3. nested braces inside a string ==\n");
    resp = "{\"a\":{\"b\":\"{\\\"x\\\":1}\"},\"choices\":[{\"message\":{\"content\":\"ok\"}}]}";
    rend = resp + strlen(resp);
    choices = obj_member(resp, rend, "choices");
    check("choices found past nested braces", choices && *choices == '[' ? "yes" : "no", "yes");

    printf("== 4. UTF-8 pass-through (model name with backslash) ==\n");
    {
        char esc[512];
        const char *m = "nvidia\\nemotron-3.5";
        size_t j = 0;
        while (*m && j + 6 < sizeof(esc)) {
            unsigned char c = (unsigned char)*m++;
            if (c == '\\') { esc[j++] = '\\'; esc[j++] = '\\'; }
            else esc[j++] = (char)c;
        }
        esc[j] = 0;
        check("model escaped for JSON", esc, "nvidia\\\\nemotron-3.5");
    }

    printf("\n%s\n", fails == 0 ? "ALL TESTS PASSED" : "SOME TESTS FAILED");
    return fails;
}
