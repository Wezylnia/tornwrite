# FlashDB key-value database in FAL mode over flashsim. The library sources are compiled from the
# pinned submodule by the flashdb_vendor target.
flash_durability_add_module(flashdb_kv
    SOURCES src/flashdb_kv.c
    DEPENDS flashsim kvapi flashdb_vendor
)
