/* What the PoC client uses of coreMQTT, so the linker keeps the same set. */
#include <stdint.h>
#include <string.h>
struct NetworkContext { int unused; };
static int32_t t_recv(struct NetworkContext *n, void *b, size_t l) { (void) n; (void) b; return (int32_t) l; }
static int32_t t_send(struct NetworkContext *n, const void *b, size_t l) { (void) n; (void) b; return (int32_t) l; }
static uint32_t now(void) { return 0; }
static uint8_t buffer[1024], out[96];
static MQTTContext_t ctx;
static MQTTPubAckInfo_t o[2], i[4];
