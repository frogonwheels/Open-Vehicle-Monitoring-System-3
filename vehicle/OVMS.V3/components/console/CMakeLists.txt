# requirements can't depend on config
idf_component_register(SRCS "linenoise/linenoise.c" "argtable3/argtable3.c" "./commands.c" "./split_argv.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES "main")

# Vendored argtable3: its setjmp/longjmp based parsing makes GCC warn that
# 'exp' might be clobbered; third-party pattern, nothing to fix on our side.
set_source_files_properties(argtable3/argtable3.c PROPERTIES COMPILE_FLAGS "-Wno-clobbered")
