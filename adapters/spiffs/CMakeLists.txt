# SPIFFS key-value store over flashsim. The library sources are compiled from the pinned submodule
# by the spiffs_vendor target.
tornwrite_add_module(spiffs_kv
    SOURCES src/spiffs_kv.c src/crc32c.c
    DEPENDS flashsim kvapi spiffs_vendor
)

# Scan target: the only part of the SPIFFS adapter that knows the scanner.
tornwrite_add_module(spiffs_scan_target
    SOURCES src/scan_target.c
    DEPENDS spiffs_kv scan
)
