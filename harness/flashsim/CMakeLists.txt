flash_durability_add_module(flashsim
    SOURCES src/device.c src/operation.c src/access.c src/faults.c src/image.c src/trace.c
    DEPENDS jsonl choice
)
