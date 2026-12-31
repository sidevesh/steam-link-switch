// pipe, socketpair, eventfd and epoll for the guest libraries, on vfd.c.
#include <time.h>
#include <errno.h>
#include <poll.h>
#include <stdint.h>

#include "guest_abi.h"
#include "shim.h"
#include "vfd.h"

extern int shim_errno_to_linux(int e);

_Static_assert(sizeof(VfdPollfd) == sizeof(struct pollfd), "pollfd layout");

static long ret(long r) { // vfd result -> libc convention, errno already in Linux numbering
    if (r < 0) { errno = (int)-r; return -1; }
    return r;
}

extern unsigned long g_poll_calls, g_poll_ns;
static uint64_t mono_ns(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec; }
static int real_poll(VfdPollfd *fds, unsigned n, int timeout_ms) {
    struct pollfd real[128];
    if (n > 128) { errno = 22; return -22; }
    for (unsigned i = 0; i < n; i++) { real[i] = *(struct pollfd *)&fds[i]; real[i].fd = shim_unalias_fd(fds[i].fd); }
    const uint64_t t0 = g_shim_trace ? mono_ns() : 0;
    const int r = poll(real, n, timeout_ms);
    if (g_shim_trace && timeout_ms <= 2) { g_poll_calls++; g_poll_ns += mono_ns() - t0; }
    for (unsigned i = 0; i < n; i++) fds[i].revents = real[i].revents;
    return r < 0 ? -shim_errno_to_linux(errno) : r;
}

int shim_vfd_poll(VfdPollfd *fds, unsigned n, int timeout_ms) { return (int)ret(vfd_poll(fds, n, timeout_ms, real_poll)); }

static int b_pipe2(int fds[2], int flags) { return (int)ret(vfd_pipe(fds, flags & LX_O_NONBLOCK)); }
static int b_pipe(int fds[2]) { return b_pipe2(fds, 0); }
static int b_dup(int fd) {
    if (vfd_range(fd)) return (int)ret(vfd_dup(fd));
    errno = 38;
    return -1;
}
static int b_eventfd(unsigned initial, int flags) {
    return (int)ret(vfd_eventfd(initial, flags & LX_O_NONBLOCK, flags & 1 /* EFD_SEMAPHORE */));
}
static int b_eventfd_read(int fd, uint64_t *value) { return ret(vfd_read(fd, value, 8)) == 8 ? 0 : -1; }
static int b_eventfd_write(int fd, uint64_t value) { return ret(vfd_write(fd, &value, 8)) == 8 ? 0 : -1; }
static int b_epoll_create1(int flags) { (void)flags; return (int)ret(vfd_epoll_create()); }
static int b_epoll_create(int size) {
    if (size <= 0) { errno = 22; return -1; }
    return b_epoll_create1(0);
}
static int b_epoll_ctl(int epfd, int op, int fd, VfdEpollEvent *ev) {
    const int r = (int)ret(vfd_epoll_ctl(epfd, op, fd, ev));
    if (g_shim_trace) shim_gap("epoll_ctl epfd %d op %d fd %d events %x -> %d", epfd, op, fd, ev ? ev->events : 0, r);
    return r;
}
static int b_epoll_wait(int epfd, VfdEpollEvent *out, int max, int timeout_ms) {
    const int r = (int)ret(vfd_epoll_wait(epfd, out, max, timeout_ms, real_poll));
    if (g_shim_trace) shim_gap("epoll_wait epfd %d (timeout %d ms) -> %d%s", epfd, timeout_ms, r, r > 0 ? " ready" : "");
    return r;
}
static int b_socketpair(int domain, int type, int protocol, int fds[2]) {
    (void)protocol;
    if (domain != 1 /* AF_UNIX */) { errno = 95; return -1; } // EOPNOTSUPP, as on Linux
    const int kind = type & LX_SOCK_TYPE_MASK;
    return (int)ret(vfd_socketpair(kind != LX_SOCK_STREAM, type & LX_SOCK_NONBLOCK, fds));
}

const ShimSym g_shim_vfd[] = {
    SHIM_AS("pipe", b_pipe), SHIM_AS("pipe2", b_pipe2), SHIM_AS("dup", b_dup), SHIM_AS("socketpair", b_socketpair),
    SHIM_AS("eventfd", b_eventfd), SHIM_AS("eventfd_read", b_eventfd_read), SHIM_AS("eventfd_write", b_eventfd_write),
    SHIM_AS("epoll_create", b_epoll_create), SHIM_AS("epoll_create1", b_epoll_create1),
    SHIM_AS("epoll_ctl", b_epoll_ctl), SHIM_AS("epoll_wait", b_epoll_wait),
};
const size_t g_shim_vfd_count = sizeof g_shim_vfd / sizeof g_shim_vfd[0];
