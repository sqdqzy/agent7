/* Standalone check of the mbedTLS transport (runs on the host, x86). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

int http_post_json(const char *url, const char *key, const char *body,
                   char **out, int *out_len, int *status);
int http_get_text(const char *url, char **out, int *out_len);
DWORD http_last_error(void);
const char *http_last_stage(void);
const char *http_error_hint(DWORD err);
const char *http_last_error_text(void);

int main(int argc, char **argv)
{
    char *out = NULL, *out2 = NULL;
    int len = 0, len2 = 0, st = 0;
    const char *url = argc > 1 ? argv[1] : "https://integrate.api.nvidia.com/v1/models";

    if (http_post_json(url, "dummy-token", "{\"model\":\"x\"}", &out, &len, &st)) {
        printf("OK  status=%d  bytes=%d\n", st, len);
        printf("body: %.400s\n", out ? out : "");
        free(out);
    } else {
        DWORD e = http_last_error();
        printf("FAIL stage=[%s] err=%d hint=%s\n  detail: %s\n",
               http_last_stage(), (int)e, http_error_hint(e), http_last_error_text());
    }

    if (http_get_text("https://www.baidu.com/", &out2, &len2)) {
        printf("GET baidu OK bytes=%d\n", len2);
        free(out2);
    } else {
        DWORD e = http_last_error();
        printf("GET baidu FAIL stage=[%s] err=%d hint=%s\n  detail: %s\n",
               http_last_stage(), (int)e, http_error_hint(e), http_last_error_text());
    }
    return 0;
}
