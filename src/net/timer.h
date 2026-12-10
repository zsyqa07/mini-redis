#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <atomic>
#include <map>
#include <unordered_map>

namespace mini_redis {

class Timer {
public:
    using Callback = std::function<void()>;

    Timer(uint64_t id, int64_t whenMicros, int64_t intervalMicros, Callback cb)
        : id_(id), when_(whenMicros), interval_(intervalMicros), cb_(std::move(cb)) {}

    uint64_t id() const { return id_; }
    int64_t  when() const { return when_; }
    int64_t  interval() const { return interval_; }
    bool     repeated() const { return interval_ > 0; }
    void     setWhen(int64_t w) { when_ = w; }

    void run() const { if (cb_) cb_(); }

private:
    uint64_t id_;
    int64_t  when_;
    int64_t  interval_;
    Callback cb_;
};

// 定时器队列：内部用一个 timerfd 挂进 EventLoop 的 epoll
// 所有操作都必须在 loop 线程执行（公共接口会自动切过去）
class TimerQueue {
public:
    using TimerPtr = std::shared_ptr<Timer>;

    explicit TimerQueue(class EventLoop* loop);
    ~TimerQueue();

    TimerQueue(const TimerQueue&) = delete;
    TimerQueue& operator=(const TimerQueue&) = delete;

    uint64_t addTimer(int64_t delayMs, Timer::Callback cb);          // 一次性
    uint64_t addRepeatingTimer(int64_t intervalMs, Timer::Callback cb);
    void     cancel(uint64_t id);

private:
    void handleRead();
    void addInLoop(TimerPtr t);
    void cancelInLoop(uint64_t id);
    void rearm();

    using TimerMap = std::multimap<int64_t, TimerPtr>;

    class EventLoop* loop_;
    int timerfd_;
    std::unique_ptr<class Channel> channel_;
    TimerMap timers_;                                                   // key = 到期时间
    std::unordered_map<uint64_t, TimerMap::iterator> index_;            // id → 迭代器，O(1) 取消
    std::atomic<uint64_t> nextId_{1};
};

} // namespace mini_redis