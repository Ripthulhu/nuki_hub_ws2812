# Use the firmware's existing ESP-IDF libsodium instead of adding a second copy.
file(GLOB noise_sources noise-c/src/protocol/*.c noise-c/src/backend/sodium/*.c)
idf_component_register(SRCS ${noise_sources} INCLUDE_DIRS noise-c/include
    PRIV_INCLUDE_DIRS noise-c/src PRIV_REQUIRES espressif__libsodium)
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    NOISE_USE_PROTOCOL_NAME_TABLE=0 NOISE_USE_FALLBACK=0 NOISE_USE_HFS=0 NOISE_USE_CUSTOM_RAND=0)
