/*
 * zalloc_esp.c -- zlib allocator backed by ESP32 PSRAM
 *
 * zlib allocates its deflate/inflate working state through zcalloc().  On the
 * ESP32 the internal RAM is scarce while PSRAM is plentiful, so route those
 * buffers to PSRAM and fall back to the normal heap when PSRAM is exhausted or
 * unavailable.  zcfree() can release either kind of allocation.
 *
 * zutil.c is compiled with -DMY_ZCALLOC so it does not emit its own default
 * zcalloc()/zcfree(); the prototypes come from zutil.h.
 */

#include <stdlib.h>

#include "zutil.h"
#include "esp_heap_caps.h"

voidpf ZLIB_INTERNAL zcalloc(voidpf opaque, unsigned items, unsigned size)
  {
  (void)opaque;
  size_t bytes = (size_t)items * (size_t)size;
  void *p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
  if (p == NULL)
    p = malloc(bytes);
  return (voidpf)p;
  }

void ZLIB_INTERNAL zcfree(voidpf opaque, voidpf ptr)
  {
  (void)opaque;
  free(ptr);
  }
