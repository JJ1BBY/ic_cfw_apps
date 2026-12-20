/* SDK: the outer (level 2) cache, MIT, see sdk/LICENSE.
 * The RZ/A1H has an ARM L2C-310 at 0x3FFFF000, and the firmware turns it on at
 * power-on when the controller answers (0x20125588: its ID register is not 0,
 * then 0x2012542C writes 1 to the control register).
 * The CP15 operations (DCCMVAC, DCIMVAC) act on the level 1 cache only, so
 * memory shared with a device that reads or writes the RAM itself (the display
 * controller, the GPU) needs the same operation on the level 2 cache: by
 * physical address, which equals the virtual one here (flat mapping).
 * Order (ARM's rule): to push data out, level 1 first, then level 2;
 * to drop stale data, level 2 first, then level 1. */
#ifndef IC_L2C_H
#define IC_L2C_H
#include <stdint.h>

#define IC_L2C_REG(off) (*(volatile uint32_t *)(0x3FFFF000u + (off)))

static inline int ic__l2c_on(void)
{
    return (int)(IC_L2C_REG(0x100u) & 1u);                 /* control: enabled */
}

static inline void ic__l2c_wait(uint32_t off)
{
    for (int i = 0; i < 64 && (IC_L2C_REG(off) & 1u); i++)   /* a line operation: done at once, or in a few cycles */
        ;
}

/* write the line holding address a back to the RAM (after DCCMVAC of the same line) */
static inline void ic__l2c_clean_line(uint32_t a)
{
    IC_L2C_REG(0x7B0u) = a & ~31u;
    ic__l2c_wait(0x7B0u);
}

/* forget the line holding address a (before DCIMVAC of the same line) */
static inline void ic__l2c_drop_line(uint32_t a)
{
    IC_L2C_REG(0x770u) = a & ~31u;
    ic__l2c_wait(0x770u);
}

/* cache sync: the controller's buffers are drained */
static inline void ic__l2c_sync(void)
{
    IC_L2C_REG(0x730u) = 0u;
    ic__l2c_wait(0x730u);
}
#endif
