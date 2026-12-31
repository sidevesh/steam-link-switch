// bionic libc/libm -> newlib/libnx. Entries that are ABI-identical are passed through;
// the rest are wrappers translating struct layouts, flag values and errno numbers.
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fenv.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>
#include <libgen.h>
#include <switch.h>

#include "shim.h"
#include "path_map.h"
#include "vfd.h"

#define MAPPED(p) ({ static __thread char _m[PATH_MAP_MAX]; path_map((p), _m); })
#include "guest_abi.h"

extern __attribute__((noreturn)) void shim_fatal(const char *msg);
extern size_t malloc_usable_size(void *p);
extern void *shim_setjmp, *shim_longjmp;

// ------------------------------------------------------------------ errno
// Guest code compares errno against Linux numbers. Wrappers rewrite newlib's errno value
// in place after a failure; __errno() hands out newlib's own variable so pass-through
// functions (strtol, ...) keep working.
static const struct { int nl, lx; } k_errno_map[] = {
    { ENOSYS, LX_ENOSYS }, { ENOTEMPTY, LX_ENOTEMPTY }, { ELOOP, LX_ELOOP }, { ENAMETOOLONG, LX_ENAMETOOLONG }, { EDEADLK, LX_EDEADLK }, { ENOLCK, LX_ENOLCK },
    { ETIMEDOUT, LX_ETIMEDOUT }, { EINPROGRESS, LX_EINPROGRESS }, { EALREADY, LX_EALREADY }, { ENOTSOCK, LX_ENOTSOCK }, { EADDRINUSE, LX_EADDRINUSE },
    { EADDRNOTAVAIL, LX_EADDRNOTAVAIL }, { ENETUNREACH, LX_ENETUNREACH }, { ECONNABORTED, LX_ECONNABORTED }, { ECONNRESET, LX_ECONNRESET }, { ENOBUFS, LX_ENOBUFS },
    { EISCONN, LX_EISCONN }, { ENOTCONN, LX_ENOTCONN }, { ECONNREFUSED, LX_ECONNREFUSED }, { EHOSTUNREACH, LX_EHOSTUNREACH }, { EOPNOTSUPP, LX_EOPNOTSUPP },
    { EAFNOSUPPORT, LX_EAFNOSUPPORT }, { EPROTONOSUPPORT, LX_EPROTONOSUPPORT }, { EMSGSIZE, LX_EMSGSIZE }, { EOVERFLOW, LX_EOVERFLOW }, { EILSEQ, LX_EILSEQ },
    { ENOPROTOOPT, LX_ENOPROTOOPT }, { EPROTOTYPE, LX_EPROTOTYPE }, { EDESTADDRREQ, LX_EDESTADDRREQ }, { ENETDOWN, LX_ENETDOWN }, { ENETRESET, LX_ENETRESET },
    { EHOSTDOWN, LX_EHOSTDOWN }, { ECANCELED, LX_ECANCELED },
};
int shim_errno_to_linux(int e) {
    if (e < 35) return e; // identical for the classic range
    for (size_t i = 0; i < sizeof k_errno_map / sizeof k_errno_map[0]; i++)
        if (k_errno_map[i].nl == e) return k_errno_map[i].lx;
    return e;
}
static inline void fixerr(void) { errno = shim_errno_to_linux(errno); }
#define FAILFIX(expr, bad) ({ __typeof__(expr) _r = (expr); if (_r == (bad)) fixerr(); _r; })

static int *b_errno(void) { return &errno; }

// ------------------------------------------------------------------ stdio
#define BSF 152 // sizeof(FILE) in bionic LP64; guests compute &__sF[n] with this stride
char g_bionic_sF[3 * BSF] __attribute__((aligned(16)));

static FILE *tof(void *f) {
    uintptr_t a = (uintptr_t)f, b = (uintptr_t)g_bionic_sF;
    if (a >= b && a < b + sizeof g_bionic_sF) {
        switch ((a - b) / BSF) { case 0: return stdin; case 1: return stdout; default: return stderr; }
    }
    return (FILE *)f;
}

// What the guest prints to its standard output and error is its own log (Valve's code reports problems there).
static void log_guest_text(const void *p, size_t n) {
    static Mutex mtx;
    static char line[400];
    static size_t len;
    mutexLock(&mtx);
    for (size_t i = 0; i < n; i++) {
        const char c = ((const char *)p)[i];
        if (c == '\n' || len == sizeof line - 1) { if (len) { line[len] = 0; shim_log("[guest] %s\n", line); } len = 0; }
        if (c != '\n') line[len++] = c;
    }
    mutexUnlock(&mtx);
}
static bool is_std_out(void *f) {
    uintptr_t a = (uintptr_t)f, b = (uintptr_t)g_bionic_sF;
    return a >= b + BSF && a < b + sizeof g_bionic_sF; // stdout and stderr
}
static int b_vfprintf(void *f, const char *fmt, va_list a) {
    if (is_std_out(f)) { char buf[1024]; int r = vsnprintf(buf, sizeof buf, fmt, a); log_guest_text(buf, strnlen(buf, sizeof buf)); return r; }
    return vfprintf(tof(f), fmt, a);
}
static int b_fprintf(void *f, const char *fmt, ...) { va_list a; va_start(a, fmt); int r = b_vfprintf(f, fmt, a); va_end(a); return r; }
static int b_fputs(const char *s, void *f) { if (is_std_out(f)) { log_guest_text(s, strlen(s)); return 1; } return fputs(s, tof(f)); }
static int b_fputc(int c, void *f) { if (is_std_out(f)) { char ch = (char)c; log_guest_text(&ch, 1); return c; } return fputc(c, tof(f)); }
static size_t b_fwrite(const void *p, size_t s, size_t n, void *f) { if (is_std_out(f)) { log_guest_text(p, s * n); return n; } return fwrite(p, s, n, tof(f)); }
static size_t b_fread(void *p, size_t s, size_t n, void *f) { return fread(p, s, n, tof(f)); }
static char *b_fgets(char *s, int n, void *f) { return fgets(s, n, tof(f)); }
static char *b_fgets_chk(char *s, int n, size_t sz, void *f) { (void)sz; return fgets(s, n, tof(f)); }
static int b_fgetc(void *f) { return fgetc(tof(f)); }
static int b_ungetc(int c, void *f) { return ungetc(c, tof(f)); }
static int b_fflush(void *f) { return f ? fflush(tof(f)) : fflush(NULL); }
static int b_fclose(void *f) { return fclose(tof(f)); }
static int b_feof(void *f) { return feof(tof(f)); }
static int b_ferror(void *f) { return ferror(tof(f)); }
static void b_clearerr(void *f) { clearerr(tof(f)); }
static int b_fseek(void *f, long o, int w) { return fseek(tof(f), o, w); }
static int b_fseeko(void *f, off_t o, int w) { return fseeko(tof(f), o, w); }
static long b_ftell(void *f) { return ftell(tof(f)); }
static off_t b_ftello(void *f) { return ftello(tof(f)); }
static int b_fileno(void *f) { return fileno(tof(f)); }
static int b_setvbuf(void *f, char *b, int m, size_t s) { return setvbuf(tof(f), b, m, s); }
static wint_t b_fputwc(wchar_t c, void *f) { return fputwc(c, tof(f)); }
static wint_t b_getwc(void *f) { return getwc(tof(f)); }
static wint_t b_ungetwc(wint_t c, void *f) { return ungetwc(c, tof(f)); }
static void note_missing(const char *what, const char *p);
static void note_path(const char *what, const char *p, bool ok);
static FILE *b_fopen(const char *p, const char *m) { FILE *f = FAILFIX(fopen(MAPPED(p), m), NULL); note_path(m[0] == 'r' ? "fopen(read)" : "fopen(write)", p, f != NULL); return f; }
static FILE *b_fdopen(int fd, const char *m) { return FAILFIX(fdopen(fd, m), NULL); }

// ------------------------------------------------------------------ fortify (_chk)
static void chk_fail(const char *what) { char m[96]; snprintf(m, sizeof m, "%s buffer overflow detected", what); shim_fatal(m); }
static void *b_memcpy_chk(void *d, const void *s, size_t n, size_t dl) { if (n > dl) chk_fail("memcpy"); return memcpy(d, s, n); }
static void *b_memmove_chk(void *d, const void *s, size_t n, size_t dl) { if (n > dl) chk_fail("memmove"); return memmove(d, s, n); }
static void *b_memset_chk(void *d, int c, size_t n, size_t dl) { if (n > dl) chk_fail("memset"); return memset(d, c, n); }
static char *b_strcpy_chk(char *d, const char *s, size_t dl) { if (strlen(s) + 1 > dl) chk_fail("strcpy"); return strcpy(d, s); }
static char *b_strncpy_chk(char *d, const char *s, size_t n, size_t dl) { if (n > dl) chk_fail("strncpy"); return strncpy(d, s, n); }
static char *b_strncpy_chk2(char *d, const char *s, size_t n, size_t dl, size_t sl) { (void)sl; if (n > dl) chk_fail("strncpy"); return strncpy(d, s, n); }
static size_t b_strlen_chk(const char *s, size_t sl) { size_t n = strnlen(s, sl); if (n == sl) chk_fail("strlen"); return n; }
static char *b_strchr_chk(const char *s, int c, size_t sl) { (void)sl; return strchr(s, c); }
static int b_vsnprintf_chk(char *d, size_t n, int fl, size_t dl, const char *f, va_list a) { (void)fl; if (n > dl) chk_fail("vsnprintf"); return vsnprintf(d, n, f, a); }
static int b_vsprintf_chk(char *d, int fl, size_t dl, const char *f, va_list a) { (void)fl; return vsnprintf(d, dl, f, a); }
static void b_stack_chk_fail(void) {
    // Say which library function noticed it, so the check can be found in the library without a crash report.
    const uint64_t lr = (uint64_t)__builtin_return_address(0);
    char m[200];
    snprintf(m, sizeof m, "stack smashing detected (guest canary mismatch) at 0x%llx", (unsigned long long)lr);
    for (ElfLib *l = g_shim_loader ? g_shim_loader->libs : NULL; l; l = l->next)
        if (lr >= l->base && lr < l->base + l->span)
            snprintf(m, sizeof m, "stack smashing detected (guest canary mismatch) in %s + 0x%llx", l->name, (unsigned long long)(lr - l->base));
    shim_fatal(m);
}
static void b_assert2(const char *file, int line, const char *func, const char *msg) {
    char m[256]; snprintf(m, sizeof m, "assert failed: %s (%s:%d %s)", msg, file, line, func ? func : "?"); shim_fatal(m);
}
static void b_abort(void) { shim_fatal("guest called abort()"); }

// ------------------------------------------------------------------ files
// bionic (Linux aarch64) <-> newlib values
static int conv_open_flags(int f) {
    int r = f & LX_O_ACCMODE; // O_RDONLY/O_WRONLY/O_RDWR are 0/1/2 in both
    if (f & LX_O_CREAT) r |= O_CREAT;
    if (f & LX_O_EXCL) r |= O_EXCL;
    if (f & LX_O_TRUNC) r |= O_TRUNC;
    if (f & LX_O_APPEND) r |= O_APPEND;
    if (f & LX_O_NONBLOCK) r |= O_NONBLOCK;
    return r;
}
// The Switch has no /dev/urandom, and a program that reads it until it has its bytes never stops asking.
// Opening it gives this one descriptor instead, and reads from it come from the console's random source.
#define RANDOM_FD (VFD_BASE + VFD_COUNT)
static bool is_random_dev(const char *p) { return !strcmp(p, "/dev/urandom") || !strcmp(p, "/dev/random"); }
// Files the guest looked for and did not find, each (call, path) pair once. With the file switch/steamlink/trace.txt
// on the SD card, the ones it did find are listed too, so the whole list of what it touches can be read at once.
bool g_shim_trace;
void shim_set_trace(bool on) { g_shim_trace = on; }
static void note_path(const char *what, const char *p, bool ok) {
    static uint32_t seen[2048];
    static int count, lines;
    static Mutex mtx;
    if (!p || (ok && !g_shim_trace)) return;
    uint32_t h = 2166136261u;
    for (const char *c = what; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    for (const char *c = p; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    h = (h ^ ok) * 16777619u | 1; // never 0
    mutexLock(&mtx);
    bool fresh = lines < 1500 && count < 2048;
    for (int i = 0; fresh && i < count; i++) if (seen[i] == h) fresh = false;
    if (fresh) { seen[count++] = h; lines++; }
    mutexUnlock(&mtx);
    if (fresh) shim_log("[file] %s %s %s\n", what, p, ok ? "ok" : strerror(errno));
}
static void note_missing(const char *what, const char *p) { note_path(what, p, false); }
static int b_open(const char *p, int fl, ...) {
    va_list a; va_start(a, fl); int mode = (fl & LX_O_CREAT) ? va_arg(a, int) : 0; va_end(a);
    if (is_random_dev(p)) return RANDOM_FD;
    const int fd = FAILFIX(open(MAPPED(p), conv_open_flags(fl), mode), -1);
    note_path((fl & 3) ? "open(write)" : "open(read)", p, fd >= 0);
    return fd;
}
static int b_open_2(const char *p, int fl) { return b_open(p, fl, 0); }
static int b_openat(int dirfd, const char *p, int fl, ...) {
    va_list a; va_start(a, fl); int mode = (fl & LX_O_CREAT) ? va_arg(a, int) : 0; va_end(a);
    if (is_random_dev(p)) return RANDOM_FD;
    if (p[0] == '/' || dirfd == LX_AT_FDCWD) { const int fd = FAILFIX(open(p, conv_open_flags(fl), mode), -1); note_path("openat", p, fd >= 0); return fd; }
    errno = 38; return -1;
}
// Virtual descriptors (pipes, eventfd, epoll) are handled by vfd.c, everything else by newlib.
static long vfd_ret(long r) { if (r < 0) { errno = (int)-r; return -1; } return r; }
static int b_close(int fd) {
    if (fd == RANDOM_FD) return 0;
    if (!vfd_range(fd)) { fd = shim_fd_closing(fd); if (fd < 0) return 0; } // copies of a descriptor share one socket
    if (vfd_range(fd)) return (int)vfd_ret(vfd_close(fd));
    vfd_forget(fd); // it may be registered with an epoll set
    return FAILFIX(close(fd), -1);
}
static ssize_t b_read(int fd, void *p, size_t n) {
    if (fd == RANDOM_FD) { randomGet(p, n); return (ssize_t)n; }
    fd = shim_unalias_fd(fd);
    if (vfd_range(fd)) return vfd_ret(vfd_read(fd, p, n));
    return FAILFIX(read(fd, p, n), -1);
}
static ssize_t b_read_chk(int fd, void *p, size_t n, size_t bos) { if (n > bos) chk_fail("read"); return b_read(fd, p, n); }
static ssize_t b_write(int fd, const void *p, size_t n) {
    if (fd == 1 || fd == 2) { log_guest_text(p, n); return (ssize_t)n; }
    fd = shim_unalias_fd(fd);
    if (vfd_range(fd)) return vfd_ret(vfd_write(fd, p, n));
    return FAILFIX(write(fd, p, n), -1);
}
static off_t b_lseek(int fd, off_t o, int w) { return FAILFIX(lseek(fd, o, w), (off_t)-1); }

static void conv_stat(const struct stat *s, BStat *o) {
    memset(o, 0, sizeof *o);
    o->st_dev = s->st_dev; o->st_ino = s->st_ino; o->st_mode = s->st_mode; o->st_nlink = s->st_nlink ? s->st_nlink : 1;
    o->st_uid = s->st_uid; o->st_gid = s->st_gid; o->st_rdev = s->st_rdev; o->st_size = s->st_size;
    o->st_blksize = s->st_blksize ? s->st_blksize : 4096; o->st_blocks = s->st_blocks;
    o->at_s = s->st_atime; o->mt_s = s->st_mtime; o->ct_s = s->st_ctime;
}
static int b_stat(const char *p, BStat *o) { struct stat s; int r = stat(MAPPED(p), &s); if (r) { fixerr(); note_missing("stat", p); return -1; } note_path("stat", p, true); conv_stat(&s, o); return 0; }
static int b_fstat(int fd, BStat *o) { struct stat s; int r = fstat(fd, &s); if (r) { fixerr(); return -1; } conv_stat(&s, o); return 0; }
static int b_access(const char *p, int m) { (void)m; struct stat s; if (stat(MAPPED(p), &s)) { fixerr(); note_missing("access", p); return -1; } note_path("access", p, true); return 0; }
static int b_unlink(const char *p) { const int r = FAILFIX(unlink(MAPPED(p)), -1); note_path("unlink", p, r == 0); return r; }
static int b_unlinkat(int d, const char *p, int fl) { (void)d; if (fl & LX_AT_REMOVEDIR) return FAILFIX(rmdir(MAPPED(p)), -1); return FAILFIX(unlink(MAPPED(p)), -1); }
static int b_mkdir(const char *p, mode_t m) { const int r = FAILFIX(mkdir(MAPPED(p), m), -1); note_path("mkdir", p, r == 0); return r; }
static int b_rmdir(const char *p) { return FAILFIX(rmdir(MAPPED(p)), -1); }
static int b_rename(const char *a, const char *b) { char ma[PATH_MAP_MAX]; const int r = FAILFIX(rename(path_map(a, ma), MAPPED(b)), -1); note_path("rename", a, r == 0); return r; }
static int b_remove(const char *p) { return FAILFIX(remove(MAPPED(p)), -1); }
static int b_chdir(const char *p) { return FAILFIX(chdir(MAPPED(p)), -1); }
// The Switch writes its current folder as "sdmc:/switch/...". Valve's code expects Unix-style paths: it takes
// anything not starting with "/" as relative and puts the folder in front again. A path without the device name
// works just the same for the system, since the SD card is where it is already looking.
static const char *unix_path(const char *p) { return !strncmp(p, "sdmc:", 5) ? p + 5 : p; }
static char *b_getcwd(char *b, size_t n) {
    char tmp[PATH_MAX];
    if (!getcwd(tmp, sizeof tmp)) { fixerr(); return NULL; }
    const char *u = unix_path(tmp);
    if (!b) return strdup(u); // as glibc and bionic: a NULL buffer asks for one to be allocated
    if (strlen(u) + 1 > n) { errno = 34; return NULL; } // ERANGE
    memcpy(b, u, strlen(u) + 1);
    return b;
}
static int b_ftruncate(int fd, off_t n) { return FAILFIX(ftruncate(fd, n), -1); }
static char *b_realpath(const char *p, char *out) {
    char tmp[PATH_MAX];
    p = unix_path(p);
    if (p[0] == '/') snprintf(tmp, sizeof tmp, "%s", p);
    else { if (!b_getcwd(tmp, sizeof tmp)) return NULL; strncat(tmp, "/", sizeof tmp - strlen(tmp) - 1); strncat(tmp, p, sizeof tmp - strlen(tmp) - 1); }
    if (!out) out = malloc(PATH_MAX);
    snprintf(out, PATH_MAX, "%s", tmp);
    return out;
}

typedef struct { DIR *d; BDirent e; } BDir;
static void *b_opendir(const char *p) { DIR *d = opendir(MAPPED(p)); if (!d) { fixerr(); note_missing("opendir", p); return NULL; } BDir *b = calloc(1, sizeof *b); b->d = d; return b; }
static void *b_readdir(void *h) {
    BDir *b = h; struct dirent *e = readdir(b->d);
    if (!e) return NULL;
    memset(&b->e, 0, sizeof b->e);
    b->e.d_ino = e->d_ino; b->e.d_reclen = sizeof(BDirent); b->e.d_type = e->d_type;
    snprintf(b->e.d_name, sizeof b->e.d_name, "%s", e->d_name);
    return &b->e;
}
static int b_closedir(void *h) { BDir *b = h; int r = closedir(b->d); free(b); return r; }

int shim_ret0() { return 0; }
int shim_ret_enosys() { errno = 38; return -1; }
#define ret0 shim_ret0
#define ret_enosys shim_ret_enosys

// ------------------------------------------------------------------ time
// The date and time is a call to a system service on the console, every time. Valve's code asks for it often
// (a time stamp on each packet it handles), so it is read once and moved on with the cheap system tick.
static uint64_t g_wall_base_ns, g_wall_tick_ns;
unsigned long g_wall_calls; // for the log
static uint64_t wall_ns(void) {
    if (!g_wall_base_ns) {
        struct timespec now;
        if (clock_gettime(CLOCK_REALTIME, &now)) return 0;
        g_wall_tick_ns = armTicksToNs(armGetSystemTick());
        g_wall_base_ns = (uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec;
    }
    __atomic_fetch_add(&g_wall_calls, 1, __ATOMIC_RELAXED);
    return g_wall_base_ns + (armTicksToNs(armGetSystemTick()) - g_wall_tick_ns);
}
static int b_gettimeofday(struct timeval *tv, void *tz) {
    (void)tz;
    const uint64_t ns = wall_ns();
    if (!ns) { errno = 22; return -1; }
    if (tv) { tv->tv_sec = ns / 1000000000ull; tv->tv_usec = (ns % 1000000000ull) / 1000; }
    return 0;
}
static time_t b_time(time_t *out) {
    const time_t t = (time_t)(wall_ns() / 1000000000ull);
    if (out) *out = t;
    return t;
}
static int b_clock_gettime(int clk, struct timespec *ts) {
    switch (clk) {
    case 0: case 5: { // CLOCK_REALTIME and its coarse form
        const uint64_t ns = wall_ns();
        if (!ns) { errno = 22; return -1; }
        ts->tv_sec = ns / 1000000000ull;
        ts->tv_nsec = ns % 1000000000ull;
        return 0;
    }
    default: { // monotonic, raw, boottime, cputime...: use the system tick
        u64 ns = armTicksToNs(armGetSystemTick());
        ts->tv_sec = ns / 1000000000ull;
        ts->tv_nsec = ns % 1000000000ull;
        return 0;
    }
    }
}
static int b_clock_nanosleep(int clk, int flags, const struct timespec *req, struct timespec *rem) {
    (void)rem;
    u64 ns = (u64)req->tv_sec * 1000000000ull + req->tv_nsec;
    if (flags & LX_TIMER_ABSTIME) {
        struct timespec now; b_clock_gettime(clk, &now);
        u64 n = (u64)now.tv_sec * 1000000000ull + now.tv_nsec;
        ns = ns > n ? ns - n : 0;
    }
    svcSleepThread(ns);
    return 0;
}

static void tm_from(const struct tm *t, BTm *o) {
    o->sec = t->tm_sec; o->min = t->tm_min; o->hour = t->tm_hour; o->mday = t->tm_mday; o->mon = t->tm_mon;
    o->year = t->tm_year; o->wday = t->tm_wday; o->yday = t->tm_yday; o->isdst = t->tm_isdst; o->gmtoff = 0; o->zone = "UTC";
}
static void tm_to(const BTm *b, struct tm *t) {
    memset(t, 0, sizeof *t);
    t->tm_sec = b->sec; t->tm_min = b->min; t->tm_hour = b->hour; t->tm_mday = b->mday; t->tm_mon = b->mon;
    t->tm_year = b->year; t->tm_wday = b->wday; t->tm_yday = b->yday; t->tm_isdst = b->isdst;
}
static BTm *b_gmtime_r(const time_t *t, BTm *o) { struct tm s; if (!gmtime_r(t, &s)) return NULL; tm_from(&s, o); return o; }
static BTm *b_localtime_r(const time_t *t, BTm *o) { return b_gmtime_r(t, o); } // no tz database on Horizon: UTC
static BTm *b_gmtime(const time_t *t) { static BTm buf; return b_gmtime_r(t, &buf); }
static time_t b_mktime(BTm *b) { struct tm s; tm_to(b, &s); time_t r = mktime(&s); BTm n; tm_from(&s, &n); *b = n; return r; }
static size_t b_strftime(char *s, size_t max, const char *fmt, const BTm *b) { struct tm t; tm_to(b, &t); return strftime(s, max, fmt, &t); }
static size_t b_strftime_l(char *s, size_t max, const char *fmt, const BTm *b, void *loc) { (void)loc; return b_strftime(s, max, fmt, b); }
static char *b_ctime(const time_t *t) { return ctime(t); }
static void b_tzset(void) {}
long b_timezone = 0;
char *b_tzname[2] = { "UTC", "UTC" };

// ------------------------------------------------------------------ process / system info
static long b_sysconf(int name) {
    switch (name) {
    case 0x28: case 0x1e: return 4096;       // _SC_PAGESIZE
    case 0x60: case 0x61: return 4;          // _SC_NPROCESSORS_CONF / ONLN
    case 0x62: return 0x80000;               // _SC_PHYS_PAGES (2 GiB)
    case 0x63: return 0x40000;               // _SC_AVPHYS_PAGES
    case 2: return 100;                      // _SC_CLK_TCK
    case 4: return 1024;                     // _SC_OPEN_MAX
    case 0: return 0x200000;                 // _SC_ARG_MAX
    default: shim_gap("sysconf: name %d not supported", name); errno = 22; return -1;
    }
}
static unsigned long b_getauxval(unsigned long type) {
    switch (type) { case 6: return 4096; case 16: return 0xFB; /* FP|ASIMD|AES|PMULL|SHA1|SHA2|CRC32 */ default: return 0; }
}
static int b_getpagesize(void) { return 4096; }
static int b_gethostname(char *n, size_t l) { snprintf(n, l, "nintendo-switch"); return 0; }
static int b_uname(void *u) {
    char (*f)[65] = u; memset(u, 0, 65 * 6);
    snprintf(f[0], 65, "Horizon"); snprintf(f[1], 65, "switch"); snprintf(f[2], 65, "1.0"); snprintf(f[3], 65, "1"); snprintf(f[4], 65, "aarch64");
    return 0;
}
static int b_getpid(void) { return 0x50; }
static unsigned b_getuid(void) { return 1000; }
static int b_gettid(void) { return (int)threadGetCurHandle(); }
static unsigned b_arc4random(void) { uint32_t v; randomGet(&v, sizeof v); return v; }
static int b_getentropy(void *p, size_t n) { randomGet(p, n); return 0; }
static void b_exit(int c) { exit(c); }
static void b__exit(int c) { _exit(c); }
static int b_getpwuid_r(unsigned u, void *pw, char *b, size_t l, void **res) { (void)u; (void)pw; (void)b; (void)l; *res = NULL; return 2; }
void *shim_ret_null() { return NULL; }
#define b_null shim_ret_null
static int b_pathconf(const char *p, int n) { (void)p; (void)n; return 255; }
static int b_isatty(int fd) { return fd >= 0 && fd < 3; }

// ------------------------------------------------------------------ signals (no delivery on Horizon)
typedef uint64_t bsigset;
static int b_sigemptyset(bsigset *s) { *s = 0; return 0; }
static int b_sigfillset(bsigset *s) { *s = ~0ull; return 0; }
static int b_sigaddset(bsigset *s, int n) { if (n < 1 || n > 64) { errno = 22; return -1; } *s |= 1ull << (n - 1); return 0; }
static int b_sigdelset(bsigset *s, int n) { if (n < 1 || n > 64) { errno = 22; return -1; } *s &= ~(1ull << (n - 1)); return 0; }
static void *b_signal(int n, void *h) { (void)n; (void)h; return NULL; }

// ------------------------------------------------------------------ memory
typedef struct { void *p; size_t n; } MapRec;
static MapRec g_maps[512];
static Mutex g_maps_mtx;
// Memory that can be run as code is refused. Qt's regular expressions try to compile themselves to machine code
// (PCRE2 JIT) and, with plain memory handed back, jump into it and crash. Refused, they quietly use the
// slower matcher.
#define LX_PROT_EXEC 4
static int b_mprotect(void *p, size_t len, int prot) {
    (void)p; (void)len;
    if (prot & LX_PROT_EXEC) { errno = 12; return -1; }
    return 0;
}
static void *b_mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off) {
    (void)addr; (void)off;
    if (prot & LX_PROT_EXEC) { errno = 12; return (void *)-1; }
    if (!(flags & LX_MAP_ANONYMOUS) || fd != -1) { errno = 38; return (void *)-1; }
    size_t n = (len + 0xfff) & ~0xfffull;
    void *p = aligned_alloc(0x1000, n);
    if (!p) { errno = 12; return (void *)-1; }
    memset(p, 0, n);
    mutexLock(&g_maps_mtx);
    for (int i = 0; i < 512; i++) if (!g_maps[i].p) { g_maps[i].p = p; g_maps[i].n = n; break; }
    mutexUnlock(&g_maps_mtx);
    return p;
}
static int b_munmap(void *p, size_t len) {
    mutexLock(&g_maps_mtx);
    // A mapping goes only as a whole: giving back its first part must not free the rest while in use.
    for (int i = 0; i < 512; i++) if (g_maps[i].p == p && len >= g_maps[i].n - 0xfff) { free(p); g_maps[i].p = NULL; break; }
    mutexUnlock(&g_maps_mtx);
    return 0;
}

// ------------------------------------------------------------------ atexit
typedef struct AtExit { void (*fn)(void *); void *arg; void *dso; struct AtExit *next; } AtExit;
static AtExit *g_atexit;
static Mutex g_atexit_mtx;
static int b_cxa_atexit(void (*fn)(void *), void *arg, void *dso) {
    AtExit *a = malloc(sizeof *a);
    if (!a) return -1;
    a->fn = fn; a->arg = arg; a->dso = dso;
    mutexLock(&g_atexit_mtx); a->next = g_atexit; g_atexit = a; mutexUnlock(&g_atexit_mtx);
    return 0;
}
static void b_cxa_finalize(void *dso) {
    for (;;) {
        mutexLock(&g_atexit_mtx);
        AtExit **pp = &g_atexit, *a = NULL;
        while (*pp) { if (!dso || (*pp)->dso == dso) { a = *pp; *pp = a->next; break; } pp = &(*pp)->next; }
        mutexUnlock(&g_atexit_mtx);
        if (!a) return;
        a->fn(a->arg);
        free(a);
    }
}
static int b_ctype_get_mb_cur_max(void) { return 4; }
static void *b_syslog() { return NULL; }

// Wrappers so macro-ised newlib ctype names are real functions.
static int f_isdigit(int c) { return isdigit(c); }
static int f_islower(int c) { return islower(c); }
static int f_isspace(int c) { return isspace(c); }
static int f_isupper(int c) { return isupper(c); }
static int f_isxdigit(int c) { return isxdigit(c); }
static int f_tolower(int c) { return tolower(c); }
static int f_toupper(int c) { return toupper(c); }
static int f_iswalnum(wint_t c) { return iswalnum(c); }
static int f_iswalpha(wint_t c) { return iswalpha(c); }
static int f_iswlower(wint_t c) { return iswlower(c); }
static int f_iswspace(wint_t c) { return iswspace(c); }
static wint_t f_towupper(wint_t c) { return towupper(c); }
static wint_t f_towlower(wint_t c) { return towlower(c); }
// "_l" variants: Horizon has a single C locale, so the locale argument is ignored.
static int l_iswalpha(wint_t c, void *l) { (void)l; return iswalpha(c); }
static int l_iswblank(wint_t c, void *l) { (void)l; return iswblank(c); }
static int l_iswcntrl(wint_t c, void *l) { (void)l; return iswcntrl(c); }
static int l_iswdigit(wint_t c, void *l) { (void)l; return iswdigit(c); }
static int l_iswlower(wint_t c, void *l) { (void)l; return iswlower(c); }
static int l_iswprint(wint_t c, void *l) { (void)l; return iswprint(c); }
static int l_iswpunct(wint_t c, void *l) { (void)l; return iswpunct(c); }
static int l_iswspace(wint_t c, void *l) { (void)l; return iswspace(c); }
static int l_iswupper(wint_t c, void *l) { (void)l; return iswupper(c); }
static int l_iswxdigit(wint_t c, void *l) { (void)l; return iswxdigit(c); }
static wint_t l_towlower(wint_t c, void *l) { (void)l; return towlower(c); }
static wint_t l_towupper(wint_t c, void *l) { (void)l; return towupper(c); }
static int l_strcoll(const char *a, const char *b, void *l) { (void)l; return strcoll(a, b); }
static int l_wcscoll(const wchar_t *a, const wchar_t *b, void *l) { (void)l; return wcscoll(a, b); }
static size_t l_strxfrm(char *d, const char *s, size_t n, void *l) { (void)l; return strxfrm(d, s, n); }
static size_t l_wcsxfrm(wchar_t *d, const wchar_t *s, size_t n, void *l) { (void)l; return wcsxfrm(d, s, n); }
static long double l_strtold(const char *s, char **e, void *l) { (void)l; return strtold(s, e); }
static long long l_strtoll(const char *s, char **e, int b, void *l) { (void)l; return strtoll(s, e, b); }
static unsigned long long l_strtoull(const char *s, char **e, int b, void *l) { (void)l; return strtoull(s, e, b); }
static void *b_newlocale(int m, const char *n, void *b) { (void)m; (void)n; (void)b; return (void *)0x10c1; }
static void *b_uselocale(void *l) { (void)l; return (void *)0x10c1; }
static void b_freelocale(void *l) { (void)l; }
static int b_strerror_r(int e, char *buf, size_t n) { snprintf(buf, n, "error %d", e); return 0; }
static char *b_basename(char *p) {
    if (!p || !*p) return (char *)".";
    size_t n = strlen(p);
    while (n > 1 && p[n - 1] == '/') p[--n] = 0;
    char *s = strrchr(p, '/');
    return (s && n > 1) ? s + 1 : p;
}
static int b_posix_memalign(void **out, size_t align, size_t size) {
    if (align < sizeof(void *) || (align & (align - 1))) return 22;
    void *p = aligned_alloc(align, (size + align - 1) & ~(align - 1));
    if (!p) return 12;
    *out = p;
    return 0;
}

#define P(sym) SHIM_FN(sym)
const ShimSym g_shim_libc[] = {
    // string
    P(memchr), P(memcmp), P(memcpy), P(memmove), P(memset), P(memrchr), P(strcasecmp), P(strcat), P(strchr),
    P(strcmp), P(strcoll), P(strcpy), P(strcspn), P(strdup), P(strlcat), P(strlcpy), P(strlen), P(strncasecmp),
    P(strncat), P(strncmp), P(strncpy), P(strnlen), P(strpbrk), P(strrchr), P(strspn), P(strstr), P(strtok_r),
    SHIM_AS("basename", b_basename), SHIM_AS("strerror", strerror), SHIM_AS("strerror_r", b_strerror_r),
    // stdlib
    P(atof), P(atoi), P(bsearch), P(calloc), P(free), P(malloc), P(realloc), SHIM_AS("posix_memalign", b_posix_memalign), P(qsort),
    P(rand), P(srand), P(random), P(srandom), P(strtod), P(strtof), P(strtol), P(strtold), P(strtoll),
    P(strtoul), P(strtoull), SHIM_AS("exit", b_exit), SHIM_AS("_exit", b__exit), SHIM_AS("abort", b_abort),
    P(getenv), P(setenv), P(unsetenv), SHIM_DATA("environ", environ),
    SHIM_AS("malloc_usable_size", malloc_usable_size),
    SHIM_AS("arc4random", b_arc4random), SHIM_AS("getentropy", b_getentropy),
    // multibyte / wide
    P(btowc), P(mbrlen), P(mbrtowc), P(mbsnrtowcs), P(mbsrtowcs), P(mbtowc), P(wcrtomb), P(wcscmp), P(wcslen),
    P(wcsncat), P(wcsncpy), P(wcsnrtombs), P(wcstod), P(wcstof), P(wcstol), P(wcstold), P(wcstoll), P(wcstoul),
    P(wcstoull), P(wcscoll), P(wcsxfrm), P(wctob), P(wmemchr), P(wmemcmp), P(wmemcpy), P(wmemmove), P(wmemset),
    P(swprintf), P(swscanf), P(vswprintf), SHIM_AS("__ctype_get_mb_cur_max", b_ctype_get_mb_cur_max),
    SHIM_AS("isdigit", f_isdigit), SHIM_AS("islower", f_islower), SHIM_AS("isspace", f_isspace),
    SHIM_AS("isupper", f_isupper), SHIM_AS("isxdigit", f_isxdigit), SHIM_AS("tolower", f_tolower),
    SHIM_AS("toupper", f_toupper), SHIM_AS("iswalnum", f_iswalnum), SHIM_AS("iswalpha", f_iswalpha),
    SHIM_AS("iswlower", f_iswlower), SHIM_AS("iswspace", f_iswspace), SHIM_AS("towupper", f_towupper),
    SHIM_AS("towlower", f_towlower),
    // locale
    P(localeconv), P(setlocale), SHIM_AS("newlocale", b_newlocale), SHIM_AS("uselocale", b_uselocale),
    SHIM_AS("freelocale", b_freelocale),
    SHIM_AS("iswalpha_l", l_iswalpha), SHIM_AS("iswblank_l", l_iswblank), SHIM_AS("iswcntrl_l", l_iswcntrl),
    SHIM_AS("iswdigit_l", l_iswdigit), SHIM_AS("iswlower_l", l_iswlower), SHIM_AS("iswprint_l", l_iswprint),
    SHIM_AS("iswpunct_l", l_iswpunct), SHIM_AS("iswspace_l", l_iswspace), SHIM_AS("iswupper_l", l_iswupper),
    SHIM_AS("iswxdigit_l", l_iswxdigit), SHIM_AS("towlower_l", l_towlower), SHIM_AS("towupper_l", l_towupper),
    SHIM_AS("strcoll_l", l_strcoll), SHIM_AS("wcscoll_l", l_wcscoll), SHIM_AS("strxfrm_l", l_strxfrm),
    SHIM_AS("wcsxfrm_l", l_wcsxfrm), SHIM_AS("strtold_l", l_strtold), SHIM_AS("strtoll_l", l_strtoll),
    SHIM_AS("strtoull_l", l_strtoull),
    // printf / scanf (non-FILE)
    P(printf), P(puts), P(putchar), P(sprintf), P(snprintf), P(vsnprintf), P(vasprintf), P(sscanf), P(vsscanf),
    P(perror),
    // math
    P(acos), P(acosf), P(asin), P(asinf), P(atan), P(atan2), P(atan2f), P(atanf), P(cos), P(cosf), P(exp),
    P(exp2), P(exp2f), P(expf), P(expm1), P(fmod), P(fmodf), P(frexp), P(hypotf), P(log), P(log10), P(log10f),
    P(log2), P(log2f), P(logf), P(lrint), P(lrintf), P(modf), P(modff), P(pow), P(powf), P(scalbn), P(scalbnf),
    P(sin), P(sincos), P(sincosf), P(sinf), P(tan), P(tanf), P(feholdexcept), P(fesetenv),
    // stdio with bionic __sF
    SHIM_DATA("__sF", g_bionic_sF),
    SHIM_AS("fprintf", b_fprintf), SHIM_AS("vfprintf", b_vfprintf), SHIM_AS("fputs", b_fputs),
    SHIM_AS("fputc", b_fputc), SHIM_AS("fwrite", b_fwrite), SHIM_AS("fread", b_fread), SHIM_AS("fgets", b_fgets),
    SHIM_AS("__fgets_chk", b_fgets_chk), SHIM_AS("fgetc", b_fgetc), SHIM_AS("getc", b_fgetc),
    SHIM_AS("ungetc", b_ungetc), SHIM_AS("fflush", b_fflush), SHIM_AS("fclose", b_fclose),
    SHIM_AS("feof", b_feof), SHIM_AS("ferror", b_ferror), SHIM_AS("clearerr", b_clearerr),
    SHIM_AS("fseek", b_fseek), SHIM_AS("fseeko", b_fseeko), SHIM_AS("ftell", b_ftell), SHIM_AS("ftello", b_ftello),
    SHIM_AS("fileno", b_fileno), SHIM_AS("setvbuf", b_setvbuf), SHIM_AS("fputwc", b_fputwc),
    SHIM_AS("getwc", b_getwc), SHIM_AS("ungetwc", b_ungetwc), SHIM_AS("fopen", b_fopen),
    SHIM_AS("fdopen", b_fdopen),
    // fortify + runtime
    SHIM_AS("__memcpy_chk", b_memcpy_chk), SHIM_AS("__memmove_chk", b_memmove_chk), SHIM_AS("__memset_chk", b_memset_chk),
    SHIM_AS("__strcpy_chk", b_strcpy_chk), SHIM_AS("__strncpy_chk", b_strncpy_chk), SHIM_AS("__strncpy_chk2", b_strncpy_chk2),
    SHIM_AS("__strlen_chk", b_strlen_chk), SHIM_AS("__strchr_chk", b_strchr_chk),
    SHIM_AS("__vsnprintf_chk", b_vsnprintf_chk), SHIM_AS("__vsprintf_chk", b_vsprintf_chk),
    SHIM_AS("__read_chk", b_read_chk), SHIM_AS("__open_2", b_open_2), SHIM_AS("__stack_chk_fail", b_stack_chk_fail),
    SHIM_AS("__assert2", b_assert2), SHIM_AS("__errno", b_errno),
    SHIM_AS("__cxa_atexit", b_cxa_atexit), SHIM_AS("__cxa_finalize", b_cxa_finalize),
    // files
    SHIM_AS("open", b_open), SHIM_AS("openat", b_openat), SHIM_AS("close", b_close), SHIM_AS("read", b_read),
    SHIM_AS("write", b_write), SHIM_AS("lseek", b_lseek), SHIM_AS("stat", b_stat), SHIM_AS("stat64", b_stat),
    SHIM_AS("lstat", b_stat), SHIM_AS("fstat", b_fstat), SHIM_AS("access", b_access), SHIM_AS("unlink", b_unlink),
    SHIM_AS("unlinkat", b_unlinkat), SHIM_AS("mkdir", b_mkdir), SHIM_AS("rmdir", b_rmdir), SHIM_AS("rename", b_rename),
    SHIM_AS("remove", b_remove), SHIM_AS("chdir", b_chdir), SHIM_AS("getcwd", b_getcwd),
    SHIM_AS("ftruncate", b_ftruncate), SHIM_AS("realpath", b_realpath), SHIM_AS("opendir", b_opendir),
    SHIM_AS("readdir", b_readdir), SHIM_AS("closedir", b_closedir), SHIM_AS("isatty", b_isatty),
    SHIM_AS("chmod", ret0), SHIM_AS("fchmod", ret0), SHIM_AS("fchmodat", ret0), SHIM_AS("futimens", ret0),
    SHIM_AS("utimensat", ret0), SHIM_AS("flock", ret0), SHIM_AS("fdatasync", ret0), SHIM_AS("madvise", ret0),
    SHIM_AS("mlock", ret0), SHIM_AS("nice", ret0), SHIM_AS("mprotect", b_mprotect), SHIM_AS("pathconf", b_pathconf),
    SHIM_AS("link", ret_enosys), SHIM_AS("symlink", ret_enosys), SHIM_AS("readlink", ret_enosys),
    SHIM_AS("truncate", ret_enosys), SHIM_AS("statfs", ret_enosys), SHIM_AS("statvfs", ret_enosys),
    SHIM_AS("fdopendir", b_null), SHIM_AS("mmap", b_mmap), SHIM_AS("munmap", b_munmap),
    SHIM_AS("memfd_create", ret_enosys), SHIM_AS("dup3", ret_enosys),
    SHIM_AS("sendfile", ret_enosys),
    SHIM_AS("tcgetattr", ret_enosys), SHIM_AS("tcsetattr", ret_enosys),
    SHIM_AS("inotify_init", ret_enosys), SHIM_AS("inotify_init1", ret_enosys), SHIM_AS("inotify_add_watch", ret_enosys),
    SHIM_AS("inotify_rm_watch", ret_enosys), 
    
    
    // processes (none on Horizon)
    SHIM_AS("fork", ret_enosys), SHIM_AS("execv", ret_enosys), SHIM_AS("execve", ret_enosys), SHIM_AS("system", ret_enosys),
    SHIM_AS("waitpid", ret_enosys), SHIM_AS("wait4", ret_enosys), SHIM_AS("waitid", ret_enosys), SHIM_AS("kill", ret_enosys),
    SHIM_AS("setsid", ret_enosys), SHIM_AS("prctl", ret0), SHIM_AS("syscall", ret_enosys),
    // time
    SHIM_AS("clock_gettime", b_clock_gettime), SHIM_AS("clock_nanosleep", b_clock_nanosleep),
    P(nanosleep), P(usleep), SHIM_AS("gettimeofday", b_gettimeofday), SHIM_AS("time", b_time), SHIM_AS("gmtime_r", b_gmtime_r),
    SHIM_AS("localtime_r", b_localtime_r), SHIM_AS("gmtime", b_gmtime), SHIM_AS("mktime", b_mktime),
    SHIM_AS("strftime", b_strftime), SHIM_AS("strftime_l", b_strftime_l), SHIM_AS("ctime", b_ctime),
    SHIM_AS("tzset", b_tzset), SHIM_DATA("timezone", b_timezone), SHIM_DATA("tzname", b_tzname),
    // system info
    SHIM_AS("sysconf", b_sysconf), SHIM_AS("getauxval", b_getauxval), SHIM_AS("getpagesize", b_getpagesize),
    SHIM_AS("gethostname", b_gethostname), SHIM_AS("uname", b_uname), SHIM_AS("getpid", b_getpid),
    SHIM_AS("getuid", b_getuid), SHIM_AS("geteuid", b_getuid), SHIM_AS("getgid", b_getuid), SHIM_AS("getegid", b_getuid),
    SHIM_AS("gettid", b_gettid), SHIM_AS("getpwuid_r", b_getpwuid_r), SHIM_AS("getpwnam_r", b_getpwuid_r),
    SHIM_AS("getgrgid", b_null),
    SHIM_AS("syslog", b_syslog), SHIM_AS("openlog", b_syslog), SHIM_AS("closelog", b_syslog),
    // signals / setjmp
    SHIM_AS("sigemptyset", b_sigemptyset), SHIM_AS("sigfillset", b_sigfillset), SHIM_AS("sigaddset", b_sigaddset),
    SHIM_AS("sigdelset", b_sigdelset), SHIM_AS("signal", b_signal), SHIM_AS("sigaction", ret0),
    SHIM_AS("sigprocmask", ret0), SHIM_AS("pthread_sigmask", ret0),
    SHIM_AS("setjmp", &shim_setjmp), SHIM_AS("sigsetjmp", &shim_setjmp), SHIM_AS("longjmp", &shim_longjmp),
    SHIM_AS("siglongjmp", &shim_longjmp),
};
const size_t g_shim_libc_count = sizeof g_shim_libc / sizeof g_shim_libc[0];
