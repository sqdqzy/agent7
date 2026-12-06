/* Minimal mbedTLS client, step-by-step return codes, to isolate the failure. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "mbedtls/ssl.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/error.h"

extern const char agent7_ca_pem[];

static void show(const char *what, int ret)
{
    char buf[192];
    mbedtls_strerror(ret, buf, sizeof(buf));
    printf("%-22s ret=%-8d %s\n", what, ret, buf);
}

int main(void)
{
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_x509_crt cacert;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctr;
    mbedtls_net_context net;
    const char *host = "integrate.api.nvidia.com";
    int ret;

    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_config_init(&conf);
    mbedtls_x509_crt_init(&cacert);
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&ctr);
    mbedtls_net_init(&net);

    ret = mbedtls_ctr_drbg_seed(&ctr, mbedtls_entropy_func, &entropy,
                                (const unsigned char *)"agent7", 6);
    show("ctr_drbg_seed", ret);

    ret = mbedtls_x509_crt_parse(&cacert, (const unsigned char *)agent7_ca_pem,
                                 strlen(agent7_ca_pem) + 1);
    show("x509_crt_parse", ret);
    printf("   parsed certs = %d\n", cacert.version);

    ret = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT,
                                      MBEDTLS_SSL_TRANSPORT_STREAM,
                                      MBEDTLS_SSL_PRESET_DEFAULT);
    show("ssl_config_defaults", ret);

    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &ctr);
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&conf, &cacert, NULL);

    ret = mbedtls_net_connect(&net, host, "443", MBEDTLS_NET_PROTO_TCP);
    show("net_connect", ret);
    if (ret != 0) return 1;

    ret = mbedtls_ssl_setup(&ssl, &conf);
    show("ssl_setup", ret);
    if (ret != 0) return 1;

    mbedtls_ssl_set_hostname(&ssl, host);

    ret = mbedtls_ssl_handshake(&ssl);
    show("ssl_handshake", ret);
    if (ret != 0) {
        printf("verify_result=0x%08x\n", (unsigned)mbedtls_ssl_get_verify_result(&ssl));
        return 1;
    }
    printf("negotiated: %s / %s\n", mbedtls_ssl_get_version(&ssl),
           mbedtls_ssl_get_ciphersuite(&ssl));
    mbedtls_net_free(&net);
    mbedtls_ssl_free(&ssl);
    return 0;
}
