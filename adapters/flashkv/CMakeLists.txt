# Binds a flashsim device to the engine's flash port. The engine itself does not know flashsim.
flash_durability_add_module(flashkv_kv
    SOURCES src/flashkv_port.c
    DEPENDS flashsim flashkv
)
