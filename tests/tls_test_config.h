/* The service's Mbed TLS configuration, plus the TLS server of the host
   tests (tests/tls_server.c), which makes its own certificate. */
#ifndef QURAN_TLS_TEST_CONFIG_H
#define QURAN_TLS_TEST_CONFIG_H

#include "tls_config.h"

#define MBEDTLS_SSL_SRV_C
#define MBEDTLS_X509_CREATE_C
#define MBEDTLS_X509_CRT_WRITE_C

#endif
