/*
  zip_esp_compat.c -- ESP-IDF compatibility shims for libzip

  ESP-IDF's newlib/VFS does not provide fchmod(). libzip 1.12.1 calls
  fchmod() unconditionally in zip_source_file_stdio_named.c to copy
  permissions onto a committed output file; on ESP32 the VFS does not
  model permission bits, so this is a harmless no-op that reports
  success.
*/

#include <sys/stat.h>
#include <sys/types.h>

int fchmod(int fd, mode_t mode) {
    (void)fd;
    (void)mode;
    return 0;
}
