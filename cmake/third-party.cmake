# Library targets for the pinned Git submodules under third_party/. Their sources are compiled
# without the project warning set and are never modified.

add_library(unity STATIC ${PROJECT_SOURCE_DIR}/third_party/unity/src/unity.c)
target_include_directories(unity PUBLIC ${PROJECT_SOURCE_DIR}/third_party/unity/src)

add_library(littlefs_vendor STATIC
    ${PROJECT_SOURCE_DIR}/third_party/littlefs/lfs.c
    ${PROJECT_SOURCE_DIR}/third_party/littlefs/lfs_util.c
)
target_include_directories(littlefs_vendor SYSTEM PUBLIC ${PROJECT_SOURCE_DIR}/third_party/littlefs)
