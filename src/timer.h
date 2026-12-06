/* timer.h - 8259 PIC + 8253/8254 PIT driver (100 Hz system tick) */
#ifndef TIMER_H
#define TIMER_H

#include "types.h"

#define TIMER_HZ 100

void     timer_init(uint32_t hz);
uint32_t timer_ticks(void);

#endif
