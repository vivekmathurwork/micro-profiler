/* Proves that coreprobe.h compiles as strict C11 and shares state across files. */
#include "coreprobe.h"

void publish_from_c(uint32_t phase, int64_t value) { coreprobe_update(phase, value); }
