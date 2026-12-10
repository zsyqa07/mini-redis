#include "net/eventloop.h"

#include <sys/eventfd.h>
#include <unistd.h>

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <utility>

#include "net/channel.h"
#include "net/poller.h"
#include "net/timer.h"

namespace mini_redis {

namespace {

int createEventfd() {
    const int fd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (fd < 0) {
        ::perror("eventfd");
        std::abort();
    }
    return fd;
}

}  // namespace

EventLoop::EventLoop()
    : threadId_(std::this_thread::get_id()),
      poller_(std::make_unique<Poller>(this)),
      wakeupChannel_(nullptr),
      wakeupFd_(createEventfd()) {
    wakeupChannel_ = std::make_unique<Channel>(this, wakeupFd_);
    wakeupChannel_->setReadCallback([this] { handleWakeupRead(); });
    wakeupChannel_->enableReading();

    timerQueue_ = std::make_unique<TimerQueue>(this);
}

EventLoop::~EventLoop() {
    timerQueue_.reset();
    // 先销毁 Channel：它的析构会把自己从 epoll 摘除（此时 poller_ 还活着）。
    // 再关 fd：fd 归 EventLoop 管，不归 Channel 管。
    wakeupChannel_.reset();
    ::close(wakeupFd_);
}

void EventLoop::loop() {
    assertInLoop();
    std::vector<Channel*> activeChannels;   // 复用，避免每轮分配
    while (!quit_.load(std::memory_order_relaxed)) {
        activeChannels.clear();
        poller_->poll(-1, &activeChannels);
        for (Channel* ch : activeChannels) {
            ch->handleEvent();
        }
        doPendingFunctors();
    }
}

void EventLoop::quit() {
    quit_.store(true, std::memory_order_relaxed);
    // 在别的线程调用时，必须唤醒：否则 epoll_wait 还在永久阻塞。
    if (!isInLoop()) {
        wakeup();
    }
}

void EventLoop::runInLoop(Functor cb) {
    if (isInLoop()) {
        cb();                       // 已经在 loop 线程：直接执行，不用排队
    } else {
        queueInLoop(std::move(cb)); // 跨线程：排队 + 唤醒
    }
}

void EventLoop::queueInLoop(Functor cb) {
    {
        std::lock_guard<std::mutex> lk(mutex_);
        pendingFunctors_.push_back(std::move(cb));
    }
    // 两种情况要唤醒：
    //  1) 跨线程：IO 线程睡着，不唤醒任务永远不执行
    //  2) 正在 doPendingFunctors 中：新任务要等下一轮 poll，
    //     而下一轮 poll 可能永久阻塞 —— 必须让它立刻返回
    if (!isInLoop() || callingPendingFunctors_.load(std::memory_order_relaxed)) {
        wakeup();
    }
}

void EventLoop::doPendingFunctors() {
    std::vector<Functor> functors;
    struct Guard {
        std::atomic<bool>& flag;
        ~Guard() { flag.store(false, std::memory_order_relaxed); }
    } guard{callingPendingFunctors_};

    callingPendingFunctors_.store(true, std::memory_order_relaxed);
    {
        // 锁只保护 swap，不包住执行：
        // 否则回调里再调 queueInLoop 会造成同锁二次加锁 → 死锁
        std::lock_guard<std::mutex> lk(mutex_);
        functors.swap(pendingFunctors_);
    }
    for (auto& f : functors) {
        f();
    }
}

bool EventLoop::isInLoop() const {
    return threadId_ == std::this_thread::get_id();
}

void EventLoop::assertInLoop() const {
    assert(isInLoop());
}

void EventLoop::wakeup() {
    const uint64_t one = 1;
    const ssize_t n = ::write(wakeupFd_, &one, sizeof one);
    if (n != static_cast<ssize_t>(sizeof one)) {
        ::perror("write eventfd");
    }
}

void EventLoop::handleWakeupRead() {
    uint64_t value = 0;
    const ssize_t n = ::read(wakeupFd_, &value, sizeof value);
    if (n != static_cast<ssize_t>(sizeof value)) {
        ::perror("read eventfd");
    }
}

void EventLoop::updateChannel(Channel* channel) {
    poller_->updateChannel(channel);
}

void EventLoop::removeChannel(Channel* channel) {
    poller_->removeChannel(channel);
}


uint64_t EventLoop::runAfter(int delayMs, Functor cb) {
    return timerQueue_->addTimer(delayMs, std::move(cb));
}

uint64_t EventLoop::runRepeating(int intervalMs, Functor cb) {
    return timerQueue_->addRepeatingTimer(intervalMs, std::move(cb));
}

void EventLoop::cancelTimer(uint64_t id) {
    timerQueue_->cancel(id);
}

} // namespace mini_redis