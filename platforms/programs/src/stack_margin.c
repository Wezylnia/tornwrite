#include "stack_margin.h"

bool stack_margin_holds(size_t free_bytes, size_t stack_bytes)
{
    return free_bytes >= (stack_bytes / STACK_MARGIN_FREE_DIVISOR);
}
