/* Example: a launcher entry for CW only (MIT). */
#include <stdint.h>
#include "ic705.h"

uint32_t launched;

void on_launch(void)
{
    launched++;
    ic_log("cw.launched");
}
