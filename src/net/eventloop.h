#pragma once

#include<atomic>
#include<functional>
#include<memory>
#include<mutex>
#include<thread>
#include<vector>

namespace mini_redis {

class Channel;
class Poller;
class TimerQueue;

//EventLoop=一个线程的事件循环
//它持有Poller（等待事件）、一个唤醒fd、一个线程任务队列
class EventLoop {
public:
    using Functor = std::function<void()>;

    EventLoop();
    ~EventLoop();

    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    //运行循环，直到quit()
    void loop();
    //退出循环（可从其他线程调用）
    void quit();

    //如果在当前loop线程，立即执行，否则排队并唤醒
    void runInLoop(Functor cb);
    //无条件排队并唤醒（线程安全）
    void queueInLoop(Functor cb);

    bool isInLoop() const;
    void assertInLoop() const;

    //转给Poller，只在loop线程调用
    void updateChannel(Channel* channel);
    void removeChannel(Channel* channel);


    uint64_t runAfter(int delayMs, Functor cb);
    uint64_t runRepeating(int intervalMs, Functor cb);
    void     cancelTimer(uint64_t id);
    
private:
    void wakeup();
    void handleWakeupRead();
    void doPendingFunctors();

    std::atomic<bool> quit_{false};
    //防止“在doPendingFunctors里再次queueInLoop"时无限递归
    std::atomic<bool> callingPendingFunctors_{false};

    const std::thread::id threadId_;

    std::unique_ptr<TimerQueue> timerQueue_;
    std::unique_ptr<Poller>  poller_;
    std::unique_ptr<Channel> wakeupChannel_;
    int                      wakeupFd_;

    std::mutex mutex_;
    std::vector<Functor> pendingFunctors_;

};

}