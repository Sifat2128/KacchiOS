/* kprintf.h - tiny printf for the serial console */
#ifndef KPRINTF_H
#define KPRINTF_H

#include "types.h"

/* Supports: %d %u %x %p %c %s %%  with optional '-' / '0' flag and width */
void kprintf(const char* fmt, ...);

#endif
