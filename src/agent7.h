#ifndef AGENT7_H
#define AGENT7_H

#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <windows.h>
#include <stddef.h>

typedef struct {
    char url[512];
    char key[512];
    char model[128];
} Config;

extern Config g_cfg;
extern HWND g_hwnd;
extern HANDLE g_stop_event;
extern char g_sandbox[MAX_PATH];

void log_line(const char *fmt, ...);
void cfg_load(void);
void cfg_save(void);

int http_post_json(const char *url, const char *key, const char *body,
                   char **out, int *out_len, int *status);
int http_get_text(const char *url, char **out, int *out_len);
DWORD http_last_error(void);
const char *http_last_stage(void);
const char *http_error_hint(DWORD err);

char *dup_str(const char *s);
void json_escape(const char *in, char *out, size_t outsz);
void json_unescape(const char *in, char *out, size_t outsz);
int json_find_string(const char *json, const char *key, char *out, size_t outsz);

#endif
