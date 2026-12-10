#include "net/acceptor.h"

#include <unistd.h>

#include "net/eventloop.h"
#include "net/socket_util.h"

namespace mini_redis {

Acceptor::Acceptor(EventLoop* loop, uint16_t port)
    :loop_(loop),
     listenFd_(net::createNonblockingSocket()),
     acceptChannel_(loop, listenFd_) {
    net::setReuseAddr(listenFd_);
    net::bindListen(listenFd_, port);

    acceptChannel_.setReadCallback([this] {handleRead(); });
    acceptChannel_.enableReading();
}

Acceptor::~Acceptor() {
    acceptChannel_.disableAll();  //先从epoll摘除
    ::close(listenFd_);
}

uint16_t Acceptor::port() const {
    return net::localPort(listenFd_);
}

void Acceptor::handleRead() {
    //关键，ET模式下必须循环accept到EAGIN
    //只accept一次的话，一次性注入多次链接时，剩下的永远不会通知你
    for(;;) {
        const int fd = net::acceptNonblocking(listenFd_);
        if(fd < 0) {
            break;
        }
        if(cb_) {
            cb_(fd);
        } else {
            ::close(fd);
        }
    }
}

}   //namespace mini_redis