set(srcs)
set(include_dirs)

if (CONFIG_OVMS_SC_GPL_WOLF)
  # misc.c (inline helpers) and ossh.c (OpenSSH key format decoding) became
  # mandatory parts of libwolfssh in 1.5; keep keygen.c for the RSA host key.
  list(APPEND srcs "wolfssh/src/internal.c" "wolfssh/src/io.c" "wolfssh/src/keygen.c" "wolfssh/src/log.c" "wolfssh/src/misc.c" "wolfssh/src/ossh.c" "wolfssh/src/port.c" "wolfssh/src/ssh.c")
  list(APPEND include_dirs "wolfssh")
endif ()

# requirements can't depend on config
idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS ${include_dirs}
                       PRIV_REQUIRES "freertos" "wolfssl"
                       # WHOLE_ARCHIVE
                       )

if (CONFIG_OVMS_SC_GPL_WOLF)
  component_compile_definitions(WOLFSSL_USER_SETTINGS)
  component_compile_options("-Wno-maybe-uninitialized")
  # The vendored wolfSSL settings.h carries an advisory #warning ("Contact
  # wolfSSL support ...") and wolfSSH's own misc.c notes it is redundant when
  # inline is enabled (it became a mandatory part of the library in 1.5, so
  # it must stay compiled). Both are third-party notices, not our bugs.
  component_compile_options("-Wno-cpp")
endif ()
