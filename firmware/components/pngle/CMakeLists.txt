# Vendored kikuchan/pngle streaming PNG decoder (MIT).
idf_component_register(SRCS pngle.c miniz.c INCLUDE_DIRS .)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-but-set-variable -Wno-strict-aliasing)
