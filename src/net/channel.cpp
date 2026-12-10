#include "net/channel.h"

#include <sys/epoll.h>

#include "net/eventloop.h"

namespace mini_redis {

Channel::Channel(EventLoop* loop ,int fd)
    :loop_(loop), fd_(fd) {}

Channel::~Channel() {
    //必须先从epoll摘除，epoll_event.data.ptr指向本对象
    //对象销毁了，但内核还保留着指针，下次epoll_wait返回野指针直接崩溃
    loop_->removeChannel(this);
}

void Channel::update() {
    loop_->updateChannel(this);
}

void Channel::enableReading() {
    events_ |= EPOLLIN;
    update();
}

void Channel::disableReading() {
    events_ &= ~EPOLLIN;
    update();
}

void Channel::enableWriting() {
    events_ |= EPOLLOUT;
    update();
}

void Channel::disableWriting() {
    events_ &= ~EPOLLOUT;
    update();
}

void Channel::disableAll() {
    events_ = 0;
    update();
}

void Channel::handleEvent() {
    // 顺序有讲究：错误和挂断优先于读写
    if (revents_ & EPOLLERR) {
        if (errorCallback_) errorCallback_();
        return;
    }
    if (revents_ & EPOLLHUP) {
        if (closeCallback_) closeCallback_();
        return;
    }
    if (revents_ & (EPOLLIN | EPOLLPRI)) {
        if (readCallback_) readCallback_();
    }
    if (revents_ & EPOLLOUT) {
        if (writeCallback_) writeCallback_();
    }
}

}