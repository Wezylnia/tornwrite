#ifndef OPEN_IMAGE_FUZZ_H
#define OPEN_IMAGE_FUZZ_H

#include <stddef.h>
#include <stdint.h>

/* The libFuzzer entry point of the corrupted-image run. Runs the engine on the image that the
 * `size` bytes at `data` give, as open_image_load reads them, and aborts when the engine
 * acknowledged a put and a close and then lost the put. Returns 0 in every other case; a memory
 * error or an undefined behaviour that a sanitizer finds ends the process with its report. */
/* The name is fixed by the libFuzzer entry point. */
/* NOLINTNEXTLINE(readability-identifier-naming) */
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#endif
