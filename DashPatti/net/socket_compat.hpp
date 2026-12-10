// net/socket_compat.hpp — small POSIX/Winsock shim for the desktop builds (#48).
//
// Keeps the socket code readable on both platforms: Winsock needs WSAStartup,
// closesocket(), WSAPoll(), ioctlsocket() and WSAGetLastError(), while POSIX
// uses close(), poll(), fcntl() and errno. Everything else (socket/bind/
// listen/accept/connect/send/recv) has the same name on both.
#pragma once

#include <cstddef>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// Keep wingdi/winuser declarations (Rectangle(), DrawText(), CloseWindow(),
// ShowCursor(), LoadImage...) out of the way: they collide with raylib's
// symbols in translation units that include both.
#ifndef NOGDI
#define NOGDI
#endif
#ifndef NOUSER
#define NOUSER
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

// WSAPoll uses the same layout as pollfd but MSVC only defines the POLL*
// constants for WSAPoll. Alias the common POSIX names where they are missing.
#ifndef POLLIN
#define POLLIN POLLRDNORM
#endif
#ifndef POLLOUT
#define POLLOUT POLLWRNORM
#endif
#ifndef POLLERR
#define POLLERR POLLERR
#endif
#ifndef POLLHUP
#define POLLHUP POLLHUP
#endif
#ifndef POLLNVAL
#define POLLNVAL POLLNVAL
#endif

namespace dash {
namespace sock {

using handle = SOCKET;
using length = int;
using buffer_size = int;
using ssize = int;
using pollfd_t = WSAPOLLFD;

inline constexpr handle invalid = INVALID_SOCKET;

inline void ensureInit() {
    static const bool once = [] {
        WSADATA data;
        return ::WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    (void)once;
}
inline bool valid(handle h) { return h != INVALID_SOCKET; }
inline int closeSocket(handle h) { return ::closesocket(h); }
inline int lastError() { return ::WSAGetLastError(); }
inline bool wouldBlock(int e) { return e == WSAEWOULDBLOCK; }
inline bool inProgress(int e) { return e == WSAEINPROGRESS || e == WSAEWOULDBLOCK; }
inline bool interrupted(int e) { return e == WSAEINTR; }
inline int sendFlags() { return 0; }
inline int setNonBlocking(handle h) {
    u_long on = 1;
    return ::ioctlsocket(h, FIONBIO, &on);
}
inline void setNoSigPipe(handle) {}   // Windows has no SIGPIPE
inline int poll(pollfd_t* fds, unsigned long n, int timeout) {
    return ::WSAPoll(fds, n, timeout);
}

}  // namespace sock
}  // namespace dash

#else

#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

namespace dash {
namespace sock {

using handle = int;
using length = socklen_t;
using buffer_size = std::size_t;
using ssize = ssize_t;
using pollfd_t = struct pollfd;

inline constexpr handle invalid = -1;

inline void ensureInit() {}
inline bool valid(handle h) { return h >= 0; }
inline int closeSocket(handle h) { return ::close(h); }
inline int lastError() { return errno; }
inline bool wouldBlock(int e) { return e == EAGAIN || e == EWOULDBLOCK; }
inline bool inProgress(int e) { return e == EINPROGRESS; }
inline bool interrupted(int e) { return e == EINTR; }
inline int sendFlags() {
#ifdef MSG_NOSIGNAL
    return MSG_NOSIGNAL;
#else
    return 0;
#endif
}
inline int setNonBlocking(handle h) {
    const int flags = ::fcntl(h, F_GETFL, 0);
    return ::fcntl(h, F_SETFL, flags | O_NONBLOCK);
}
inline void setNoSigPipe(handle h) {
#ifdef SO_NOSIGPIPE
    int one = 1;
    ::setsockopt(h, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#else
    (void)h;   // Linux: MSG_NOSIGNAL on send() does the job
#endif
}
inline int poll(pollfd_t* fds, nfds_t n, int timeout) { return ::poll(fds, n, timeout); }

}  // namespace sock
}  // namespace dash

#endif
