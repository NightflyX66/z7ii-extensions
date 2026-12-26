/* Host harness: firmware calls are routed to host stubs. */
#include <stdint.h>
void *harness_call(unsigned long address);
unsigned harness_word(unsigned long address);
