// Compile-time check that the guest ABI in source/shim/guest_abi.h matches real aarch64 Linux
// (the same generic kernel layout bionic uses). Nothing runs; if this file compiles, it passes.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stddef.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "shim/guest_abi.h"

#define SAME_SIZE(a, b) _Static_assert(sizeof(a) == sizeof(b), "size of " #a " != " #b)
#define SAME_OFF(T, f, G, g) _Static_assert(offsetof(T, f) == offsetof(G, g), "offset " #T "." #f " != " #G "." #g)
#define SAME_VAL(a, b) _Static_assert((a) == (b), #a " != " #b)

// ---- struct stat
SAME_SIZE(BStat, struct stat);
SAME_OFF(BStat, st_dev, struct stat, st_dev);   SAME_OFF(BStat, st_ino, struct stat, st_ino);
SAME_OFF(BStat, st_mode, struct stat, st_mode); SAME_OFF(BStat, st_nlink, struct stat, st_nlink);
SAME_OFF(BStat, st_uid, struct stat, st_uid);   SAME_OFF(BStat, st_gid, struct stat, st_gid);
SAME_OFF(BStat, st_rdev, struct stat, st_rdev); SAME_OFF(BStat, st_size, struct stat, st_size);
SAME_OFF(BStat, st_blksize, struct stat, st_blksize); SAME_OFF(BStat, st_blocks, struct stat, st_blocks);
SAME_OFF(BStat, at_s, struct stat, st_atim);    SAME_OFF(BStat, mt_s, struct stat, st_mtim);
SAME_OFF(BStat, ct_s, struct stat, st_ctim);
// ---- dirent / tm
SAME_SIZE(BDirent, struct dirent);
SAME_OFF(BDirent, d_ino, struct dirent, d_ino);   SAME_OFF(BDirent, d_off, struct dirent, d_off);
SAME_OFF(BDirent, d_reclen, struct dirent, d_reclen); SAME_OFF(BDirent, d_type, struct dirent, d_type);
SAME_OFF(BDirent, d_name, struct dirent, d_name);
SAME_SIZE(BTm, struct tm);
SAME_OFF(BTm, sec, struct tm, tm_sec);  SAME_OFF(BTm, isdst, struct tm, tm_isdst);
SAME_OFF(BTm, gmtoff, struct tm, tm_gmtoff); SAME_OFF(BTm, zone, struct tm, tm_zone);
// ---- sockets
SAME_SIZE(LSockIn, struct sockaddr_in);
SAME_OFF(LSockIn, family, struct sockaddr_in, sin_family); SAME_OFF(LSockIn, port, struct sockaddr_in, sin_port);
SAME_OFF(LSockIn, addr, struct sockaddr_in, sin_addr);
SAME_SIZE(LSockIn6, struct sockaddr_in6);
SAME_OFF(LSockIn6, port, struct sockaddr_in6, sin6_port); SAME_OFF(LSockIn6, flow, struct sockaddr_in6, sin6_flowinfo);
SAME_OFF(LSockIn6, addr, struct sockaddr_in6, sin6_addr); SAME_OFF(LSockIn6, scope, struct sockaddr_in6, sin6_scope_id);
SAME_SIZE(LIovec, struct iovec);
SAME_SIZE(LMsghdr, struct msghdr);
SAME_OFF(LMsghdr, name, struct msghdr, msg_name);       SAME_OFF(LMsghdr, namelen, struct msghdr, msg_namelen);
SAME_OFF(LMsghdr, iov, struct msghdr, msg_iov);         SAME_OFF(LMsghdr, iovlen, struct msghdr, msg_iovlen);
SAME_OFF(LMsghdr, control, struct msghdr, msg_control); SAME_OFF(LMsghdr, controllen, struct msghdr, msg_controllen);
SAME_OFF(LMsghdr, flags, struct msghdr, msg_flags);
SAME_SIZE(LCmsghdr, struct cmsghdr);
SAME_OFF(LCmsghdr, cmsg_level, struct cmsghdr, cmsg_level); SAME_OFF(LCmsghdr, cmsg_type, struct cmsghdr, cmsg_type);
// struct addrinfo and its constants are bionic's, not these headers': guest_abi.h asserts them itself.
SAME_SIZE(LPollfd, struct pollfd);
SAME_OFF(LPollfd, events, struct pollfd, events); SAME_OFF(LPollfd, revents, struct pollfd, revents);
_Static_assert(sizeof(fd_set) == 128, "guest fd_set is 1024 bits; shim_net.c packs it as 64-bit words");

// ---- constants
SAME_VAL(LX_EPERM, EPERM); SAME_VAL(LX_ENOENT, ENOENT); SAME_VAL(LX_EINTR, EINTR); SAME_VAL(LX_EAGAIN, EAGAIN);
SAME_VAL(LX_ENOMEM, ENOMEM); SAME_VAL(LX_EACCES, EACCES); SAME_VAL(LX_EBUSY, EBUSY); SAME_VAL(LX_EEXIST, EEXIST);
SAME_VAL(LX_ENODEV, ENODEV); SAME_VAL(LX_EINVAL, EINVAL); SAME_VAL(LX_ENOTTY, ENOTTY); SAME_VAL(LX_ERANGE, ERANGE);
SAME_VAL(LX_EDEADLK, EDEADLK); SAME_VAL(LX_ENAMETOOLONG, ENAMETOOLONG); SAME_VAL(LX_ENOLCK, ENOLCK);
SAME_VAL(LX_ENOSYS, ENOSYS); SAME_VAL(LX_ENOTEMPTY, ENOTEMPTY); SAME_VAL(LX_ELOOP, ELOOP);
SAME_VAL(LX_EOVERFLOW, EOVERFLOW); SAME_VAL(LX_EILSEQ, EILSEQ); SAME_VAL(LX_ENOTSOCK, ENOTSOCK);
SAME_VAL(LX_EDESTADDRREQ, EDESTADDRREQ); SAME_VAL(LX_EMSGSIZE, EMSGSIZE); SAME_VAL(LX_EPROTOTYPE, EPROTOTYPE);
SAME_VAL(LX_ENOPROTOOPT, ENOPROTOOPT); SAME_VAL(LX_EPROTONOSUPPORT, EPROTONOSUPPORT);
SAME_VAL(LX_EOPNOTSUPP, EOPNOTSUPP); SAME_VAL(LX_EAFNOSUPPORT, EAFNOSUPPORT); SAME_VAL(LX_EADDRINUSE, EADDRINUSE);
SAME_VAL(LX_EADDRNOTAVAIL, EADDRNOTAVAIL); SAME_VAL(LX_ENETDOWN, ENETDOWN); SAME_VAL(LX_ENETUNREACH, ENETUNREACH);
SAME_VAL(LX_ENETRESET, ENETRESET); SAME_VAL(LX_ECONNABORTED, ECONNABORTED); SAME_VAL(LX_ECONNRESET, ECONNRESET);
SAME_VAL(LX_ENOBUFS, ENOBUFS); SAME_VAL(LX_EISCONN, EISCONN); SAME_VAL(LX_ENOTCONN, ENOTCONN);
SAME_VAL(LX_ETIMEDOUT, ETIMEDOUT); SAME_VAL(LX_ECONNREFUSED, ECONNREFUSED); SAME_VAL(LX_EHOSTDOWN, EHOSTDOWN);
SAME_VAL(LX_EHOSTUNREACH, EHOSTUNREACH); SAME_VAL(LX_EALREADY, EALREADY); SAME_VAL(LX_EINPROGRESS, EINPROGRESS);
SAME_VAL(LX_ECANCELED, ECANCELED);
SAME_VAL(LX_O_ACCMODE, O_ACCMODE); SAME_VAL(LX_O_CREAT, O_CREAT); SAME_VAL(LX_O_EXCL, O_EXCL); SAME_VAL(LX_O_TRUNC, O_TRUNC);
SAME_VAL(LX_O_APPEND, O_APPEND); SAME_VAL(LX_O_NONBLOCK, O_NONBLOCK); SAME_VAL(LX_O_CLOEXEC, O_CLOEXEC);
SAME_VAL(LX_F_GETFD, F_GETFD); SAME_VAL(LX_F_SETFD, F_SETFD); SAME_VAL(LX_F_GETFL, F_GETFL); SAME_VAL(LX_F_SETFL, F_SETFL);
SAME_VAL(LX_AT_FDCWD, AT_FDCWD); SAME_VAL(LX_AT_REMOVEDIR, AT_REMOVEDIR); SAME_VAL(LX_FIONBIO, FIONBIO);
SAME_VAL(LX_MAP_ANONYMOUS, MAP_ANONYMOUS); SAME_VAL(LX_TIMER_ABSTIME, TIMER_ABSTIME);
SAME_VAL(LX_AF_UNSPEC, AF_UNSPEC); SAME_VAL(LX_AF_UNIX, AF_UNIX); SAME_VAL(LX_AF_INET, AF_INET); SAME_VAL(LX_AF_INET6, AF_INET6);
SAME_VAL(LX_SOCK_STREAM, SOCK_STREAM); SAME_VAL(LX_SOCK_DGRAM, SOCK_DGRAM); SAME_VAL(LX_SOCK_NONBLOCK, SOCK_NONBLOCK);
SAME_VAL(LX_SOCK_CLOEXEC, SOCK_CLOEXEC);
SAME_VAL(LX_SOL_SOCKET, SOL_SOCKET); SAME_VAL(LX_IPPROTO_IP, IPPROTO_IP); SAME_VAL(LX_IPPROTO_TCP, IPPROTO_TCP);
SAME_VAL(LX_IPPROTO_UDP, IPPROTO_UDP); SAME_VAL(LX_IPPROTO_IPV6, IPPROTO_IPV6);
SAME_VAL(LX_SO_REUSEADDR, SO_REUSEADDR); SAME_VAL(LX_SO_TYPE, SO_TYPE); SAME_VAL(LX_SO_ERROR, SO_ERROR);
SAME_VAL(LX_SO_BROADCAST, SO_BROADCAST); SAME_VAL(LX_SO_SNDBUF, SO_SNDBUF); SAME_VAL(LX_SO_RCVBUF, SO_RCVBUF);
SAME_VAL(LX_SO_KEEPALIVE, SO_KEEPALIVE); SAME_VAL(LX_SO_LINGER, SO_LINGER); SAME_VAL(LX_SO_REUSEPORT, SO_REUSEPORT);
SAME_VAL(LX_SO_RCVTIMEO, SO_RCVTIMEO); SAME_VAL(LX_SO_SNDTIMEO, SO_SNDTIMEO);
SAME_VAL(LX_IP_TOS, IP_TOS); SAME_VAL(LX_IP_TTL, IP_TTL); SAME_VAL(LX_IP_MULTICAST_IF, IP_MULTICAST_IF);
SAME_VAL(LX_IP_MULTICAST_TTL, IP_MULTICAST_TTL); SAME_VAL(LX_IP_MULTICAST_LOOP, IP_MULTICAST_LOOP);
SAME_VAL(LX_IP_ADD_MEMBERSHIP, IP_ADD_MEMBERSHIP); SAME_VAL(LX_IP_DROP_MEMBERSHIP, IP_DROP_MEMBERSHIP);
SAME_VAL(LX_TCP_NODELAY, TCP_NODELAY);
SAME_VAL(LX_MSG_OOB, MSG_OOB); SAME_VAL(LX_MSG_PEEK, MSG_PEEK); SAME_VAL(LX_MSG_DONTROUTE, MSG_DONTROUTE);
SAME_VAL(LX_MSG_TRUNC, MSG_TRUNC); SAME_VAL(LX_MSG_DONTWAIT, MSG_DONTWAIT); SAME_VAL(LX_MSG_WAITALL, MSG_WAITALL);
SAME_VAL(LX_MSG_NOSIGNAL, MSG_NOSIGNAL);
SAME_VAL(LX_POLLIN, POLLIN); SAME_VAL(LX_POLLPRI, POLLPRI); SAME_VAL(LX_POLLOUT, POLLOUT); SAME_VAL(LX_POLLERR, POLLERR);
SAME_VAL(LX_POLLHUP, POLLHUP); SAME_VAL(LX_POLLNVAL, POLLNVAL);

int main(void) { return 0; }
