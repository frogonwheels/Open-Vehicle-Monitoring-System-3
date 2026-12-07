set(srcs)
set(include_dirs)

if (CONFIG_OVMS_SC_ZIP)
  # ---- zlib (vendored, upstream pristine) ----
  list(APPEND srcs
    "src/zip_archive.cpp"
    "src/zalloc_esp.c"
    "zlib/adler32.c" "zlib/compress.c" "zlib/crc32.c" "zlib/deflate.c"
    "zlib/gzclose.c" "zlib/gzlib.c" "zlib/gzread.c" "zlib/gzwrite.c"
    "zlib/infback.c" "zlib/inffast.c" "zlib/inflate.c" "zlib/inftrees.c"
    "zlib/trees.c" "zlib/uncompr.c" "zlib/zutil.c")

  # ---- libzip 1.12.1 (upstream pristine, source list mirrors lib/CMakeLists.txt) ----
  set(LIBZIP libzip/lib)
  list(APPEND srcs
    "${LIBZIP}/siphash.c"
    "${LIBZIP}/zip_add.c" "${LIBZIP}/zip_add_dir.c" "${LIBZIP}/zip_add_entry.c"
    "${LIBZIP}/zip_algorithm_deflate.c"
    "${LIBZIP}/zip_buffer.c" "${LIBZIP}/zip_close.c"
    "${LIBZIP}/zip_crypto.c" "${LIBZIP}/zip_delete.c" "${LIBZIP}/zip_dir_add.c"
    "${LIBZIP}/zip_dirent.c" "${LIBZIP}/zip_discard.c" "${LIBZIP}/zip_entry.c"
    "${LIBZIP}/zip_error.c" "${LIBZIP}/zip_error_clear.c" "${LIBZIP}/zip_error_get.c"
    "${LIBZIP}/zip_error_get_sys_type.c" "${LIBZIP}/zip_error_strerror.c"
    "${LIBZIP}/zip_error_to_str.c"
    "${LIBZIP}/zip_extra_field.c" "${LIBZIP}/zip_extra_field_api.c"
    "${LIBZIP}/zip_fclose.c" "${LIBZIP}/zip_fdopen.c" "${LIBZIP}/zip_file_add.c"
    "${LIBZIP}/zip_file_error_clear.c" "${LIBZIP}/zip_file_error_get.c"
    "${LIBZIP}/zip_file_get_comment.c" "${LIBZIP}/zip_file_get_external_attributes.c"
    "${LIBZIP}/zip_file_get_offset.c" "${LIBZIP}/zip_file_rename.c"
    "${LIBZIP}/zip_file_replace.c" "${LIBZIP}/zip_file_set_comment.c"
    "${LIBZIP}/zip_file_set_encryption.c" "${LIBZIP}/zip_file_set_external_attributes.c"
    "${LIBZIP}/zip_file_set_mtime.c" "${LIBZIP}/zip_file_strerror.c"
    "${LIBZIP}/zip_fopen.c" "${LIBZIP}/zip_fopen_encrypted.c" "${LIBZIP}/zip_fopen_index.c"
    "${LIBZIP}/zip_fopen_index_encrypted.c" "${LIBZIP}/zip_fread.c"
    "${LIBZIP}/zip_fseek.c" "${LIBZIP}/zip_ftell.c"
    "${LIBZIP}/zip_get_archive_comment.c" "${LIBZIP}/zip_get_archive_flag.c"
    "${LIBZIP}/zip_get_encryption_implementation.c" "${LIBZIP}/zip_get_file_comment.c"
    "${LIBZIP}/zip_get_name.c" "${LIBZIP}/zip_get_num_entries.c" "${LIBZIP}/zip_get_num_files.c"
    "${LIBZIP}/zip_hash.c" "${LIBZIP}/zip_io_util.c" "${LIBZIP}/zip_libzip_version.c"
    "${LIBZIP}/zip_memdup.c" "${LIBZIP}/zip_name_locate.c" "${LIBZIP}/zip_new.c"
    "${LIBZIP}/zip_open.c" "${LIBZIP}/zip_pkware.c" "${LIBZIP}/zip_progress.c"
    "${LIBZIP}/zip_realloc.c" "${LIBZIP}/zip_rename.c" "${LIBZIP}/zip_replace.c"
    "${LIBZIP}/zip_set_archive_comment.c" "${LIBZIP}/zip_set_archive_flag.c"
    "${LIBZIP}/zip_set_default_password.c" "${LIBZIP}/zip_set_file_comment.c"
    "${LIBZIP}/zip_set_file_compression.c" "${LIBZIP}/zip_set_name.c"
    "${LIBZIP}/zip_source_accept_empty.c" "${LIBZIP}/zip_source_at_eof.c"
    "${LIBZIP}/zip_source_begin_write.c" "${LIBZIP}/zip_source_begin_write_cloning.c"
    "${LIBZIP}/zip_source_buffer.c" "${LIBZIP}/zip_source_call.c"
    "${LIBZIP}/zip_source_close.c" "${LIBZIP}/zip_source_commit_write.c"
    "${LIBZIP}/zip_source_compress.c" "${LIBZIP}/zip_source_crc.c"
    "${LIBZIP}/zip_source_error.c" "${LIBZIP}/zip_source_file_common.c"
    "${LIBZIP}/zip_source_file_stdio.c" "${LIBZIP}/zip_source_free.c"
    "${LIBZIP}/zip_source_function.c" "${LIBZIP}/zip_source_get_dostime.c"
    "${LIBZIP}/zip_source_get_file_attributes.c" "${LIBZIP}/zip_source_is_deleted.c"
    "${LIBZIP}/zip_source_layered.c" "${LIBZIP}/zip_source_open.c"
    "${LIBZIP}/zip_source_pass_to_lower_layer.c" "${LIBZIP}/zip_source_pkware_decode.c"
    "${LIBZIP}/zip_source_pkware_encode.c" "${LIBZIP}/zip_source_read.c"
    "${LIBZIP}/zip_source_remove.c" "${LIBZIP}/zip_source_rollback_write.c"
    "${LIBZIP}/zip_source_seek.c" "${LIBZIP}/zip_source_seek_write.c"
    "${LIBZIP}/zip_source_stat.c" "${LIBZIP}/zip_source_supports.c"
    "${LIBZIP}/zip_source_tell.c" "${LIBZIP}/zip_source_tell_write.c"
    "${LIBZIP}/zip_source_window.c" "${LIBZIP}/zip_source_write.c"
    "${LIBZIP}/zip_source_zip.c" "${LIBZIP}/zip_source_zip_new.c"
    "${LIBZIP}/zip_stat.c" "${LIBZIP}/zip_stat_index.c" "${LIBZIP}/zip_stat_init.c"
    "${LIBZIP}/zip_strerror.c" "${LIBZIP}/zip_string.c"
    "${LIBZIP}/zip_unchange.c" "${LIBZIP}/zip_unchange_all.c"
    "${LIBZIP}/zip_unchange_archive.c" "${LIBZIP}/zip_unchange_data.c"
    "${LIBZIP}/zip_utf-8.c"
    "${LIBZIP}/zip_source_file_stdio_named.c" "${LIBZIP}/zip_random_unix.c"
    # OVMS-local mbedTLS crypto backend (upstream dropped mbedTLS in 1.12):
    "${LIBZIP}/zip_winzip_aes.c" "${LIBZIP}/zip_source_winzip_aes_decode.c"
    "${LIBZIP}/zip_source_winzip_aes_encode.c"
    "src/zip_crypto_mbedtls.c" "src/zip_esp_compat.c")

  list(APPEND include_dirs "include" "zlib" "libzip/lib")

  # zlib: use the PSRAM-backed allocator in src/zalloc_esp.c instead of the
  # default zcalloc()/zcfree() emitted by zutil.c
  set_source_files_properties("zlib/zutil.c" PROPERTIES COMPILE_DEFINITIONS "MY_ZCALLOC")

  # libzip generates zip_err_str.c from zip.h + zipint.h (upstream
  # cmake/GenerateZipErrorStrings.cmake); run it against the pristine tree.
  set(ZIP_ERR_STR_C ${CMAKE_CURRENT_BINARY_DIR}/zip_err_str.c)
  set(LIBZIP_SRC_DIR ${CMAKE_CURRENT_LIST_DIR}/libzip)

  # libzip 1.12.1 has no mbedTLS crypto backend and its zip_crypto.h has no
  # mbedTLS branch. Keep the upstream submodule pristine by applying a tiny
  # additive patch from this component at configure time (idempotent).
  find_package(Git QUIET)
  set(LIBZIP_MBEDTLS_PATCH ${CMAKE_CURRENT_LIST_DIR}/patches/zip_crypto_mbedtls.patch)
  if (GIT_FOUND AND EXISTS "${LIBZIP_MBEDTLS_PATCH}")
    execute_process(
      COMMAND ${GIT_EXECUTABLE} -C "${LIBZIP_SRC_DIR}" apply --check "${LIBZIP_MBEDTLS_PATCH}"
      RESULT_VARIABLE _patch_can_apply OUTPUT_QUIET ERROR_QUIET)
    if (_patch_can_apply EQUAL 0)
      execute_process(
        COMMAND ${GIT_EXECUTABLE} -C "${LIBZIP_SRC_DIR}" apply --whitespace=nowarn "${LIBZIP_MBEDTLS_PATCH}"
        RESULT_VARIABLE _patch_applied OUTPUT_QUIET ERROR_QUIET)
      if (NOT _patch_applied EQUAL 0)
        message(FATAL_ERROR "Failed to apply ${LIBZIP_MBEDTLS_PATCH} to libzip")
      endif ()
    else ()
      # tolerate an already-applied tree; reject anything inconsistent.
      execute_process(
        COMMAND ${GIT_EXECUTABLE} -C "${LIBZIP_SRC_DIR}" apply -R --check "${LIBZIP_MBEDTLS_PATCH}"
        RESULT_VARIABLE _patch_already OUTPUT_QUIET ERROR_QUIET)
      if (NOT _patch_already EQUAL 0)
        message(FATAL_ERROR "libzip zip_crypto.h is in an unexpected state; cannot apply ${LIBZIP_MBEDTLS_PATCH}")
      endif ()
    endif ()
  endif ()
  add_custom_command(
    OUTPUT ${ZIP_ERR_STR_C}
    COMMAND "${CMAKE_COMMAND}"
      "-DPROJECT_SOURCE_DIR=${LIBZIP_SRC_DIR}"
      "-DCMAKE_CURRENT_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}"
      "-P" "${LIBZIP_SRC_DIR}/cmake/GenerateZipErrorStrings.cmake"
    DEPENDS
      "${LIBZIP_SRC_DIR}/cmake/GenerateZipErrorStrings.cmake"
      "${LIBZIP_SRC_DIR}/lib/zip.h"
      "${LIBZIP_SRC_DIR}/lib/zipint.h"
    COMMENT "Generating zip_err_str.c")
  list(APPEND srcs ${ZIP_ERR_STR_C})
endif ()

# requirements can't depend on config
idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS ${include_dirs}
                       PRIV_REQUIRES "main"
                       WHOLE_ARCHIVE)

if (CONFIG_OVMS_SC_ZIP)
  component_compile_definitions(HAVE_CONFIG_H)
  # -Wno-pointer-sign and -Wno-implicit-function-declaration are C-only
  # diagnostics; scope them to C sources so the C++ ones do not warn about
  # the flags themselves.
  component_compile_options("$<$<COMPILE_LANGUAGE:C>:-Wno-pointer-sign>"
                            "$<$<COMPILE_LANGUAGE:C>:-Wno-implicit-function-declaration>"
                            "-Wno-maybe-uninitialized" "-Wno-unused-but-set-variable" "-Wstack-usage=512")
  # Upstream libzip sources: unused locals in disabled code paths and one
  # stack-heavy function; nothing we can fix on our side.
  set_source_files_properties(libzip/lib/zip_fdopen.c libzip/lib/zip_dirent.c
    PROPERTIES COMPILE_FLAGS "-Wno-unused-variable")
  # zip_open() uses an 832 byte stack frame; upstream code, exempt it from
  # the component stack budget check rather than restructure it.
  set_source_files_properties(libzip/lib/zip_open.c
    PROPERTIES COMPILE_FLAGS "-Wno-stack-usage")
endif ()
