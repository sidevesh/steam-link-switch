// source/shim/vfd.c against Linux behaviour, mixing virtual descriptors with a real socket.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "shim/vfd.h"

static int g_fail;
#define CHECK(label, c) do { if (c) printf("ok   %s\n", label); else { printf("FAIL %s (line %d)\n", label, __LINE__); g_fail++; } } while (0)
static int real_poll(VfdPollfd *f, unsigned n, int ms) { return poll((struct pollfd *)f, n, ms); }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

static void *write_later(void *fd) {
    usleep(30000);
    uint64_t one = 1;
    vfd_write((int)(long)fd, &one, 8);
    return NULL;
}

int main(void) {
    char buf[256];
    int p[2];
    CHECK("pipe", vfd_pipe(p, true) == 0 && vfd_range(p[0]) && vfd_range(p[1]) && p[1] < 1024);
    CHECK("empty non-blocking read says try again", vfd_read(p[0], buf, 10) == -11);
    CHECK("write then partial reads", vfd_write(p[1], "hello", 5) == 5 && vfd_read(p[0], buf, 2) == 2 && vfd_read(p[0], buf + 2, 10) == 3 && !memcmp(buf, "hello", 5));
    CHECK("wrong direction refused", vfd_read(p[1], buf, 1) < 0 && vfd_write(p[0], "x", 1) < 0);
    static char big[70000];
    CHECK("full pipe: partial write then try again", vfd_write(p[1], big, sizeof big) == 65536 && vfd_write(p[1], big, 1) == -11);
    CHECK("drain", vfd_read(p[0], big, sizeof big) == 65536);
    vfd_close(p[1]);
    CHECK("closed writer reads end of file", vfd_read(p[0], buf, 1) == 0);
    vfd_close(p[0]);
    CHECK("pipe write with no reader", vfd_pipe(p, true) == 0 && vfd_close(p[0]) == 0 && vfd_write(p[1], "x", 1) == -32);
    vfd_close(p[1]);

    int s[2];
    CHECK("datagram socketpair keeps message boundaries", vfd_socketpair(true, true, s) == 0 &&
          vfd_write(s[0], "abc", 3) == 3 && vfd_write(s[0], "defgh", 5) == 5 &&
          vfd_read(s[1], buf, 100) == 3 && vfd_read(s[1], buf, 2) == 2 && !memcmp(buf, "de", 2) && vfd_read(s[1], buf, 100) == -11);
    CHECK("socketpair is two-way", vfd_write(s[1], "back", 4) == 4 && vfd_read(s[0], buf, 100) == 4);
    vfd_close(s[0]);
    CHECK("peer closed is end of file", vfd_read(s[1], buf, 4) == 0);
    vfd_close(s[1]);

    int e = vfd_eventfd(2, true, false);
    uint64_t v = 3;
    CHECK("eventfd adds and resets", vfd_write(e, &v, 8) == 8 && vfd_read(e, &v, 8) == 8 && v == 5 && vfd_read(e, &v, 8) == -11);

    // a real UDP socket next to virtual descriptors
    int udp = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t al = sizeof a;
    bind(udp, (struct sockaddr *)&a, sizeof a);
    getsockname(udp, (struct sockaddr *)&a, &al);

    VfdPollfd f[2] = { { e, POLLIN, 0 }, { udp, POLLIN, 0 } };
    double t = now();
    CHECK("poll times out", vfd_poll(f, 2, 60, real_poll) == 0 && now() - t >= 55 && now() - t < 200);
    pthread_t th;
    pthread_create(&th, NULL, write_later, (void *)(long)e);
    t = now();
    CHECK("poll wakes on the virtual one", vfd_poll(f, 2, 2000, real_poll) == 1 && (f[0].revents & POLLIN) && !f[1].revents && now() - t < 200);
    pthread_join(th, NULL);
    vfd_read(e, &v, 8);
    sendto(udp, "x", 1, 0, (struct sockaddr *)&a, sizeof a);
    CHECK("poll wakes on the real one", vfd_poll(f, 2, 2000, real_poll) == 1 && (f[1].revents & POLLIN) && !f[0].revents);
    recv(udp, buf, 10, 0);
    pthread_create(&th, NULL, write_later, (void *)(long)e);
    CHECK("virtual-only poll with no timeout wakes", vfd_poll(f, 1, -1, real_poll) == 1);
    pthread_join(th, NULL);
    vfd_read(e, &v, 8);

    int ep = vfd_epoll_create();
    VfdEpollEvent ev = { 1 /*IN*/, 0, 111 }, out[8];
    CHECK("epoll add", vfd_epoll_ctl(ep, 1, e, &ev) == 0);
    ev.data = 222;
    CHECK("epoll add real socket", vfd_epoll_ctl(ep, 1, udp, &ev) == 0);
    CHECK("adding twice is an error", vfd_epoll_ctl(ep, 1, udp, &ev) == -17);
    CHECK("nothing ready", vfd_epoll_wait(ep, out, 8, 30, real_poll) == 0);
    sendto(udp, "y", 1, 0, (struct sockaddr *)&a, sizeof a);
    CHECK("real socket reported with its data", vfd_epoll_wait(ep, out, 8, 1000, real_poll) == 1 && out[0].data == 222 && (out[0].events & 1));
    CHECK("level triggered: still reported", vfd_epoll_wait(ep, out, 8, 0, real_poll) == 1);
    recv(udp, buf, 10, 0);
    pthread_create(&th, NULL, write_later, (void *)(long)e);
    CHECK("epoll wakes on eventfd from another thread", vfd_epoll_wait(ep, out, 8, -1, real_poll) == 1 && out[0].data == 111);
    pthread_join(th, NULL);
    vfd_read(e, &v, 8);

    ev = (VfdEpollEvent){ 4 /*OUT*/ | (1u << 31) /*ET*/, 0, 333 };
    CHECK("modify", vfd_epoll_ctl(ep, 3, e, &ev) == 0);
    CHECK("edge-triggered writable reported once", vfd_epoll_wait(ep, out, 8, 100, real_poll) == 1 && out[0].data == 333);
    t = now();
    CHECK("and not again", vfd_epoll_wait(ep, out, 8, 50, real_poll) == 0 && now() - t >= 45);
    ev = (VfdEpollEvent){ 1 | (1u << 30) /*ONESHOT*/, 0, 444 };
    v = 1;
    vfd_epoll_ctl(ep, 3, e, &ev);
    vfd_write(e, &v, 8);
    CHECK("one-shot fires once", vfd_epoll_wait(ep, out, 8, 100, real_poll) == 1 && vfd_epoll_wait(ep, out, 8, 30, real_poll) == 0);
    CHECK("delete", vfd_epoll_ctl(ep, 2, e, NULL) == 0 && vfd_epoll_ctl(ep, 2, e, NULL) == -2);
    close(udp);
    vfd_forget(udp);
    CHECK("closed real socket leaves the set", vfd_epoll_wait(ep, out, 8, 20, real_poll) == 0 && vfd_epoll_ctl(ep, 2, udp, NULL) == -2);

    int d = vfd_dup(e);
    vfd_close(e);
    v = 9;
    CHECK("dup keeps the object alive", d >= 0 && vfd_write(d, &v, 8) == 8 && vfd_read(d, &v, 8) == 8);
    CHECK("closed descriptor is bad", vfd_read(e, &v, 8) == -9);
    vfd_close(d);
    vfd_close(ep);
    int made = 0, pp[2];
    while (vfd_pipe(pp, true) == 0 && made < 1000) made++;
    CHECK("running out of descriptors is reported, not fatal", made == 128);
    printf("pipes and epoll: %s (%d failures)\n", g_fail ? "FAILED" : "ALL PASSED", g_fail);
    return g_fail != 0;
}
