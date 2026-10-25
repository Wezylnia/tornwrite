/* The FreeRTOS handlers of the vector table. The power-cut programs run without the scheduler, so
 * these handlers stop the machine if they are ever entered. The FreeRTOS port defines the handlers
 * with these names, so the naming check does not apply to them. */
// NOLINTBEGIN(readability-identifier-naming)
void vPortSVCHandler(void)
{
    for (;;) {
    }
}

void xPortPendSVHandler(void)
{
    for (;;) {
    }
}

void xPortSysTickHandler(void)
{
    for (;;) {
    }
}
// NOLINTEND(readability-identifier-naming)
