/*
 * Code-size build only: what the device's platform provides, as stubs that
 * do nothing, so that only the spike's own code, coreMQTT, backoffAlgorithm
 * and Mbed TLS are measured. On a device these are:
 * - the TCP/IP stack's sockets (FreeRTOS-Plus-TCP or lwIP);
 * - its name lookup (resolver.h is the Linux PAL's c-ares, not measured);
 * - the token (a secure element, TF-M or a software token);
 * - the entropy source and the clock.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <arpa/inet.h>
#include <sys/socket.h>

#include <mbedtls/platform.h>
#include <p11-kit/pkcs11.h>

#include "heap.h"
#include "platform.h"
#include "resolver.h"

int socket(int domain, int type, int protocol) { (void) domain; (void) type; (void) protocol; return -1; }
int connect(int fd, const struct sockaddr *a, socklen_t l) { (void) fd; (void) a; (void) l; return -1; }
ssize_t send(int fd, const void *b, size_t l, int f) { (void) fd; (void) b; (void) l; (void) f; return -1; }
ssize_t recv(int fd, void *b, size_t l, int f) { (void) fd; (void) b; (void) l; (void) f; return -1; }
int getsockopt(int fd, int lv, int n, void *v, socklen_t *l) { (void) fd; (void) lv; (void) n; (void) v; (void) l; return -1; }
int setsockopt(int fd, int lv, int n, const void *v, socklen_t l) { (void) fd; (void) lv; (void) n; (void) v; (void) l; return -1; }
int close(int fd) { (void) fd; return 0; }
int inet_pton(int af, const char *s, void *d) { (void) af; (void) s; (void) d; return 0; }
const char *inet_ntop(int af, const void *s, char *d, socklen_t n) { (void) af; (void) s; (void) n; return d; }

uint64_t poc_now_us(void) { return 0; }

int mbedtls_platform_get_entropy(psa_driver_get_entropy_flags_t flags, size_t *estimate_bits,
                                 unsigned char *output, size_t output_size)
{
    (void) flags;
    memset(output, 0, output_size);
    *estimate_bits = 0;
    return -1;
}

CK_RV size_token_GetFunctionList(CK_FUNCTION_LIST_PTR_PTR list)
{
    (void) list;
    return CKR_FUNCTION_NOT_SUPPORTED;
}

/* The name lookup: the platform's. */
int resolver_init(resolver_t *r, const resolver_config_t *cfg) { (void) cfg; memset(r, 0, sizeof(*r)); return 0; }
void resolver_start(resolver_t *r, const char *name) { (void) name; r->state = RESOLVER_DONE; }
void resolver_cancel(resolver_t *r) { r->state = RESOLVER_IDLE; }
size_t resolver_poll_fds(const resolver_t *r, struct pollfd *o, size_t m) { (void) r; (void) o; (void) m; return 0; }
void resolver_process(resolver_t *r, const struct pollfd *f, size_t n) { (void) r; (void) f; (void) n; }
bool resolver_next_ms(const resolver_t *r, uint32_t now, uint32_t *at) { (void) r; (void) now; (void) at; return false; }
const char *resolver_error(int status) { (void) status; return ""; }
void resolver_free(resolver_t *r) { (void) r; }

/* Measurement and logging: not part of the client. */
void heap_mark(void) {}
heap_stats_t heap_stats(void) { heap_stats_t s = { 0 }; return s; }
const char *log_json_string(char *out, size_t size, const char *text, size_t len)
{
    (void) out; (void) size; (void) text; (void) len;
    return "null";
}

mbedtls_ms_time_t mbedtls_ms_time(void) { return 0; }
