// Linux (bionic) socket ABI -> Horizon BSD sockets (libnx/newlib).
//
// Everything the guests pass in uses Linux numbering and struct layouts (sockaddr without sa_len,
// AF_INET6=10, SOL_SOCKET=1, 1024-bit fd_set, ...). Each entry point converts to the host
// representation, calls libnx, and converts results/errno back.
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>
#include <switch.h>

#include "shim.h"
#include "guest_abi.h"
#include "vfd.h"

extern int shim_vfd_poll(VfdPollfd *fds, unsigned n, int timeout_ms);
static long vfd_ret(long r) { if (r < 0) { errno = (int)-r; return -1; } return r; }

extern int shim_errno_to_linux(int e);
static inline void fixerr(void) { errno = shim_errno_to_linux(errno); }
#define RET(expr) ({ __typeof__(expr) _r = (expr); if (_r < 0) fixerr(); _r; })

static int dom_l2b(int d) { return d == LX_AF_INET ? AF_INET : d == LX_AF_UNSPEC ? AF_UNSPEC : -1; }
static int dom_b2l(int d) { return d == AF_INET ? LX_AF_INET : d == AF_INET6 ? LX_AF_INET6 : d == AF_UNSPEC ? LX_AF_UNSPEC : d; }

static int msgflags_l2b(int f) {
    int r = 0;
    if (f & LX_MSG_OOB) r |= MSG_OOB;
    if (f & LX_MSG_PEEK) r |= MSG_PEEK;
    if (f & LX_MSG_DONTROUTE) r |= MSG_DONTROUTE;
    if (f & LX_MSG_WAITALL) r |= MSG_WAITALL;
    if (f & LX_MSG_DONTWAIT) r |= MSG_DONTWAIT;
    return r; // MSG_NOSIGNAL has no equivalent: Horizon never raises SIGPIPE
}

// ---- sockaddr ----
static int sa_l2b(const void *l, socklen_t ll, struct sockaddr_storage *b, socklen_t *bl) {
    memset(b, 0, sizeof *b);
    if (ll < 2) return -1;
    uint16_t fam = *(const uint16_t *)l;
    if (fam == LX_AF_INET && ll >= sizeof(LSockIn)) {
        const LSockIn *s = l; struct sockaddr_in *o = (struct sockaddr_in *)b;
        o->sin_len = sizeof *o; o->sin_family = AF_INET; o->sin_port = s->port; o->sin_addr.s_addr = s->addr;
        *bl = sizeof *o; return 0;
    }
    // IPv6: libnx exposes no usable sockaddr_in6, so guests fall back to IPv4.
    shim_gap("socket address family %d is not supported (IPv6 or other)", fam);
    return -1;
}

// Writes a Linux sockaddr into (l, *ll); *ll becomes the full length (may exceed the buffer).
static void sa_b2l(const struct sockaddr *b, void *l, socklen_t *ll) {
    uint8_t tmp[28] = { 0 };
    socklen_t need = 0;
    if (b->sa_family == AF_INET) {
        const struct sockaddr_in *s = (const struct sockaddr_in *)b; LSockIn *o = (LSockIn *)tmp;
        o->family = LX_AF_INET; o->port = s->sin_port; o->addr = s->sin_addr.s_addr; need = sizeof(LSockIn);
    } else {
        *(uint16_t *)tmp = (uint16_t)b->sa_family; need = 2;
    }
    if (l && ll) { memcpy(l, tmp, *ll < need ? *ll : need); *ll = need; }
}

// What the network did, for the log: the first calls of each kind that failed, and the first few that worked.
static void forget_nonblock(int fd);
static void net_note(const char *what, long result, const char *detail) {
    if (!g_shim_trace && (result >= 0 || errno == 115)) return; // what worked, and connections still being made, only on request
    static struct { char key[32]; int n; } kinds[256];
    static int failed;
    // Calls on a descriptor are counted per descriptor ("send fd 12"), so a busy connection cannot use up
    // the room another one needs.
    char key[32];
    snprintf(key, sizeof key, "%s %.20s", what, detail);
    int cap = 6; // per kind of call and descriptor, for the ones that worked
    int *n = &failed;
    if (result >= 0) {
        int i = 0;
        while (i < 256 && kinds[i].key[0] && strcmp(kinds[i].key, key)) i++;
        if (i == 256) return;
        if (!kinds[i].key[0]) snprintf(kinds[i].key, sizeof kinds[i].key, "%s", key);
        n = &kinds[i].n;
    } else cap = 80;
    if (*n >= cap) return;
    (*n)++;
    if (result < 0) shim_log("[net] %s %s -> %ld (failed, errno %d)\n", what, detail, result, errno);
    else shim_log("[net] %s %s -> %ld\n", what, detail, result);
}
// The first bytes of a message and any readable text in it (a TLS hello carries the server name in the clear;
// a short answer is usually an alert whose two bytes say what was wrong).
static void net_peek(const char *what, int fd, const void *p, long n) {
    static int shown;
    if (!g_shim_trace) return;
    if (n <= 0 || shown >= 16) return;
    shown++;
    const uint8_t *b = p;
    char hex[3 * 24 + 1] = "", text[64] = "";
    for (long i = 0; i < n && i < 24; i++) snprintf(hex + i * 3, 4, "%02x ", b[i]);
    size_t best = 0, run = 0, at = 0;
    for (long i = 0; i <= n; i++) {
        if (i < n && b[i] >= 0x20 && b[i] < 0x7f) { if (!run++) at = (size_t)i; }
        else { if (run > best) { best = run; snprintf(text, sizeof text, "%.*s", (int)(run < 60 ? run : 60), (const char *)b + at); } run = 0; }
    }
    shim_log("[net] %s fd %d content: %s%s%s\n", what, fd, hex, text[0] ? " text: " : "", text);
}
static void net_addr(const void *a, socklen_t al, char *out, size_t n) {
    const LSockIn *in = a;
    if (a && al >= sizeof *in && in->family == LX_AF_INET) {
        const uint8_t *ip = (const uint8_t *)&in->addr;
        snprintf(out, n, "%u.%u.%u.%u:%u", ip[0], ip[1], ip[2], ip[3], (unsigned)((in->port >> 8) | ((in->port & 0xff) << 8)));
    } else snprintf(out, n, "family %d", a && al >= 2 ? *(const uint16_t *)a : -1);
}

// This network's broadcast address (address with the host bits all ones), in network order; 0 if unknown.
static uint32_t directed_broadcast(void) {
    static uint32_t cached;
    static uint64_t when;
    const uint64_t now = armTicksToNs(armGetSystemTick());
    if (cached && now - when < 30000000000ull) return cached;
    static bool up;
    if (!up) { if (R_FAILED(nifmInitialize(NifmServiceType_User))) return 0; up = true; }
    u32 addr = 0, mask = 0, gw = 0, d1 = 0, d2 = 0;
    if (R_FAILED(nifmGetCurrentIpConfigInfo(&addr, &mask, &gw, &d1, &d2)) || !addr || !mask) return 0;
    const uint8_t *m = (const uint8_t *)&addr;
    if (!(m[0] == 192 || m[0] == 10 || m[0] == 172)) { addr = __builtin_bswap32(addr); mask = __builtin_bswap32(mask); } // as bytes a.b.c.d
    cached = addr | ~mask;
    when = now;
    const uint8_t *a = (const uint8_t *)&addr, *k = (const uint8_t *)&mask, *c = (const uint8_t *)&cached;
    shim_log("[net] this console: address %u.%u.%u.%u mask %u.%u.%u.%u, broadcast %u.%u.%u.%u\n", a[0], a[1], a[2], a[3], k[0], k[1], k[2], k[3], c[0], c[1], c[2], c[3]);
    return cached;
}

extern unsigned long g_wall_calls;
// Packets per second on each datagram descriptor, to see where a flow (the network test's bursts, then the video)
// stops: received, sent, and reads that found nothing.
typedef struct { int fd; unsigned rx, tx, empty; unsigned long rxb, txb, recv_ns, buf_sum; } UdpCount;
unsigned long g_poll_calls, g_poll_ns; // all waits on real descriptors (poll and epoll), for the log
static void udp_count(int fd, int kind, long bytes, uint64_t ns, size_t bufsize) { // kind: 0 received, 1 sent, 2 nothing to read
    if (!g_shim_trace) return;
    static UdpCount c[16];
    static uint64_t last;
    static int lines;
    static Mutex mtx;
    const uint64_t now = armTicksToNs(armGetSystemTick());
    mutexLock(&mtx);
    UdpCount *u = NULL;
    for (int i = 0; i < 16; i++) if (c[i].fd == fd) u = &c[i];
    for (int i = 0; !u && i < 16; i++) if (!c[i].fd) { u = &c[i]; u->fd = fd; }
    if (u) {
        if (kind == 0) { u->rx++; u->rxb += (unsigned long)bytes; }
        else if (kind == 1) { u->tx++; u->txb += (unsigned long)bytes; }
        else u->empty++;
        if (kind != 1) { u->recv_ns += ns; u->buf_sum += bufsize; }
    }
    if (!last) last = now;
    if (now - last >= 1000000000ull) {
        last = now;
        for (int i = 0; i < 16; i++)
            if (c[i].fd && (c[i].rx || c[i].tx) && lines < 150) {
                lines++;
                const unsigned reads = c[i].rx + c[i].empty ? c[i].rx + c[i].empty : 1;
                shim_log("[udp] fd %d in the last second: received %u packets (%lu bytes), sent %u (%lu bytes), %u empty reads; a read takes %lu us on average with a %lu byte buffer; %lu waits took %lu us each\n",
                         c[i].fd, c[i].rx, c[i].rxb, c[i].tx, c[i].txb, c[i].empty, c[i].recv_ns / reads / 1000, c[i].buf_sum / reads,
                         g_poll_calls, g_poll_calls ? g_poll_ns / g_poll_calls / 1000 : 0);
            }
        g_poll_calls = 0; g_poll_ns = 0;
        for (int i = 0; i < 16; i++) { int fdk = c[i].fd; memset(&c[i], 0, sizeof c[i]); c[i].fd = fdk; }
    }
    mutexUnlock(&mtx);
}

// ---- core socket calls ----
static int n_socket(int dom, int type, int proto) {
    int d = dom_l2b(dom);
    if (d < 0) { shim_gap("socket: address family %d (type %d) is not supported", dom, type & LX_SOCK_TYPE_MASK); errno = 97; return -1; } // EAFNOSUPPORT
    int fd = RET(socket(d, type & LX_SOCK_TYPE_MASK, proto));
    forget_nonblock(fd);
    { char t[48]; snprintf(t, sizeof t, "type %d", type & LX_SOCK_TYPE_MASK); net_note("socket", fd, t); }
    if (fd >= 0 && (type & LX_SOCK_NONBLOCK)) fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    return fd;
}
static int n_bind(int fd, const void *a, socklen_t al) {
    fd = shim_unalias_fd(fd);
    struct sockaddr_storage b; socklen_t bl;
    if (sa_l2b(a, al, &b, &bl)) { errno = 97; return -1; }
    const int r = RET(bind(fd, (struct sockaddr *)&b, bl));
    char t[48]; net_addr(a, al, t, sizeof t);
    net_note("bind", r, t);
    return r;
}
static int n_connect(int fd, const void *a, socklen_t al) {
    fd = shim_unalias_fd(fd);
    struct sockaddr_storage b; socklen_t bl;
    if (sa_l2b(a, al, &b, &bl)) { errno = 97; return -1; }
    const int r = RET(connect(fd, (struct sockaddr *)&b, bl));
    char t[64], ad[40]; net_addr(a, al, ad, sizeof ad); snprintf(t, sizeof t, "%s (fd %d)", ad, fd);
    net_note("connect", r, t);
    return r;
}
static int n_listen(int fd, int bl) { return RET(listen(shim_unalias_fd(fd), bl)); }
static int n_accept(int fd, void *a, socklen_t *al) {
    fd = shim_unalias_fd(fd);
    struct sockaddr_storage b; socklen_t bl = sizeof b;
    int r = RET(accept(fd, (struct sockaddr *)&b, &bl));
    forget_nonblock(r);
    if (r >= 0 && a && al) sa_b2l((struct sockaddr *)&b, a, al);
    return r;
}
static int n_accept4(int fd, void *a, socklen_t *al, int flags) {
    fd = shim_unalias_fd(fd);
    int r = n_accept(fd, a, al);
    if (r >= 0 && (flags & LX_SOCK_NONBLOCK)) fcntl(r, F_SETFL, fcntl(r, F_GETFL, 0) | O_NONBLOCK);
    return r;
}
static int n_getsockname(int fd, void *a, socklen_t *al) {
    fd = shim_unalias_fd(fd);
    struct sockaddr_storage b; socklen_t bl = sizeof b;
    int r = RET(getsockname(fd, (struct sockaddr *)&b, &bl));
    if (r == 0) sa_b2l((struct sockaddr *)&b, a, al);
    return r;
}
static int n_getpeername(int fd, void *a, socklen_t *al) {
    fd = shim_unalias_fd(fd);
    struct sockaddr_storage b; socklen_t bl = sizeof b;
    int r = RET(getpeername(fd, (struct sockaddr *)&b, &bl));
    if (r == 0) sa_b2l((struct sockaddr *)&b, a, al);
    return r;
}
static ssize_t n_send(int fd, const void *p, size_t n, int fl) {
    fd = shim_unalias_fd(fd);
    if (vfd_range(fd)) return vfd_ret(vfd_write(fd, p, n));
    const ssize_t r = RET(send(fd, p, n, msgflags_l2b(fl)));
    if (r < 0 && errno != 11) net_note("send", r, ""); else if (r >= 0) { char t[24]; snprintf(t, sizeof t, "fd %d", fd); net_note("send", r, t); net_peek("send", fd, p, r); }
    return r;
}
static ssize_t n_recv(int fd, void *p, size_t n, int fl) {
    fd = shim_unalias_fd(fd);
    if (vfd_range(fd)) return vfd_ret(vfd_read(fd, p, n));
    const ssize_t r = RET(recv(fd, p, n, msgflags_l2b(fl)));
    if (g_shim_trace && r < 0 && errno == 11) shim_gap("recv on fd %d would block", fd);
    if (r < 0 && errno != 11) net_note("recv", r, ""); else if (r >= 0) { char t[24]; snprintf(t, sizeof t, "fd %d", fd); net_note("recv", r, t); net_peek("recv", fd, p, r); }
    return r;
}
static ssize_t n_sendto(int fd, const void *p, size_t n, int fl, const void *a, socklen_t al) {
    fd = shim_unalias_fd(fd);
    if (!a || vfd_range(fd)) return n_send(fd, p, n, fl);
    struct sockaddr_storage b; socklen_t bl;
    if (sa_l2b(a, al, &b, &bl)) { errno = 97; return -1; }
    const ssize_t r = RET(sendto(fd, p, n, msgflags_l2b(fl), (struct sockaddr *)&b, bl));
    if (r >= 0) udp_count(fd, 1, r, 0, 0);
    char t[64], ad[40]; net_addr(a, al, ad, sizeof ad); snprintf(t, sizeof t, "%s (fd %d)", ad, fd);
    net_note("sendto", r, t);
    // The console does not put a message for 255.255.255.255 on the network (the scan's own message never reached
    // another computer), so the same message also goes to this network's own broadcast address, as Linux
    // and Android do for each interface.
    if (r >= 0 && b.ss_family == AF_INET && ((struct sockaddr_in *)&b)->sin_addr.s_addr == 0xffffffffu) {
        const uint32_t dir = directed_broadcast();
        if (dir) {
            struct sockaddr_in d = *(struct sockaddr_in *)&b;
            d.sin_addr.s_addr = dir;
            const ssize_t r2 = sendto(fd, p, n, msgflags_l2b(fl), (struct sockaddr *)&d, sizeof d);
            const uint8_t *ip = (const uint8_t *)&dir;
            char t2[48]; snprintf(t2, sizeof t2, "%u.%u.%u.%u (directed)", ip[0], ip[1], ip[2], ip[3]);
            net_note("sendto", r2, t2);
        }
    }
    return r;
}
// Valve's receive loop reads "until nothing is left" while it holds its socket lock. The console hands over a packet
// every 100 to 250 us, slower than a fast network sends them, so during the speed test something is always left:
// the loop never ends, the lock is never given back, and nothing (not even the test's own reports) can be sent. So
// after a long run of packets without a pause, one read on a non-blocking socket answers "nothing now"; the
// descriptor still reports readable, and the loop is back at once, with the lock freed in between.
#define YIELD_AFTER 32
static uint16_t g_run[1024];     // packets read in a row without a pause, per descriptor
static uint8_t g_nonblock[1024]; // 0 unknown, 1 non-blocking, 2 blocking
static void forget_nonblock(int fd) { if (fd >= 0 && fd < 1024) { g_nonblock[fd] = 0; g_run[fd] = 0; } }
static bool should_yield(int fd, int fl) {
    if (fd < 0 || fd >= 1024 || ++g_run[fd] < YIELD_AFTER) return false;
    if (!g_nonblock[fd]) { const int f = fcntl(fd, F_GETFL, 0); g_nonblock[fd] = f >= 0 && (f & O_NONBLOCK) ? 1 : 2; }
    if (g_nonblock[fd] != 1 && !(fl & LX_MSG_DONTWAIT)) { g_run[fd] = 0; return false; }
    g_run[fd] = 0;
    return true;
}
static ssize_t n_recvfrom(int fd, void *p, size_t n, int fl, void *a, socklen_t *al) {
    fd = shim_unalias_fd(fd);
    if (vfd_range(fd) && al) *al = 0;
    if (!a || vfd_range(fd)) return n_recv(fd, p, n, fl);
    if (should_yield(fd, fl)) { errno = 11; shim_gap("reads on fd %d pause every %d packets so that the loop around them lets go", fd, YIELD_AFTER); return -1; }
    struct sockaddr_storage b; socklen_t bl = sizeof b;
    const uint64_t t0 = g_shim_trace ? armTicksToNs(armGetSystemTick()) : 0;
    ssize_t r = RET(recvfrom(fd, p, n, msgflags_l2b(fl), (struct sockaddr *)&b, &bl));
    const uint64_t rtime = g_shim_trace ? armTicksToNs(armGetSystemTick()) - t0 : 0;
    if (r < 0 && fd >= 0 && fd < 1024) g_run[fd] = 0;
    if (r < 0 && errno == 11) { if (g_shim_trace) shim_gap("recvfrom on fd %d would block", fd); udp_count(fd, 2, 0, rtime, n); }
    if (r >= 0) {
        udp_count(fd, 0, r, rtime, n);
        sa_b2l((struct sockaddr *)&b, a, al);
        char t[48]; net_addr(a, al ? *al : 0, t, sizeof t);
        net_note("recvfrom", r, t); // a reply from another computer, for example to the scan
    }
    return r;
}

// ---- msghdr (Linux LP64 layout), emulated over sendto/recvfrom ----
static ssize_t n_sendmsg(int fd, const LMsghdr *m, int fl) {
    fd = shim_unalias_fd(fd);
    size_t total = 0;
    for (size_t i = 0; i < m->iovlen; i++) total += m->iov[i].iov_len;
    uint8_t *buf = total ? malloc(total) : NULL;
    if (total && !buf) { errno = 12; return -1; }
    size_t off = 0;
    for (size_t i = 0; i < m->iovlen; i++) { memcpy(buf + off, m->iov[i].iov_base, m->iov[i].iov_len); off += m->iov[i].iov_len; }
    ssize_t r = n_sendto(fd, buf, total, fl, m->name, m->namelen);
    free(buf);
    return r;
}
static ssize_t n_recvmsg(int fd, LMsghdr *m, int fl) {
    fd = shim_unalias_fd(fd);
    size_t total = 0;
    for (size_t i = 0; i < m->iovlen; i++) total += m->iov[i].iov_len;
    uint8_t *buf = total ? malloc(total) : NULL;
    if (total && !buf) { errno = 12; return -1; }
    socklen_t nl = m->namelen;
    ssize_t r = n_recvfrom(fd, buf, total, fl, m->name, m->name ? &nl : NULL);
    if (r >= 0) {
        size_t off = 0, left = (size_t)r;
        for (size_t i = 0; i < m->iovlen && left; i++) {
            size_t c = left < m->iov[i].iov_len ? left : m->iov[i].iov_len;
            memcpy(m->iov[i].iov_base, buf + off, c); off += c; left -= c;
        }
        if (m->name) m->namelen = nl;
        m->controllen = 0; m->flags = 0;
    }
    free(buf);
    return r;
}
static LCmsghdr *n_cmsg_nxthdr(LMsghdr *m, LCmsghdr *c) {
    if (c->cmsg_len < sizeof *c) return NULL;
    uint8_t *next = (uint8_t *)c + ((c->cmsg_len + 7) & ~7ul);
    if (next + sizeof(LCmsghdr) > (uint8_t *)m->control + m->controllen) return NULL;
    return (LCmsghdr *)next;
}

// ---- socket options ----
static int so_name_l2b(int ln) {
    switch (ln) {
    case LX_SO_REUSEADDR: return SO_REUSEADDR; case LX_SO_TYPE: return SO_TYPE; case LX_SO_ERROR: return SO_ERROR;
    case LX_SO_BROADCAST: return SO_BROADCAST; case LX_SO_SNDBUF: return SO_SNDBUF; case LX_SO_RCVBUF: return SO_RCVBUF;
    case LX_SO_KEEPALIVE: return SO_KEEPALIVE; case LX_SO_LINGER: return SO_LINGER; case LX_SO_REUSEPORT: return SO_REUSEPORT;
    case LX_SO_RCVTIMEO: return SO_RCVTIMEO; case LX_SO_SNDTIMEO: return SO_SNDTIMEO;
    default: return -1;
    }
}
static int ip_name_l2b(int ln) {
    switch (ln) {
    case LX_IP_TOS: return IP_TOS; case LX_IP_TTL: return IP_TTL; case LX_IP_MULTICAST_IF: return IP_MULTICAST_IF;
    case LX_IP_MULTICAST_TTL: return IP_MULTICAST_TTL; case LX_IP_MULTICAST_LOOP: return IP_MULTICAST_LOOP;
    case LX_IP_ADD_MEMBERSHIP: return IP_ADD_MEMBERSHIP; case LX_IP_DROP_MEMBERSHIP: return IP_DROP_MEMBERSHIP;
    default: return -1;
    }
}
static int n_setsockopt(int fd, int lvl, int name, const void *v, socklen_t vl) {
    fd = shim_unalias_fd(fd);
    if (vfd_range(fd)) return 0; // buffer sizes and the like have nothing to act on
    int bl, bn;
    if (lvl == LX_SOL_SOCKET) { bl = SOL_SOCKET; bn = so_name_l2b(name); }
    else if (lvl == LX_IPPROTO_IP) { bl = IPPROTO_IP; bn = ip_name_l2b(name); }
    else if (lvl == LX_IPPROTO_TCP) { bl = IPPROTO_TCP; bn = name == LX_TCP_NODELAY ? TCP_NODELAY : -1; }
    else { shim_gap("setsockopt: level %d option %d ignored", lvl, name); return 0; }
    if (bn < 0) { shim_gap("setsockopt: level %d option %d ignored", lvl, name); return 0; } // ignored rather than failing the guest's setup
    int r = setsockopt(fd, bl, bn, v, vl);
    // Buffer sizes are only a request on Linux: too large a number is cut down, never refused. The console
    // refuses a size it cannot give (ENOBUFS), and Valve's code then gives up on the socket (its network test fails
    // before sending anything), so the largest size that works is used instead.
    if (r < 0 && bl == SOL_SOCKET && (bn == SO_SNDBUF || bn == SO_RCVBUF) && vl >= sizeof(int)) {
        int size = *(const int *)v;
        const int asked = size;
        while (r < 0 && size > 16384) { size /= 2; r = setsockopt(fd, bl, bn, &size, sizeof size); }
        int got = 0; socklen_t gl = sizeof got;
        getsockopt(fd, bl, bn, &got, &gl);
        shim_gap("socket buffer of %d bytes not allowed; %s (now %d)", asked, r == 0 ? "a smaller one was set" : "none could be set, ignored", got);
        return 0;
    }
    { char t[64]; snprintf(t, sizeof t, "fd %d level %d option %d value %d", fd, lvl, name, vl >= sizeof(int) ? *(const int *)v : -1); net_note("setsockopt", r, t); }
    if (r < 0) { fixerr(); return -1; }
    return 0;
}
static int n_getsockopt(int fd, int lvl, int name, void *v, socklen_t *vl) {
    fd = shim_unalias_fd(fd);
    int bl, bn;
    if (lvl == LX_SOL_SOCKET) { bl = SOL_SOCKET; bn = so_name_l2b(name); }
    else if (lvl == LX_IPPROTO_IP) { bl = IPPROTO_IP; bn = ip_name_l2b(name); }
    else if (lvl == LX_IPPROTO_TCP) { bl = IPPROTO_TCP; bn = name == LX_TCP_NODELAY ? TCP_NODELAY : -1; }
    else { shim_gap("getsockopt: level %d option %d not supported", lvl, name); errno = 92; return -1; } // ENOPROTOOPT
    if (bn < 0) { shim_gap("getsockopt: level %d option %d not supported", lvl, name); errno = 92; return -1; }
    int r = getsockopt(fd, bl, bn, v, vl);
    if (r < 0) { fixerr(); net_note("getsockopt", -1, "failed"); return -1; }
    if (bl == SOL_SOCKET && bn == SO_ERROR && *vl >= sizeof(int)) {
        *(int *)v = shim_errno_to_linux(*(int *)v);
        char t[32]; snprintf(t, sizeof t, "fd %d", fd);
        net_note("SO_ERROR", -(long)*(int *)v - 0, t); // negative: shows up as a failure with the error
    }
    return 0;
}

// ---- fcntl / ioctl for sockets and files ----
static int n_fcntl(int fd, int cmd, ...) {
    fd = shim_unalias_fd(fd);
    va_list a; va_start(a, cmd); long arg = va_arg(a, long); va_end(a);
    if (vfd_range(fd)) {
        if (cmd == LX_F_GETFL) { const int nb = (int)vfd_ret(vfd_get_nonblock(fd)); return nb < 0 ? -1 : nb ? LX_O_NONBLOCK : 0; }
        if (cmd == LX_F_SETFL) return (int)vfd_ret(vfd_set_nonblock(fd, arg & LX_O_NONBLOCK));
        if (cmd == 0 || cmd == 1030) return (int)vfd_ret(vfd_dup(fd)); // F_DUPFD, F_DUPFD_CLOEXEC
        return 0;
    }
    switch (cmd) {
    case 0: case 1030: { // F_DUPFD, F_DUPFD_CLOEXEC
        const int r = shim_alias_fd(fd);
        char t[48]; snprintf(t, sizeof t, "fd %d -> %d", fd, r);
        if (r < 0) errno = 24; // EMFILE
        net_note("dup", r, t);
        return r;
    }
    case LX_F_GETFD: case LX_F_SETFD: return 0;  // close-on-exec has no meaning here (close-on-exec has no meaning here)
    case LX_F_GETFL: { int f = fcntl(fd, F_GETFL, 0); if (f < 0) { fixerr(); return -1; } return (f & O_NONBLOCK) ? LX_O_NONBLOCK : 0; }
    case LX_F_SETFL: { int f = fcntl(fd, F_GETFL, 0); if (f < 0) { fixerr(); return -1; }
              f = (arg & LX_O_NONBLOCK) ? (f | O_NONBLOCK) : (f & ~O_NONBLOCK);
              forget_nonblock(fd);
              return RET(fcntl(fd, F_SETFL, f)); }
    default: shim_gap("fcntl: command %d not supported", cmd); errno = 22; return -1;
    }
}
static int n_ioctl(int fd, unsigned long req, ...) {
    fd = shim_unalias_fd(fd);
    va_list a; va_start(a, req); int *p = va_arg(a, int *); va_end(a);
    if (req == LX_FIONBIO && vfd_range(fd)) return (int)vfd_ret(vfd_set_nonblock(fd, p && *p));
    if (req == LX_FIONBIO) {
        int f = fcntl(fd, F_GETFL, 0);
        if (f < 0) { fixerr(); return -1; }
        f = (p && *p) ? (f | O_NONBLOCK) : (f & ~O_NONBLOCK);
        forget_nonblock(fd);
        return RET(fcntl(fd, F_SETFL, f));
    }
    shim_gap("ioctl: request 0x%lx not supported", req);
    errno = 25; return -1; // ENOTTY
}

// ---- poll / select ----
static int n_poll(struct pollfd *fds, nfds_t n, int timeout) {
    for (nfds_t i = 0; i < n; i++)
        if (vfd_range(fds[i].fd)) return shim_vfd_poll((VfdPollfd *)fds, n, timeout);
    // Copies of a descriptor are polled through the original.
    struct pollfd real[64];
    struct pollfd *use = fds;
    if (n <= 64) {
        for (nfds_t i = 0; i < n; i++) { real[i] = fds[i]; real[i].fd = shim_unalias_fd(fds[i].fd); }
        use = real;
    }
    const uint64_t pt0 = g_shim_trace ? armTicksToNs(armGetSystemTick()) : 0;
    const int r = RET(poll(use, n, timeout));
    if (g_shim_trace) { g_poll_calls++; g_poll_ns += armTicksToNs(armGetSystemTick()) - pt0; }
    if (use == real) for (nfds_t i = 0; i < n; i++) fds[i].revents = real[i].revents;
    if (n) { char t[48]; snprintf(t, sizeof t, "fd %d events %x got %x timeout %d", fds[0].fd, fds[0].events, fds[0].revents, timeout); net_note("poll", r, t); }
    return r;
}
static int n_ppoll(struct pollfd *fds, nfds_t n, const struct timespec *ts, const void *mask) {
    (void)mask;
    int ms = ts ? (int)(ts->tv_sec * 1000 + ts->tv_nsec / 1000000) : -1;
    return n_poll(fds, n, ms);
}
// Linux fd_set is 1024 bits of unsigned long; the host's is smaller.
#define L_FDBITS 64
// select() over a set that includes virtual descriptors, done with vfd_poll.
static int n_select_virtual(int nfds, uint64_t *r, uint64_t *w, uint64_t *x, struct timeval *tv) {
    VfdPollfd fds[128];
    unsigned n = 0;
    if (nfds > 1024) { errno = 22; return -1; }
    for (int fd = 0; fd < nfds; fd++) {
        const uint64_t m = 1ull << (fd % L_FDBITS);
        const size_t i = fd / L_FDBITS;
        const short ev = (short)(((r && (r[i] & m)) ? LX_POLLIN : 0) | ((w && (w[i] & m)) ? LX_POLLOUT : 0));
        if (!ev) continue;
        if (n == 128) { errno = 22; return -1; }
        fds[n++] = (VfdPollfd){ fd, ev, 0 };
    }
    const int ms = tv ? (int)(tv->tv_sec * 1000 + (tv->tv_usec + 999) / 1000) : -1;
    if (shim_vfd_poll(fds, n, ms) < 0) return -1;
    for (int i = 0; i < nfds / L_FDBITS + (nfds % L_FDBITS != 0); i++) {
        if (r) r[i] = 0;
        if (w) w[i] = 0;
        if (x) x[i] = 0;
    }
    int count = 0;
    for (unsigned k = 0; k < n; k++) {
        const int fd = fds[k].fd;
        const uint64_t m = 1ull << (fd % L_FDBITS);
        const size_t i = fd / L_FDBITS;
        if (r && (fds[k].events & LX_POLLIN) && (fds[k].revents & (LX_POLLIN | LX_POLLHUP | LX_POLLERR))) { r[i] |= m; count++; }
        if (w && (fds[k].events & LX_POLLOUT) && (fds[k].revents & (LX_POLLOUT | LX_POLLERR))) { w[i] |= m; count++; }
    }
    return count;
}
static int n_select(int nfds, uint64_t *r, uint64_t *w, uint64_t *x, struct timeval *tv) {
    for (int fd = VFD_BASE; fd < nfds && fd < VFD_BASE + VFD_COUNT; fd++) {
        const uint64_t m = 1ull << (fd % L_FDBITS);
        const size_t i = fd / L_FDBITS;
        if ((r && (r[i] & m)) || (w && (w[i] & m))) return n_select_virtual(nfds, r, w, x, tv);
    }
    if (nfds > FD_SETSIZE) { errno = 22; return -1; }
    fd_set hr, hw, hx;
    FD_ZERO(&hr); FD_ZERO(&hw); FD_ZERO(&hx);
    for (int fd = 0; fd < nfds; fd++) {
        uint64_t m = 1ull << (fd % L_FDBITS); size_t i = fd / L_FDBITS;
        if (r && (r[i] & m)) FD_SET(fd, &hr);
        if (w && (w[i] & m)) FD_SET(fd, &hw);
        if (x && (x[i] & m)) FD_SET(fd, &hx);
    }
    int rc = select(nfds, r ? &hr : NULL, w ? &hw : NULL, x ? &hx : NULL, tv);
    if (rc < 0) { fixerr(); return -1; }
    for (int fd = 0; fd < nfds; fd++) {
        uint64_t m = 1ull << (fd % L_FDBITS); size_t i = fd / L_FDBITS;
        if (r) { if (FD_ISSET(fd, &hr)) r[i] |= m; else r[i] &= ~m; }
        if (w) { if (FD_ISSET(fd, &hw)) w[i] |= m; else w[i] &= ~m; }
        if (x) { if (FD_ISSET(fd, &hx)) x[i] |= m; else x[i] &= ~m; }
    }
    return rc;
}
// fortified FD_* helpers operate purely on guest memory
static void n_fd_set_chk(int fd, uint64_t *s, size_t sz) { if (fd < 0 || (size_t)fd >= sz * 8) return; s[fd / 64] |= 1ull << (fd % 64); }
static void n_fd_clr_chk(int fd, uint64_t *s, size_t sz) { if (fd < 0 || (size_t)fd >= sz * 8) return; s[fd / 64] &= ~(1ull << (fd % 64)); }
static int n_fd_isset_chk(int fd, const uint64_t *s, size_t sz) { if (fd < 0 || (size_t)fd >= sz * 8) return 0; return (s[fd / 64] >> (fd % 64)) & 1; }

// ---- name resolution ----
static int aiflags_l2b(int f) {
    int r = 0;
    if (f & B_AI_PASSIVE) r |= AI_PASSIVE;
    if (f & B_AI_CANONNAME) r |= AI_CANONNAME;
    if (f & B_AI_NUMERICHOST) r |= AI_NUMERICHOST;
    if (f & B_AI_NUMERICSERV) r |= AI_NUMERICSERV;
    return r;
}
static int eai_b2l(int e) {
    if (e == 0) return 0;
    switch (e) {
    case EAI_AGAIN: return B_EAI_AGAIN; case EAI_FAIL: return B_EAI_FAIL; case EAI_FAMILY: return B_EAI_FAMILY;
    case EAI_SERVICE: return B_EAI_SERVICE; case EAI_MEMORY: return B_EAI_MEMORY; case EAI_BADFLAGS: return B_EAI_BADFLAGS;
    default: return B_EAI_NONAME;
    }
}
static int n_getaddrinfo(const char *node, const char *serv, const LAddrinfo *lh, LAddrinfo **out) {
    struct addrinfo hints, *res = NULL, *p;
    memset(&hints, 0, sizeof hints);
    if (lh) {
        hints.ai_flags = aiflags_l2b(lh->ai_flags);
        int fam = dom_l2b(lh->ai_family);
        if (fam < 0) return B_EAI_FAMILY;
        hints.ai_family = fam; hints.ai_socktype = lh->ai_socktype; hints.ai_protocol = lh->ai_protocol;
    }
    int rc = getaddrinfo(node, serv, &hints, &res);
    net_note("getaddrinfo", rc ? -rc : 0, node ? node : "(none)");
    if (rc) return eai_b2l(rc);
    LAddrinfo *head = NULL, **tail = &head;
    for (p = res; p; p = p->ai_next) {
        if (p->ai_family != AF_INET) continue;
        size_t cn = p->ai_canonname ? strlen(p->ai_canonname) + 1 : 0;
        LAddrinfo *n = calloc(1, sizeof *n + 32 + cn);
        if (!n) { freeaddrinfo(res); return B_EAI_MEMORY; }
        socklen_t al = 32;
        n->ai_addr = (struct sockaddr *)(n + 1);
        sa_b2l(p->ai_addr, n->ai_addr, &al);
        n->ai_addrlen = al;
        n->ai_flags = 0; n->ai_family = dom_b2l(p->ai_family); n->ai_socktype = p->ai_socktype; n->ai_protocol = p->ai_protocol;
        if (cn) { n->ai_canonname = (char *)(n + 1) + 32; memcpy(n->ai_canonname, p->ai_canonname, cn); }
        *tail = n; tail = &n->ai_next;
    }
    freeaddrinfo(res);
    if (!head) return B_EAI_NONAME;
    *out = head;
    return 0;
}
static void n_freeaddrinfo(LAddrinfo *a) { while (a) { LAddrinfo *n = a->ai_next; free(a); a = n; } }
static const char *n_gai_strerror(int e) {
    switch (e) {
    case 0: return "Success"; case B_EAI_BADFLAGS: return "Bad value for ai_flags";
    case B_EAI_NONAME: return "Name or service not known"; case B_EAI_AGAIN: return "Temporary failure in name resolution";
    case B_EAI_FAIL: return "Non-recoverable failure in name resolution"; case B_EAI_FAMILY: return "ai_family not supported";
    case B_EAI_SERVICE: return "Servname not supported for ai_socktype"; case B_EAI_MEMORY: return "Memory allocation failure";
    default: return "Unknown error";
    }
}
static int n_getnameinfo(const void *sa, socklen_t sl, char *host, socklen_t hl, char *serv, socklen_t svl, int flags) {
    if (flags & B_NI_NAMEREQD) return B_EAI_NONAME; // no reverse DNS
    struct sockaddr_storage b; socklen_t bl;
    if (sa_l2b(sa, sl, &b, &bl)) return B_EAI_FAMILY;
    char h[64] = "";
    uint16_t port;
    port = ((struct sockaddr_in *)&b)->sin_port;
    inet_ntop(AF_INET, &((struct sockaddr_in *)&b)->sin_addr, h, sizeof h);
    if (host && hl) snprintf(host, hl, "%s", h);
    if (serv && svl) snprintf(serv, svl, "%u", ntohs(port));
    return 0;
}
static const char *n_inet_ntop(int af, const void *src, char *dst, socklen_t sz) {
    int a = dom_l2b(af);
    if (a != AF_INET) { errno = 97; return NULL; }
    return inet_ntop(a, src, dst, sz);
}
// A textual IPv6 address into 16 bytes: 1 if it is one, 0 if not. The system's own function does not know the
// family, and answering "error" (-1, which counts as true) makes curl take every host name for an IPv6 address
// and leave the server name out of the TLS hello, which the server then turns away.
static int pton6(const char *s, uint8_t out[16]) {
    uint16_t head[8], tail[8];
    int nh = 0, nt = 0;
    bool gap = false;
    if (s[0] == ':' && s[1] != ':') return 0;
    while (*s) {
        if (s[0] == ':' && s[1] == ':') { if (gap) return 0; gap = true; s += 2; if (!*s) break; continue; }
        if (!isxdigit((unsigned char)*s)) return 0;
        unsigned v = 0; int digits = 0;
        while (isxdigit((unsigned char)*s) && digits < 4) { v = v * 16 + (unsigned)(isdigit((unsigned char)*s) ? *s - '0' : (tolower((unsigned char)*s) - 'a' + 10)); s++; digits++; }
        if (digits == 0 || isxdigit((unsigned char)*s)) return 0;
        if (nh + nt >= 8) return 0;
        if (gap) tail[nt++] = (uint16_t)v; else head[nh++] = (uint16_t)v;
        if (*s == ':' && s[1] != ':') { s++; if (!*s) return 0; }
        else if (*s && *s != ':') return 0;
    }
    if (!gap && nh != 8) return 0;
    if (gap && nh + nt > 7) return 0;
    uint16_t all[8] = { 0 };
    for (int i = 0; i < nh; i++) all[i] = head[i];
    for (int i = 0; i < nt; i++) all[8 - nt + i] = tail[i];
    for (int i = 0; i < 8; i++) { out[i * 2] = (uint8_t)(all[i] >> 8); out[i * 2 + 1] = (uint8_t)all[i]; }
    return 1;
}
static int n_inet_pton(int af, const char *src, void *dst) {
    if (af == LX_AF_INET6) return pton6(src, dst);
    int a = dom_l2b(af);
    if (a != AF_INET) { errno = 97; return -1; }
    return inet_pton(a, src, dst);
}
static unsigned n_if_nametoindex(const char *n) { (void)n; errno = 19; return 0; }
static char *n_if_indextoname(unsigned i, char *n) { (void)i; (void)n; errno = 6; return NULL; }

const ShimSym g_shim_net[] = {
    SHIM_AS("socket", n_socket), SHIM_AS("bind", n_bind), SHIM_AS("connect", n_connect), SHIM_AS("listen", n_listen),
    SHIM_AS("accept", n_accept), SHIM_AS("accept4", n_accept4), SHIM_AS("getsockname", n_getsockname),
    SHIM_AS("getpeername", n_getpeername), SHIM_AS("send", n_send), SHIM_AS("recv", n_recv), SHIM_AS("sendto", n_sendto),
    SHIM_AS("recvfrom", n_recvfrom), SHIM_AS("sendmsg", n_sendmsg), SHIM_AS("recvmsg", n_recvmsg),
    SHIM_AS("__cmsg_nxthdr", n_cmsg_nxthdr), SHIM_AS("setsockopt", n_setsockopt), SHIM_AS("getsockopt", n_getsockopt),
    SHIM_AS("fcntl", n_fcntl), SHIM_AS("ioctl", n_ioctl), SHIM_AS("poll", n_poll), SHIM_AS("ppoll", n_ppoll),
    SHIM_AS("select", n_select), SHIM_AS("__FD_SET_chk", n_fd_set_chk), SHIM_AS("__FD_CLR_chk", n_fd_clr_chk),
    SHIM_AS("__FD_ISSET_chk", n_fd_isset_chk), SHIM_AS("getaddrinfo", n_getaddrinfo),
    SHIM_AS("freeaddrinfo", n_freeaddrinfo), SHIM_AS("gai_strerror", n_gai_strerror),
    SHIM_AS("getnameinfo", n_getnameinfo), SHIM_AS("gethostbyname", gethostbyname), SHIM_AS("inet_ntop", n_inet_ntop),
    SHIM_AS("inet_pton", n_inet_pton), SHIM_AS("if_nametoindex", n_if_nametoindex),
    SHIM_AS("if_indextoname", n_if_indextoname),
};
const size_t g_shim_net_count = sizeof g_shim_net / sizeof g_shim_net[0];
