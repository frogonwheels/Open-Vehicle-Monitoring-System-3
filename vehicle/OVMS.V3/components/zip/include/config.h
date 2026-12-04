#ifndef HAD_CONFIG_H
#define HAD_CONFIG_H
#ifndef _HAD_ZIPCONF_H
#include "zipconf.h"
#endif

/* BEGIN DEFINES */
/* Hand-tuned for ESP-IDF (Xtensa ESP32, newlib). libzip 1.12.1. */

/* OVMS-local crypto backend (components/zip/src/zip_crypto_mbedtls.c). */
#define HAVE_CRYPTO
#define HAVE_MBEDTLS
#define HAVE_SECURE_RANDOM

/* Keep OVMS patches as config, not source changes. */
#define ZIP_ALLOCATE_BUFFER

#define HAVE_FILENO
#define HAVE_FSEEKO
#define HAVE_FTELLO
#define HAVE_MKSTEMP
#define HAVE_SNPRINTF
#define HAVE_STRCASECMP
#define HAVE_STRDUP
#define HAVE_STRTOLL
#define HAVE_STRTOULL
#define HAVE_STDBOOL_H
#define HAVE_STRINGS_H
#define HAVE_UNISTD_H
#define HAVE_DIRENT_H

#define SIZEOF_OFF_T 4
#define SIZEOF_SIZE_T 4

#define HAVE_SHARED

/* OVMS memory allocation routed to PSRAM-capable heap. */
#include "ovms_malloc.h"
#define malloc ExternalRamMalloc
#define calloc ExternalRamCalloc
#define realloc ExternalRamRealloc

/* NOTE: no HAVE_MEMCPY_S -> libzip's compat.h maps memcpy_s to memcpy.
   no HAVE_ARC4RANDOM -> HAVE_SECURE_RANDOM uses our mbedTLS zip_secure_random.
   no HAVE_LIBBZ2 / HAVE_LIBLZMA / HAVE_LIBZSTD -> deflate only.
   no HAVE_OPENSSL / HAVE_GNUTLS / HAVE_WINDOWS_CRYPTO / HAVE_COMMONCRYPTO.
*/

/* END DEFINES */
#define PACKAGE "libzip"
#define VERSION "1.12.1"

#endif /* HAD_CONFIG_H */
