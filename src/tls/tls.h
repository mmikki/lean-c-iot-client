/*
 * The TLS side's internals: Mbed TLS's memory (MEM-3).
 */
#ifndef IOTC_TLS_H
#define IOTC_TLS_H

/* Give Mbed TLS its fixed pool, IOTC_TLS_POOL bytes, before its first use.
 * Once per program: later calls do nothing. */
void iotc_tls_pool_init(void);

#endif /* IOTC_TLS_H */
