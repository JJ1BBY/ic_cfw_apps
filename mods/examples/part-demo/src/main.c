/* Example: parts read while the module runs (MIT). The worker reads
 * part A, calls its two functions, swaps to part B, calls it, and takes it out; the log shows the
 * results (pd.*), and the variables below hold them for the tests. */
#include <stdint.h>
#include "ic705.h"
#include "demo.h"

volatile uint32_t demo_counter = 5;
uint32_t demo_far[16];                    /* zeroed: at the top of heap_a ([resources] variables = "heap") */
volatile uint32_t pd_a_value, pd_a_call, pd_b_value, pd_b_fcs, pd_after, pd_done, pd_stops;
volatile int32_t pd_load_a, pd_load_b, pd_load_bad, pd_load_other;
static uint32_t started;

uint32_t demo_twice(uint32_t x)
{
    return 2u * x + demo_counter;
}

typedef uint32_t (*fn0)(void);
typedef uint32_t (*fn1)(uint32_t);

static void work(void *arg)
{
    (void)arg;
    ic_sleep_ms(200);
    pd_load_bad = ic_part_load("NOPART.ICP");            /* not on the card: refused */
    pd_load_a = ic_part_load(IC_PART_PDEMOA);
    fn0 av = (fn0)ic_part_fn(IC_PART_PDEMOA_PA_VALUE);
    fn1 ac = (fn1)ic_part_fn(IC_PART_PDEMOA_PA_CALL);
    pd_a_value = av ? av() : 0xEEEEu;                      /* 111 + demo_counter */
    pd_a_call = ac ? ac(20u) : 0xEEEEu;                    /* demo_twice(20) + 1 */
    ic_log_u32("pd.a_value", pd_a_value);
    ic_log_u32("pd.a_call", pd_a_call);
    pd_load_b = ic_part_load(IC_PART_PDEMOB);             /* A out (its stop), B in */
    fn0 bv = (fn0)ic_part_fn(IC_PART_PDEMOB_PB_VALUE);
    pd_b_value = bv ? bv() : 0xEEEEu;                      /* 222 + demo_counter, which A's stop raised */
    ic_log_u32("pd.b_value", pd_b_value);
    fn0 bf = (fn0)ic_part_fn(IC_PART_PDEMOB_PB_FCS);
    pd_b_fcs = bf ? bf() : 0xEEEEu;                        /* the library's FCS of "ABC", also put in demo_far[3] */
    ic_log_u32("pd.b_fcs", pd_b_fcs);
    ic_log_u32("pd.far3", demo_far[3]);
    ic_part_unload();
    pd_after = (uint32_t)ic_part_fn(IC_PART_PDEMOB_PB_VALUE);   /* 0: nothing in */
    ic_log_u32("pd.after", pd_after);
    pd_load_other = ic_part_load("PDEMOX.ICP");          /* the tests put another module's part there: refused */
    ic_log_u32("pd.other", (uint32_t)pd_load_other);
    pd_done = 1;
    ic_log("pd.done");
}

void on_tick(void)
{
    if (!started) {
        started = 1;
        ic_thread_start(work, 0, 2048);
    }
}
