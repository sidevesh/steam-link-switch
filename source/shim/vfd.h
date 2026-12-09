// Linux pipe, socketpair, eventfd and epoll, which Horizon lacks, in user space.
//
// Virtual descriptors live in their own number range (below FD_SETSIZE, so select() works) and can be
// waited on together with real sockets. Constants and layouts are Linux's, as the guest sees them.
// Functions return >= 0, or the negated Linux errno.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VFD_BASE 768
#define VFD_COUNT 256

typedef struct { int fd; short events, revents; } VfdPollfd;
typedef struct { uint32_t events, pad; uint64_t data; } VfdEpollEvent; // 16 bytes on aarch64
// Wait on real descriptors only. Returns the number ready, or -errno.
typedef int (*VfdPollFn)(VfdPollfd *fds, unsigned n, int timeout_ms);

static inline bool vfd_range(int fd) { return fd >= VFD_BASE && fd < VFD_BASE + VFD_COUNT; }

int vfd_pipe(int fds[2], bool nonblock);
int vfd_socketpair(bool datagram, bool nonblock, int fds[2]);
int vfd_eventfd(uint64_t initial, bool nonblock, bool semaphore);
int vfd_epoll_create(void);
int vfd_dup(int fd);
long vfd_read(int fd, void *buf, size_t n);
long vfd_write(int fd, const void *buf, size_t n);
int vfd_close(int fd);
int vfd_get_nonblock(int fd);
int vfd_set_nonblock(int fd, bool nonblock);
int vfd_epoll_ctl(int epfd, int op, int fd, const VfdEpollEvent *event);
int vfd_epoll_wait(int epfd, VfdEpollEvent *out, int max, int timeout_ms, VfdPollFn real);
int vfd_poll(VfdPollfd *fds, unsigned n, int timeout_ms, VfdPollFn real);
void vfd_forget(int real_fd); // a real descriptor was closed: drop it from epoll sets
