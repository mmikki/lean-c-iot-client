/* MCUboot's ASSERT(). assert() would vanish with NDEBUG, and with it checks
 * that a start depends on (CVE-2026-16665). */
#ifndef MCUBOOT_ASSERT_H
#define MCUBOOT_ASSERT_H

_Noreturn void iotc_boot_stop(const char *why);

#define ASSERT(x) do { if (!(x)) { iotc_boot_stop("a check in MCUboot failed"); } } while (0)

#endif /* MCUBOOT_ASSERT_H */
