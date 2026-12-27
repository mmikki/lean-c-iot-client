/* A file of its own: <linux/tcp.h> has the whole struct tcp_info, and can't
 * be included beside <netinet/tcp.h>, whose own is older. */
#include "segments.h"

#include <linux/tcp.h>
#include <netinet/in.h>
#include <stddef.h>
#include <string.h>
#include <sys/socket.h>

bool iotc_pal_sock_segments(int sock, uint32_t *sent, uint32_t *resent)
{
    struct tcp_info info;
    socklen_t len = sizeof(info);

    memset(&info, 0, sizeof(info));
    /* An older kernel gives less than this one's header knows. */
    if (sock < 0 || getsockopt(sock, IPPROTO_TCP, TCP_INFO, &info, &len) != 0 ||
        len < offsetof(struct tcp_info, tcpi_data_segs_out) + sizeof(info.tcpi_data_segs_out)) {
        return false;
    }
    *sent = info.tcpi_data_segs_out;
    *resent = info.tcpi_total_retrans;
    return true;
}
