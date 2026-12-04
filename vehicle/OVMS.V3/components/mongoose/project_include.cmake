# This is the equivalent to `Makefile.projbuild` before CMAKE build system

if (CONFIG_OVMS_SC_GPL_MONGOOSE)

  idf_build_set_property(COMPILE_OPTIONS "-mlongcalls" APPEND)

  # Un-patched upstream Mongoose 7.24 configuration, applied build-wide so
  # every translation unit including mongoose.h sees the same feature set:
  #  - MG_ARCH_ESP32 + MG_ENABLE_FREERTOS: the ESP-IDF environment
  #    (MG_ARCH_FREERTOS is deprecated in upstream 7.17+)
  #  - MG_ENABLE_LWIP: lwIP sockets via the ESP-IDF netif
  #  - MG_ENABLE_CUSTOM_CALLOC: route all Mongoose allocations through
  #    mg_calloc()/mg_free() (see the component's src/mg_custom_alloc.c)
  #    into external RAM
  #  - MG_ENABLE_SSL is an OVMS-side guard macro (upstream dropped it);
  #    the TLS backend itself is selected via MG_TLS
  idf_build_set_property(COMPILE_OPTIONS "-DMG_ARCH=MG_ARCH_ESP32" APPEND)
  idf_build_set_property(COMPILE_OPTIONS "-DMG_ENABLE_FREERTOS=1" APPEND)
  idf_build_set_property(COMPILE_OPTIONS "-DMG_ENABLE_LWIP=1" APPEND)
  idf_build_set_property(COMPILE_OPTIONS "-DMG_ENABLE_IPV6=1" APPEND)
  idf_build_set_property(COMPILE_OPTIONS "-DMG_ENABLE_ASSERT=1" APPEND)
  idf_build_set_property(COMPILE_OPTIONS "-DMG_ENABLE_CUSTOM_CALLOC=1" APPEND)

if (CONFIG_MG_ENABLE_SSL)
  idf_build_set_property(COMPILE_OPTIONS "-DMG_ENABLE_SSL=1" APPEND)
endif ()

if (CONFIG_MG_SSL_IF_MBEDTLS)
  idf_build_set_property(COMPILE_OPTIONS "-DMG_TLS=MG_TLS_MBED" APPEND)
endif ()

if (CONFIG_MG_SSL_IF_WOLFSSL)
  idf_build_set_property(COMPILE_OPTIONS "-DMG_TLS=MG_TLS_OPENSSL" APPEND)
endif ()

endif ()
