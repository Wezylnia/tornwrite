#ifndef LEVELX_TYPES_H
#define LEVELX_TYPES_H

#include <stdint.h>

/* The ThreadX type names that LevelX uses in its standalone mode. The library defines them from
 * the C base types when VOID is not defined, which makes ULONG as wide as `unsigned long`, 64 bits
 * on a 64-bit host. LevelX stores flash words of ULONG, so this header defines VOID and the type
 * names itself, with ULONG as an unsigned 32-bit integer. The build includes it before every file
 * that includes lx_api.h. */
#define VOID void
/* The names are those of the library, not the project's naming style. */
// NOLINTBEGIN(readability-identifier-naming)
typedef char CHAR;
typedef char BOOL;
typedef unsigned char UCHAR;
typedef int INT;
typedef unsigned int UINT;
typedef long LONG;
typedef uint32_t ULONG;
typedef short SHORT;
typedef unsigned short USHORT;
typedef unsigned long long ULONG64;
// NOLINTEND(readability-identifier-naming)

#endif
