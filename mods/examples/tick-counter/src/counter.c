/* Example module: counts ui.tick calls (no visible effect). MIT. */
#include <stdint.h>
#include "ic705.h"

__attribute__((visibility("default"))) volatile uint32_t counter;

void on_tick(void)
{
    counter++;
}
