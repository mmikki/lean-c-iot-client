/*
 * The reference applications' limits: ref_limit.h.
 */
#include "ref_limit.h"

bool ref_limit_left(ref_limit_t *l, const ref_limit_rule_t *r, uint32_t now_s)
{
    const uint32_t back = (now_s - l->since_s) / r->every_s;

    if (back >= l->used) {
        l->used = 0;
        l->since_s = now_s;   /* unused time isn't saved up */
    } else {
        l->used -= back;
        l->since_s += back * r->every_s;
    }
    return l->used < r->burst;
}

bool ref_limit_take(ref_limit_t *l, const ref_limit_rule_t *r, uint32_t now_s)
{
    const bool left = ref_limit_left(l, r, now_s);

    if (left) {
        l->used++;
    }
    return left;
}

void ref_refused_now(ref_refused_t *p, uint32_t now_s)
{
    p->active = true;
    p->last_s = now_s;
    p->count++;
}

bool ref_refused_log(ref_refused_t *p, uint32_t now_s)
{
    const bool log = p->count != p->logged && (p->logged == 0U || now_s != p->logged_s);

    if (log) {
        p->logged = p->count;
        p->logged_s = now_s;
    }
    return log;
}

bool ref_refused_over(ref_refused_t *p, uint32_t now_s)
{
    const bool over = p->active && now_s - p->last_s >= REF_REFUSED_S;

    if (over) {
        p->active = false;
    }
    return over;
}
