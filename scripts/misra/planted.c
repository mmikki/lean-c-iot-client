/* Code that breaks the rules named beside it, for scripts/misra/check.py: a
 * checker that stops seeing them fails the check. Never compiled. */
#include <stdint.h>
#include <stdlib.h>

int helper(int a);

static int octal(void)
{
    return 052;                 /* 7.1 */
}

static uint8_t cut_short(uint32_t x)
{
    uint8_t y = x;              /* 10.3 */

    return y;
}

static char *not_const(const char *p)
{
    return (char *)p;           /* 11.8 */
}

static uint32_t shifted_out(uint32_t x)
{
    return x << 33U;            /* 12.2 */
}

static int side_effect(int a)
{
    int b = 0;

    if ((a > 0) && (b++ > 0)) { /* 13.5 */
        b = 2;
    }
    return b;
}

static int no_braces(int a)
{
    int r = 0;

    if (a > 0)                  /* 15.6 */
        r = 1;
    return r;
}

static int falls_through(int a)
{
    int r = 0;

    switch (a) {
    case 1:
        r = 1;
    case 2:                     /* 16.3 */
        r += 2;
        break;
    default:
        break;
    }
    return r;
}

static int recursive(int a)
{
    int r = 0;

    if (a > 0) {
        r = recursive(a - 1);   /* 17.2 */
    }
    return r;
}

static int result_dropped(int a)
{
    helper(a);                  /* 17.7 */
    return a;
}

static char sized_at_run_time(size_t n)
{
    char b[n];                  /* 18.8 */

    b[0] = 'x';
    return b[0];
}

static void *allocates(void)
{
    return malloc(4U);          /* 21.3 */
}

static int no_error_told(const char *s)
{
    return atoi(s);             /* 21.7 */
}
