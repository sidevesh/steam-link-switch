// The guest-visible ABI: struct layouts and constants as the *guest* (Android bionic, aarch64 LP64)
// sees them. Shared by the shim and by test/layout_test.c, which checks every layout and constant
// against real aarch64 Linux headers, so a mistake here fails the test instead of corrupting memory.
//
// Pure C, no libnx/newlib includes: it must compile on a Linux host.
#pragma once
#include <stddef.h>
#include <stdint.h>

// ---------------------------------------------------------------- errno (Linux numbers)
enum {
    LX_EPERM = 1, LX_ENOENT = 2, LX_ESRCH = 3, LX_EINTR = 4, LX_EIO = 5, LX_EAGAIN = 11, LX_ENOMEM = 12,
    LX_EACCES = 13, LX_EBUSY = 16, LX_EEXIST = 17, LX_ENODEV = 19, LX_EINVAL = 22, LX_ENOTTY = 25, LX_ERANGE = 34,
    LX_EDEADLK = 35, LX_ENAMETOOLONG = 36, LX_ENOLCK = 37, LX_ENOSYS = 38, LX_ENOTEMPTY = 39, LX_ELOOP = 40,
    LX_EOVERFLOW = 75, LX_EILSEQ = 84, LX_ENOTSOCK = 88, LX_EDESTADDRREQ = 89, LX_EMSGSIZE = 90,
    LX_EPROTOTYPE = 91, LX_ENOPROTOOPT = 92, LX_EPROTONOSUPPORT = 93, LX_EOPNOTSUPP = 95, LX_EAFNOSUPPORT = 97,
    LX_EADDRINUSE = 98, LX_EADDRNOTAVAIL = 99, LX_ENETDOWN = 100, LX_ENETUNREACH = 101, LX_ENETRESET = 102,
    LX_ECONNABORTED = 103, LX_ECONNRESET = 104, LX_ENOBUFS = 105, LX_EISCONN = 106, LX_ENOTCONN = 107,
    LX_ETIMEDOUT = 110, LX_ECONNREFUSED = 111, LX_EHOSTDOWN = 112, LX_EHOSTUNREACH = 113, LX_EALREADY = 114,
    LX_EINPROGRESS = 115, LX_ECANCELED = 125,
};

// ---------------------------------------------------------------- fcntl / open / misc
enum {
    LX_O_ACCMODE = 03, LX_O_CREAT = 0100, LX_O_EXCL = 0200, LX_O_TRUNC = 01000, LX_O_APPEND = 02000,
    LX_O_NONBLOCK = 04000, LX_O_CLOEXEC = 02000000,
    LX_F_GETFD = 1, LX_F_SETFD = 2, LX_F_GETFL = 3, LX_F_SETFL = 4,
    LX_AT_FDCWD = -100, LX_AT_REMOVEDIR = 0x200, LX_FIONBIO = 0x5421,
    LX_MAP_ANONYMOUS = 0x20, LX_TIMER_ABSTIME = 1,
};

// ---------------------------------------------------------------- sockets
enum {
    LX_AF_UNSPEC = 0, LX_AF_UNIX = 1, LX_AF_INET = 2, LX_AF_INET6 = 10,
    LX_SOCK_STREAM = 1, LX_SOCK_DGRAM = 2, LX_SOCK_NONBLOCK = 04000, LX_SOCK_CLOEXEC = 02000000, LX_SOCK_TYPE_MASK = 0xf,
    LX_SOL_SOCKET = 1, LX_IPPROTO_IP = 0, LX_IPPROTO_TCP = 6, LX_IPPROTO_UDP = 17, LX_IPPROTO_IPV6 = 41,
    LX_SO_REUSEADDR = 2, LX_SO_TYPE = 3, LX_SO_ERROR = 4, LX_SO_BROADCAST = 6, LX_SO_SNDBUF = 7, LX_SO_RCVBUF = 8,
    LX_SO_KEEPALIVE = 9, LX_SO_LINGER = 13, LX_SO_REUSEPORT = 15, LX_SO_RCVTIMEO = 20, LX_SO_SNDTIMEO = 21,
    LX_IP_TOS = 1, LX_IP_TTL = 2, LX_IP_MULTICAST_IF = 32, LX_IP_MULTICAST_TTL = 33, LX_IP_MULTICAST_LOOP = 34,
    LX_IP_ADD_MEMBERSHIP = 35, LX_IP_DROP_MEMBERSHIP = 36, LX_TCP_NODELAY = 1,
    LX_MSG_OOB = 1, LX_MSG_PEEK = 2, LX_MSG_DONTROUTE = 4, LX_MSG_TRUNC = 0x20, LX_MSG_DONTWAIT = 0x40,
    LX_MSG_WAITALL = 0x100, LX_MSG_NOSIGNAL = 0x4000,
    LX_POLLIN = 1, LX_POLLPRI = 2, LX_POLLOUT = 4, LX_POLLERR = 8, LX_POLLHUP = 0x10, LX_POLLNVAL = 0x20,
};

// Name lookup is where Android does NOT follow desktop Linux: its netdb.h is BSD's, with other values and
// with struct addrinfo's two pointers the other way round.
enum {
    B_AI_PASSIVE = 1, B_AI_CANONNAME = 2, B_AI_NUMERICHOST = 4, B_AI_NUMERICSERV = 8,
    B_EAI_AGAIN = 2, B_EAI_BADFLAGS = 3, B_EAI_FAIL = 4, B_EAI_FAMILY = 5, B_EAI_MEMORY = 6, B_EAI_NONAME = 8,
    B_EAI_SERVICE = 9,
    B_NI_NUMERICHOST = 2, B_NI_NAMEREQD = 4, B_NI_NUMERICSERV = 8,
};

typedef struct { uint16_t family, port; uint32_t addr; uint8_t zero[8]; } LSockIn;                  // sockaddr_in
typedef struct { uint16_t family, port; uint32_t flow; uint8_t addr[16]; uint32_t scope; } LSockIn6;  // sockaddr_in6
typedef struct { void *iov_base; size_t iov_len; } LIovec;
typedef struct { void *name; uint32_t namelen; LIovec *iov; size_t iovlen; void *control; size_t controllen; int flags; } LMsghdr;
typedef struct { size_t cmsg_len; int cmsg_level; int cmsg_type; } LCmsghdr;
typedef struct LAddrinfo {
    int ai_flags, ai_family, ai_socktype, ai_protocol;
    uint32_t ai_addrlen;
    char *ai_canonname;
    void *ai_addr; // points at Linux-layout storage right behind this struct
    struct LAddrinfo *ai_next;
} LAddrinfo;
typedef struct { int fd; short events, revents; } LPollfd;

// ---------------------------------------------------------------- files, time
typedef struct { // struct stat (aarch64, 128 bytes)
    uint64_t st_dev, st_ino;
    uint32_t st_mode, st_nlink, st_uid, st_gid;
    uint64_t st_rdev, pad1;
    int64_t st_size;
    int32_t st_blksize, pad2;
    int64_t st_blocks;
    int64_t at_s, at_ns, mt_s, mt_ns, ct_s, ct_ns;
    uint32_t unused4, unused5;
} BStat;
typedef struct { uint64_t d_ino; int64_t d_off; uint16_t d_reclen; uint8_t d_type; char d_name[256]; } BDirent;
typedef struct { int sec, min, hour, mday, mon, year, wday, yday, isdst; long gmtoff; const char *zone; } BTm;

// ---------------------------------------------------------------- pthread overlays
// bionic LP64 sizes: mutex 40, cond 48, rwlock 56, sem 32, attr 64, mutexattr/condattr/once 4, jmp_buf 256.
// We reinterpret the guest's storage as these (all smaller), keeping zero-initialisation valid.
#define BIONIC_SIZEOF_MUTEX 40
#define BIONIC_SIZEOF_COND 48
#define BIONIC_SIZEOF_RWLOCK 56
#define BIONIC_SIZEOF_SEM 32
#define BIONIC_SIZEOF_ATTR 64
#define BIONIC_SIZEOF_JMPBUF 256
typedef struct { uint32_t flags; uint32_t lock; uint32_t owner; uint32_t count; } GMutex;
typedef struct { uint32_t cv; uint32_t clock; } GCond;
typedef struct { uint32_t count; uint32_t m; uint32_t cv; } GSem;
typedef struct { uint32_t flags; uint32_t pad; void *stack_base; size_t stack_size; uint8_t rest[40]; } GAttr;
#define SHIM_JMPBUF_USED 168 // x19-x30 (96) + sp (8) + d8-d15 (64); see shim_asm.s

_Static_assert(sizeof(BStat) == 128, "BStat");
_Static_assert(sizeof(BDirent) == 280, "BDirent");
_Static_assert(sizeof(BTm) == 56, "BTm");
_Static_assert(sizeof(LSockIn) == 16 && sizeof(LSockIn6) == 28, "sockaddr");
_Static_assert(sizeof(LMsghdr) == 56 && sizeof(LCmsghdr) == 16 && sizeof(LIovec) == 16, "msghdr");
_Static_assert(sizeof(LAddrinfo) == 48 && offsetof(LAddrinfo, ai_canonname) == 24 && offsetof(LAddrinfo, ai_addr) == 32,
               "bionic addrinfo");
_Static_assert(sizeof(GMutex) <= BIONIC_SIZEOF_MUTEX, "GMutex fits bionic pthread_mutex_t");
_Static_assert(sizeof(GCond) <= BIONIC_SIZEOF_COND, "GCond fits bionic pthread_cond_t");
_Static_assert(sizeof(GSem) <= BIONIC_SIZEOF_SEM, "GSem fits bionic sem_t");
_Static_assert(sizeof(GAttr) <= BIONIC_SIZEOF_ATTR, "GAttr fits bionic pthread_attr_t");
_Static_assert(SHIM_JMPBUF_USED <= BIONIC_SIZEOF_JMPBUF, "setjmp frame fits bionic jmp_buf");
