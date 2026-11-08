#ifndef PLATFORM_PROGRAMS_DECIMAL_TEXT_H
#define PLATFORM_PROGRAMS_DECIMAL_TEXT_H

#include <stdint.h>

/* The longest decimal text of a uint32_t: ten digits and the terminating zero. */
#define DECIMAL_TEXT_BYTES 11U

/* Writes value in decimal into text, with no leading zero, and ends the text with a zero. Returns
 * the first character of the text, which lies inside text and is followed by the digits and the
 * zero. */
const char *decimal_text_format(uint32_t value, char text[DECIMAL_TEXT_BYTES]);

#endif
