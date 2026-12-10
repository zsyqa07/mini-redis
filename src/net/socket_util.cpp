#include "net/socket_util.h"

#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>

namespace mini_redis::net {

namespace {

[[noreturn]] void die(const char* what) {
    ::perror(what);
    std::abort();
}

}  // namespace

int createNonblockingSocket() {
    // SOCK_NONBLOCK + SOCK_CLOEXEC：一步到位，避免 fork/exec 时 fd 泄漏
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) die("socket");
    return fd;
}

void setReuseAddr(int fd) {
    int on = 1;
    if (::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on) < 0) {
        die("SO_REUSEADDR");
    }
}

void bindListen(int fd, uint16_t port, int backlog) {
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) < 0) die("bind");
    if (::listen(fd, backlog) < 0) die("listen");
}

uint16_t localPort(int fd) {
    sockaddr_in addr{};
    socklen_t len = sizeof addr;
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len) < 0) die("getsockname");
    return ntohs(addr.sin_port);
}

int acceptNonblocking(int listenFd) {
    sockaddr_in addr{};
    socklen_t len = sizeof addr;
    const int fd = ::accept4(listenFd, reinterpret_cast<sockaddr*>(&addr), &len,
                             SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (fd < 0) {
        // EAGAIN/EWOULDBLOCK 是"暂时没有更多连接"，不报错
        if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            ::perror("accept4");
        }
        return -1;
    }
    // 游戏/实时场景关掉 Nagle：延迟优先于带宽
    int on = 1;
    ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
    return fd;
}

} // namespace mini_redis::net