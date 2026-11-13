# One directory per storage library; each adapter connects its library to flashsim and kvapi.
add_subdirectory(littlefs)
add_subdirectory(flashdb)
add_subdirectory(easyflash)
add_subdirectory(spiffs)
add_subdirectory(flashkv)
add_subdirectory(zephyr_nvs)
add_subdirectory(zms)
add_subdirectory(esp_idf_nvs)
