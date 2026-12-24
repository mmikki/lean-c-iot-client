/* The boot loader's word to the firmware: handover.h. */
#include "handover.h"

#define HANDOVER_MAGIC 0x484f5631U   /* "HOV1" */

static struct {
    volatile uint32_t magic;
    volatile uint32_t counter;
    volatile uint32_t room;
    volatile uint32_t check;
} left __attribute__((section(".handover")));

static uint32_t check(uint32_t counter, uint32_t room)
{
    return ~(HANDOVER_MAGIC ^ counter ^ (room << 31));
}

void handover_leave(const handover_t *h)
{
    const uint32_t room = h->room ? 1U : 0U;

    left.magic = HANDOVER_MAGIC;
    left.counter = h->counter;
    left.room = room;
    left.check = check(h->counter, room);
}

bool handover_get(handover_t *h)
{
    const uint32_t counter = left.counter;
    const uint32_t room = left.room;

    if (left.magic != HANDOVER_MAGIC || room > 1U || left.check != check(counter, room)) {
        return false;
    }
    h->counter = counter;
    h->room = room == 1U;
    return true;
}
