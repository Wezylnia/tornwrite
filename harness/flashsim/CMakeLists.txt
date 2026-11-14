flash_durability_add_module(flashsim
    SOURCES src/device.c src/operation.c src/access_read.c src/access_program.c
    src/access_erase.c src/faults.c src/image.c src/trace.c src/trace_parse.c src/trace_replay.c
    src/resolution.c src/state_digest.c src/byte_state.c src/board.c src/end_of_life.c
    src/program_capture.c src/device_state.c
    DEPENDS jsonl choice
)
