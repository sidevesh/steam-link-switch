#include "vfd.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { E_PERM = 1, E_NOENT = 2, E_BADF = 9, E_AGAIN = 11, E_NOMEM = 12, E_EXIST = 17, E_INVAL = 22, E_MFILE = 24, E_PIPE = 32 };
enum { IN = 1, OUT = 4, ERR = 8, HUP = 0x10, NVAL = 0x20 };
#define EP_ONESHOT (1u << 30)
#define EP_EDGE (1u << 31)

#define CAP 65536
typedef struct { // one direction of a pipe or socket pair
    uint8_t data[CAP];
    size_t head, len;
    int readers, writers;
    bool datagram;
} Channel;

typedef struct { int fd; uint32_t events; uint64_t data; bool out_reported, disabled; } Interest;

typedef enum { O_END, O_EVENT, O_EPOLL } Type;
typedef struct {
    Type type;
    int refs;
    bool nonblock;
    Channel *rx, *tx;          // O_END (either may be NULL for a pipe end)
    uint64_t count;            // O_EVENT
    bool semaphore;
    Interest *set;             // O_EPOLL
    int nset, capset;
} Object;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_changed = PTHREAD_COND_INITIALIZER; // anything became readable or writable
static Object *g_fd[VFD_COUNT];

static Object *get(int fd) { return vfd_range(fd) ? g_fd[fd - VFD_BASE] : NULL; }

static int install(Object *o) { // g_lock held
    for (int i = 0; i < VFD_COUNT; i++)
        if (!g_fd[i]) { g_fd[i] = o; o->refs++; return VFD_BASE + i; }
    return -E_MFILE;
}

static void channel_drop(Channel *c, bool reader) {
    if (!c) return;
    if (reader) c->readers--; else c->writers--;
    if (!c->readers && !c->writers) free(c);
}

static void destroy(Object *o) {
    channel_drop(o->rx, true);
    channel_drop(o->tx, false);
    free(o->set);
    free(o);
}

static Object *new_end(Channel *rx, Channel *tx, bool nonblock) {
    Object *o = calloc(1, sizeof *o);
    if (!o) return NULL;
    o->type = O_END;
    o->nonblock = nonblock;
    o->rx = rx;
    o->tx = tx;
    if (rx) rx->readers++;
    if (tx) tx->writers++;
    return o;
}

int vfd_pipe(int fds[2], bool nonblock) {
    Channel *c = calloc(1, sizeof *c);
    if (!c) return -E_NOMEM;
    Object *reader = new_end(c, NULL, nonblock), *writer = new_end(NULL, c, nonblock);
    int r = -E_NOMEM;
    if (reader && writer) {
        pthread_mutex_lock(&g_lock);
        fds[0] = install(reader);
        fds[1] = fds[0] < 0 ? -E_MFILE : install(writer);
        r = fds[1] < 0 ? -E_MFILE : 0;
        if (r && fds[0] >= 0) g_fd[fds[0] - VFD_BASE] = NULL;
        pthread_mutex_unlock(&g_lock);
    }
    if (r) {
        const bool owned = reader || writer; // destroying the ends frees the channel
        if (reader) destroy(reader);
        if (writer) destroy(writer);
        if (!owned) free(c);
    }
    return r;
}

int vfd_socketpair(bool datagram, bool nonblock, int fds[2]) {
    Channel *a = calloc(1, sizeof *a), *b = calloc(1, sizeof *b);
    if (!a || !b) { free(a); free(b); return -E_NOMEM; }
    a->datagram = b->datagram = datagram;
    // end 0 reads a and writes b; end 1 reads b and writes a
    Object *x = new_end(a, b, nonblock), *y = new_end(b, a, nonblock);
    int r = -E_NOMEM;
    if (x && y) {
        pthread_mutex_lock(&g_lock);
        fds[0] = install(x);
        fds[1] = fds[0] < 0 ? -E_MFILE : install(y);
        r = fds[1] < 0 ? -E_MFILE : 0;
        if (r && fds[0] >= 0) g_fd[fds[0] - VFD_BASE] = NULL;
        pthread_mutex_unlock(&g_lock);
    }
    if (r) { if (x) destroy(x); if (y) destroy(y); }
    return r;
}

static int single(Object *o) {
    pthread_mutex_lock(&g_lock);
    const int fd = install(o);
    pthread_mutex_unlock(&g_lock);
    if (fd < 0) destroy(o);
    return fd;
}

int vfd_eventfd(uint64_t initial, bool nonblock, bool semaphore) {
    Object *o = calloc(1, sizeof *o);
    if (!o) return -E_NOMEM;
    o->type = O_EVENT;
    o->count = initial;
    o->nonblock = nonblock;
    o->semaphore = semaphore;
    return single(o);
}

int vfd_epoll_create(void) {
    Object *o = calloc(1, sizeof *o);
    if (!o) return -E_NOMEM;
    o->type = O_EPOLL;
    return single(o);
}

int vfd_dup(int fd) {
    pthread_mutex_lock(&g_lock);
    Object *o = get(fd);
    const int r = o ? install(o) : -E_BADF;
    pthread_mutex_unlock(&g_lock);
    return r;
}

static void forget_locked(int fd) {
    for (int i = 0; i < VFD_COUNT; i++) {
        Object *o = g_fd[i];
        if (!o || o->type != O_EPOLL) continue;
        for (int k = 0; k < o->nset; k++)
            if (o->set[k].fd == fd) { o->set[k] = o->set[--o->nset]; break; }
    }
}

void vfd_forget(int fd) {
    pthread_mutex_lock(&g_lock);
    forget_locked(fd);
    pthread_cond_broadcast(&g_changed);
    pthread_mutex_unlock(&g_lock);
}

int vfd_close(int fd) {
    pthread_mutex_lock(&g_lock);
    Object *o = get(fd);
    if (!o) { pthread_mutex_unlock(&g_lock); return -E_BADF; }
    g_fd[fd - VFD_BASE] = NULL;
    forget_locked(fd);
    if (--o->refs == 0) destroy(o);
    pthread_cond_broadcast(&g_changed);
    pthread_mutex_unlock(&g_lock);
    return 0;
}

int vfd_get_nonblock(int fd) {
    pthread_mutex_lock(&g_lock);
    Object *o = get(fd);
    const int r = o ? o->nonblock : -E_BADF;
    pthread_mutex_unlock(&g_lock);
    return r;
}

int vfd_set_nonblock(int fd, bool nonblock) {
    pthread_mutex_lock(&g_lock);
    Object *o = get(fd);
    if (o) o->nonblock = nonblock;
    pthread_mutex_unlock(&g_lock);
    return o ? 0 : -E_BADF;
}

static void ring_put(Channel *c, const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) c->data[(c->head + c->len + i) % CAP] = p[i];
    c->len += n;
}
static void ring_take(Channel *c, uint8_t *p, size_t n) { // p may be NULL to discard
    for (size_t i = 0; p && i < n; i++) p[i] = c->data[(c->head + i) % CAP];
    c->head = (c->head + n) % CAP;
    c->len -= n;
}

long vfd_read(int fd, void *buf, size_t n) {
    long r;
    pthread_mutex_lock(&g_lock);
    for (;;) {
        Object *o = get(fd);
        if (!o) { r = -E_BADF; break; }
        if (o->type == O_EVENT) {
            if (n < 8) { r = -E_INVAL; break; }
            if (o->count) {
                const uint64_t v = o->semaphore ? 1 : o->count;
                o->count -= v;
                memcpy(buf, &v, 8);
                r = 8;
                break;
            }
        } else if (o->type == O_END && o->rx) {
            Channel *c = o->rx;
            if (c->len) {
                if (c->datagram) { // one message per read, the rest of it is discarded
                    uint32_t size;
                    ring_take(c, (uint8_t *)&size, sizeof size);
                    const size_t take = size < n ? size : n;
                    ring_take(c, buf, take);
                    ring_take(c, NULL, size - take);
                    r = (long)take;
                } else {
                    const size_t take = c->len < n ? c->len : n;
                    ring_take(c, buf, take);
                    r = (long)take;
                }
                break;
            }
            if (!c->writers) { r = 0; break; }
        } else {
            r = -E_INVAL;
            break;
        }
        if (o->nonblock) { r = -E_AGAIN; break; }
        pthread_cond_wait(&g_changed, &g_lock);
    }
    pthread_cond_broadcast(&g_changed);
    pthread_mutex_unlock(&g_lock);
    return r;
}

long vfd_write(int fd, const void *buf, size_t n) {
    long r;
    pthread_mutex_lock(&g_lock);
    for (;;) {
        Object *o = get(fd);
        if (!o) { r = -E_BADF; break; }
        if (o->type == O_EVENT) {
            if (n < 8) { r = -E_INVAL; break; }
            uint64_t v;
            memcpy(&v, buf, 8);
            if (v == UINT64_MAX) { r = -E_INVAL; break; }
            if (o->count < UINT64_MAX - v) { o->count += v; r = 8; break; }
        } else if (o->type == O_END && o->tx) {
            Channel *c = o->tx;
            if (!c->readers) { r = -E_PIPE; break; }
            const size_t space = CAP - c->len;
            if (c->datagram) {
                const uint32_t size = (uint32_t)n;
                if (n > CAP - sizeof size) { r = -E_INVAL; break; }
                if (space >= n + sizeof size) {
                    ring_put(c, (const uint8_t *)&size, sizeof size);
                    ring_put(c, buf, n);
                    r = (long)n;
                    break;
                }
            } else if (space || !n) {
                const size_t put = space < n ? space : n;
                ring_put(c, buf, put);
                r = (long)put;
                break;
            }
        } else {
            r = -E_INVAL;
            break;
        }
        if (o->nonblock) { r = -E_AGAIN; break; }
        pthread_cond_wait(&g_changed, &g_lock);
    }
    pthread_cond_broadcast(&g_changed);
    pthread_mutex_unlock(&g_lock);
    return r;
}

static short ready(int fd) { // g_lock held; virtual descriptors only
    const Object *o = get(fd);
    if (!o) return NVAL;
    short r = 0;
    if (o->type == O_EVENT) {
        r = (o->count ? IN : 0) | OUT;
    } else if (o->type == O_END) {
        if (o->rx) {
            if (o->rx->len) r |= IN;
            if (!o->rx->writers) r |= HUP | (o->tx ? IN : 0);
        }
        if (o->tx) {
            if (CAP - o->tx->len > 4) r |= OUT;
            if (!o->tx->readers) r |= o->rx ? HUP : ERR;
        }
    }
    return r;
}

static int64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void wait_for_change(int ms) { // g_lock held
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_sec += ms / 1000;
    t.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (t.tv_nsec >= 1000000000L) { t.tv_sec++; t.tv_nsec -= 1000000000L; }
    pthread_cond_timedwait(&g_changed, &g_lock, &t);
}

#define MIXED_SLICE_MS 1 // virtual events are noticed this quickly while real sockets are also watched
#define IDLE_SLICE_MS 20

int vfd_poll(VfdPollfd *fds, unsigned n, int timeout_ms, VfdPollFn real) {
    VfdPollfd stack[32], *r = n <= 32 ? stack : malloc(n * sizeof *r);
    unsigned stack_at[32], *at = n <= 32 ? stack_at : malloc(n * sizeof *at);
    if (!r || !at) { if (n > 32) { free(r); free(at); } return -E_NOMEM; }
    const int64_t end = timeout_ms < 0 ? 0 : now_ms() + timeout_ms;
    int result = 0;
    for (;;) {
        unsigned nreal = 0, nvirtual = 0;
        int count = 0;
        pthread_mutex_lock(&g_lock);
        for (unsigned i = 0; i < n; i++) {
            fds[i].revents = 0;
            if (fds[i].fd < 0) continue;
            if (vfd_range(fds[i].fd)) {
                nvirtual++;
                fds[i].revents = ready(fds[i].fd) & (fds[i].events | ERR | HUP | NVAL);
                count += fds[i].revents != 0;
            } else {
                r[nreal] = fds[i];
                at[nreal++] = i;
            }
        }
        pthread_mutex_unlock(&g_lock);

        int64_t left = timeout_ms < 0 ? IDLE_SLICE_MS : end - now_ms();
        if (left < 0) left = 0;
        if (count) left = 0;
        if (nreal) {
            const int slice = nvirtual ? MIXED_SLICE_MS : (timeout_ms < 0 || left > IDLE_SLICE_MS) ? IDLE_SLICE_MS : (int)left;
            const int got = real(r, nreal, left < slice ? (int)left : slice);
            if (got < 0) { result = got; break; }
            for (unsigned k = 0; k < nreal; k++) {
                fds[at[k]].revents = r[k].revents;
                count += r[k].revents != 0;
            }
        }
        if (count || (timeout_ms >= 0 && now_ms() >= end)) { result = count; break; }
        if (!nreal) {
            pthread_mutex_lock(&g_lock);
            bool already = false; // re-check under the lock so a wake-up cannot slip between
            for (unsigned i = 0; i < n; i++)
                if (vfd_range(fds[i].fd) && (ready(fds[i].fd) & (fds[i].events | ERR | HUP | NVAL))) already = true;
            if (!already) wait_for_change(timeout_ms < 0 || left > IDLE_SLICE_MS ? IDLE_SLICE_MS : (int)(left > 0 ? left : 1));
            pthread_mutex_unlock(&g_lock);
        }
    }
    if (n > 32) { free(r); free(at); }
    return result;
}

int vfd_epoll_ctl(int epfd, int op, int fd, const VfdEpollEvent *ev) {
    int r = 0;
    pthread_mutex_lock(&g_lock);
    Object *o = get(epfd);
    if (!o || o->type != O_EPOLL || fd < 0 || (vfd_range(fd) && !get(fd))) {
        r = -E_BADF;
    } else if (fd == epfd || (op != 2 && !ev)) {
        r = -E_INVAL;
    } else {
        int k = 0;
        while (k < o->nset && o->set[k].fd != fd) k++;
        const bool found = k < o->nset;
        if (op == 1) { // ADD
            if (found) {
                r = -E_EXIST;
            } else {
                if (o->nset == o->capset) {
                    const int cap = o->capset ? o->capset * 2 : 8;
                    Interest *more = realloc(o->set, cap * sizeof *more);
                    if (more) { o->set = more; o->capset = cap; }
                }
                if (o->nset == o->capset) r = -E_NOMEM;
                else o->set[o->nset++] = (Interest){ fd, ev->events, ev->data, false, false };
            }
        } else if (!found) {
            r = -E_NOENT;
        } else if (op == 2) { // DEL
            o->set[k] = o->set[--o->nset];
        } else if (op == 3) { // MOD
            o->set[k] = (Interest){ fd, ev->events, ev->data, false, false };
        } else {
            r = -E_INVAL;
        }
    }
    pthread_cond_broadcast(&g_changed);
    pthread_mutex_unlock(&g_lock);
    return r;
}

// Level triggered. For edge-triggered registrations only "writable" is made one-shot per transition
// (otherwise it would spin); readability stays level triggered, which can only cause extra wake-ups.
int vfd_epoll_wait(int epfd, VfdEpollEvent *out, int max, int timeout_ms, VfdPollFn real) {
    if (max <= 0) return -E_INVAL;
    const int64_t end = timeout_ms < 0 ? 0 : now_ms() + timeout_ms;
    for (;;) {
        pthread_mutex_lock(&g_lock);
        Object *o = get(epfd);
        if (!o || o->type != O_EPOLL) { pthread_mutex_unlock(&g_lock); return -E_BADF; }
        const int n = o->nset;
        VfdPollfd *fds = n ? malloc(n * sizeof *fds) : NULL;
        if (n && !fds) { pthread_mutex_unlock(&g_lock); return -E_NOMEM; }
        for (int i = 0; i < n; i++) {
            const Interest *it = &o->set[i];
            short want = it->disabled ? 0 : (short)(it->events & (IN | OUT | 2));
            fds[i] = (VfdPollfd){ it->disabled ? -1 : it->fd, want, 0 };
        }
        pthread_mutex_unlock(&g_lock);

        int64_t left = timeout_ms < 0 ? IDLE_SLICE_MS : end - now_ms();
        if (left < 0) left = 0;
        const int slice = left > IDLE_SLICE_MS ? IDLE_SLICE_MS : (int)left;
        int got = 0;
        if (n) got = vfd_poll(fds, n, slice, real);
        else if (slice) {
            pthread_mutex_lock(&g_lock);
            wait_for_change(slice);
            pthread_mutex_unlock(&g_lock);
        }
        if (got < 0) { free(fds); return got; }

        int count = 0;
        pthread_mutex_lock(&g_lock);
        o = get(epfd);
        for (int i = 0; o && o->type == O_EPOLL && i < n; i++) {
            if (fds[i].fd < 0) continue;
            Interest *it = NULL;
            for (int k = 0; k < o->nset; k++)
                if (o->set[k].fd == fds[i].fd) it = &o->set[k];
            if (!it || it->disabled) continue;
            uint32_t ev = (uint16_t)fds[i].revents & (IN | OUT | ERR | HUP | 2);
            if (it->events & EP_EDGE) {
                if (!(ev & OUT)) it->out_reported = false;
                else if (it->out_reported) ev &= ~(uint32_t)OUT;
            }
            if (!ev || count == max) continue;
            if (ev & OUT) it->out_reported = true;
            if (it->events & EP_ONESHOT) it->disabled = true;
            out[count++] = (VfdEpollEvent){ ev, 0, it->data };
        }
        pthread_mutex_unlock(&g_lock);
        free(fds);
        if (count || (timeout_ms >= 0 && now_ms() >= end)) return count;
        if (n && got > 0) { // only suppressed events are pending: do not spin
            struct timespec nap = { 0, 1000000 };
            nanosleep(&nap, NULL);
        }
    }
}
