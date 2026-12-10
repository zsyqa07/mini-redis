#include "net/timer.h"

#include <sys/timerfd.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

#include "base/timestamp.h"
#include "net/channel.h"
#include "net/eventloop.h"

namespace mini_redis {

TimerQueue::TimerQueue(EventLoop* loop)
    : loop_(loop),
      timerfd_(::timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC)),
      channel_(std::make_unique<Channel>(loop, timerfd_)) {
    if (timerfd_ < 0) {
        ::perror("timerfd_create");
        std::abort();
    }
    channel_->setReadCallback([this] { handleRead(); });
    channel_->enableReading();
}

TimerQueue::~TimerQueue() {
    channel_->disableAll();
    ::close(timerfd_);
}

uint64_t TimerQueue::addTimer(int64_t delayMs, Timer::Callback cb) {
    const uint64_t id = nextId_.fetch_add(1, std::memory_order_relaxed);
    auto t = std::make_shared<Timer>(id, nowMicros() + delayMs * 1000, 0, std::move(cb));
    if (loop_->isInLoop()) {
        addInLoop(t);
    } else {
        loop_->queueInLoop([this, t] { addInLoop(t); });
    }
    return id;
}

uint64_t TimerQueue::addRepeatingTimer(int64_t intervalMs, Timer::Callback cb) {
    const uint64_t id = nextId_.fetch_add(1, std::memory_order_relaxed);
    auto t = std::make_shared<Timer>(id, nowMicros() + intervalMs * 1000,
                                    intervalMs * 1000, std::move(cb));
    if (loop_->isInLoop()) {
        addInLoop(t);
    } else {
        loop_->queueInLoop([this, t] { addInLoop(t); });
    }
    return id;
}

void TimerQueue::addInLoop(TimerPtr t) {
    index_[t->id()] = timers_.emplace(t->when(), t);
    rearm();
}

void TimerQueue::cancel(uint64_t id) {
    if (loop_->isInLoop()) {
        cancelInLoop(id);
    } else {
        loop_->queueInLoop([this, id] { cancelInLoop(id); });
    }
}

void TimerQueue::cancelInLoop(uint64_t id) {
    const auto it = index_.find(id);
    if (it == index_.end()) return;
    timers_.erase(it->second);
    index_.erase(it);
    rearm();
}

void TimerQueue::handleRead() {
    uint64_t expirations = 0;
    const ssize_t n = ::read(timerfd_, &expirations, sizeof expirations);
    if (n != static_cast<ssize_t>(sizeof expirations)) {
        ::perror("read timerfd");
    }

    const int64_t now = nowMicros();

    // 先把到期的都摘出来，再逐个执行：
    // 回调里可能 add/cancel，直接边遍历边改会迭代器失效
    std::vector<TimerPtr> expired;
    for (auto it = timers_.begin(); it != timers_.end();) {
        if (it->first > now) break;
        const TimerPtr t = it->second;
        index_.erase(t->id());
        it = timers_.erase(it);
        expired.push_back(t);
    }

    for (const auto& t : expired) {
        t->run();
        if (t->repeated()) {
            t->setWhen(now + t->interval());   // 以 now 为基准，避免误差累积
            addInLoop(t);
        }
    }
    rearm();
}

void TimerQueue::rearm() {
    struct itimerspec spec;
    std::memset(&spec, 0, sizeof spec);

    if (!timers_.empty()) {
        int64_t delta = timers_.begin()->first - nowMicros();
        if (delta < 1) delta = 1;
        spec.it_value.tv_sec  = delta / 1000000;
        spec.it_value.tv_nsec = (delta % 1000000) * 1000;
    }
    // it_value 全 0 = 解除定时（没有待触发的定时器时不空转）
    if (::timerfd_settime(timerfd_, 0, &spec, nullptr) < 0) {
        ::perror("timerfd_settime");
    }
}

} // namespace mini_redis