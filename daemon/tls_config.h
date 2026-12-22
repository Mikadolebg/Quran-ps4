/* Mbed TLS for the connections to the recitations' servers and the
   repositories (daemon/conn.c): a TLS 1.2 and 1.3 client that checks the
   server's certificate chain against Mozilla's roots and the server's
   name. The cryptography is configured in tls_crypto_config.h. */
#ifndef QURAN_TLS_CONFIG_H
#define QURAN_TLS_CONFIG_H

#define MBEDTLS_SSL_TLS_C
#define MBEDTLS_SSL_CLI_C
#define MBEDTLS_SSL_PROTO_TLS1_2
#define MBEDTLS_SSL_PROTO_TLS1_3
#define MBEDTLS_SSL_TLS1_3_COMPATIBILITY_MODE
#define MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_EPHEMERAL_ENABLED
#define MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA_ENABLED
#define MBEDTLS_KEY_EXCHANGE_ECDHE_RSA_ENABLED
#define MBEDTLS_SSL_EXTENDED_MASTER_SECRET
#define MBEDTLS_SSL_SERVER_NAME_INDICATION
/* Required by TLS 1.3 (mbedtls_check_config.h). */
#define MBEDTLS_SSL_KEEP_PEER_CERTIFICATE

#define MBEDTLS_X509_USE_C
#define MBEDTLS_X509_CRT_PARSE_C
/* RSA-PSS: what a server with an RSA certificate signs with in TLS 1.3. */
#define MBEDTLS_X509_RSASSA_PSS_SUPPORT

/* Servers send records of the full size; requests are a few hundred
   bytes. */
#define MBEDTLS_SSL_IN_CONTENT_LEN  16384
#define MBEDTLS_SSL_OUT_CONTENT_LEN 4096

#endif
