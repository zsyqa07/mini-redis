#include "net/poller.h"

#include <sys/epoll.h>
#include <time.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "net/channel.h"
#include "base/timestamp.h"

namespace mini_redis {

Poller::Poller(EventLoop* loop)
    : loop_(loop),
      epollFd_(::epoll_create1(EPOLL_CLOEXEC)),
      events_(16) {
    if (epollFd_ < 0) {
        // epoll 创建失败是致命的：后面每个操作都会带着无效 fd 跑，
        // 早死早发现，比带着半死状态运行好。
        ::perror("epoll_create1");
        std::abort();
    }
}

Poller::~Poller() {
    ::close(epollFd_);
}

int64_t Poller::poll(int timeoutMs, ChannelList* activeChannels) {
    const int numEvents = ::epoll_wait(epollFd_, events_.data(),
                                       static_cast<int>(events_.size()),
                                       timeoutMs);
    const int64_t now = nowMicros();

    if (numEvents > 0) {
        fillActiveChannels(numEvents, activeChannels);
        // 一次拿满了，说明可能还有更多事件没被装下：翻倍。
        // 这是最简单的增长策略，配合下面的复用，稳态下零分配。
        if (static_cast<size_t>(numEvents) == events_.size()) {
            events_.resize(events_.size() * 2);
        }
    } else if (numEvents < 0) {
        if (errno != EINTR) {
            // EINTR 不算错误：任何信号都会打断 epoll_wait，
            // 当成错误退出的话，一个无关信号就能打死服务器。
            ::perror("epoll_wait");
        }
    }
    return now;
}

void Poller::fillActiveChannels(int numEvents, ChannelList* activeChannels) const {
    for (int i = 0; i < numEvents; ++i) {
        auto* ch = static_cast<Channel*>(events_[i].data.ptr);
        ch->setRevents(static_cast<int>(events_[i].events));
        activeChannels->push_back(ch);
    }
}

void Poller::updateChannel(Channel* channel) {
    const int fd = channel->fd();
    const auto it = channels_.find(fd);

    struct epoll_event ev;
    std::memset(&ev, 0, sizeof ev);
    ev.events = static_cast<uint32_t>(channel->events());
    ev.data.ptr = channel;

    if (it == channels_.end()) {
        if (channel->isNoneEvent()) {
            return;  // 不关心任何事件，也没注册过：无事可做
        }
        if (::epoll_ctl(epollFd_, EPOLL_CTL_ADD, fd, &ev) < 0) {
            ::perror("epoll_ctl ADD");
            return;
        }
        channels_.emplace(fd, channel);
    } else {
        if (channel->isNoneEvent()) {
            removeChannel(channel);  // 兴趣集清空 = 注销
            return;
        }
        if (::epoll_ctl(epollFd_, EPOLL_CTL_MOD, fd, &ev) < 0) {
            ::perror("epoll_ctl MOD");
            return;
        }
    }
}

void Poller::removeChannel(Channel* channel) {
    const auto it = channels_.find(channel->fd());
    if (it == channels_.end()) {
        return;  // 幂等：没注册过也当成功
    }
    // Linux 2.6.9 之后 DEL 会忽略 event 参数，传 nullptr 即可
    if (::epoll_ctl(epollFd_, EPOLL_CTL_DEL, channel->fd(), nullptr) < 0) {
        ::perror("epoll_ctl DEL");
    }
    channels_.erase(it);
}

bool Poller::hasChannel(Channel* channel) const {
    return channels_.find(channel->fd()) != channels_.end();
}

} // namespace mini_redis
