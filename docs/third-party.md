# Third-Party Components

## Unity

- Repository: [ThrowTheSwitch/Unity](https://github.com/ThrowTheSwitch/Unity)
- Release: `v2.7.0`
- Pinned commit: `b6763fbd9cedfacaa89e2ad9fd00d615a234e355`
- License: MIT, as stated in `third_party/unity/LICENSE.txt`
- Location: `third_party/unity` Git submodule
- Local modifications: none

## littlefs

- Repository: [littlefs-project/littlefs](https://github.com/littlefs-project/littlefs)
- Release: `v2.11.3`
- Pinned commit: `6cb4e86540eca0d9ba62500a298385c9d863c8be`
- License: BSD 3-Clause, as stated in `third_party/littlefs/LICENSE.md`
- Location: `third_party/littlefs` Git submodule
- Local modifications: none

## FlashDB

- Repository: [armink/FlashDB](https://github.com/armink/FlashDB)
- Release: `2.2.0`
- Pinned commit: `65a87640bf816effc84ca161f5254878677232b8` (tag `2.2.0`)
- License: Apache License 2.0, as stated in `third_party/flashdb/LICENSE`
- Location: `third_party/flashdb` Git submodule
- Local modifications: none
- Use: KVDB adapter in FAL mode; the file mode is not used.
- Compile flag: `-Wno-format` on the `flashdb_vendor` target; FAL prints a `size_t` with a signed field width in its partition loader.

## SPIFFS

- Repository: [pellepl/spiffs](https://github.com/pellepl/spiffs)
- Release: `0.3.7`
- Pinned commit: `287148c46587089c4543a21eef2d6e9e14b88364` (tag `0.3.7`)
- License: MIT, as stated in `third_party/spiffs/LICENSE`
- Location: `third_party/spiffs` Git submodule
- Local modifications: none
- Use: file system used as a key-value store (two slot files per key) in the SPIFFS adapter; the
  library's configuration is supplied by `adapters/spiffs/config/spiffs_config.h`.
