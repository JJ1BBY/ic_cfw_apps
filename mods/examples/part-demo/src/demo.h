/* Example: what the module gives its parts (MIT). */
#include <stdint.h>
extern volatile uint32_t demo_counter;     /* the module's variable, used by both parts */
uint32_t demo_twice(uint32_t x);           /* the module's function, called by part A */
extern uint32_t demo_far[16];             /* the module's zeroed variable at the top of heap_a, written by part B */
