#pragma once

#include<functional>

namespace mini_redis {

class EventLoop;

// Channel = 一个 fd + 关注的事件 + 就绪时的回调。
// 不直接接触 epoll：只声明关心读/写/错误/关闭，由 EventLoop 转给 Poller。
class Channel {
public:
    using EventCallback = std::function<void()>;

    Channel(EventLoop* loop, int fd);
    ~Channel();

    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;

    //由EventLoop在fd就绪后调用，根据revents_分发到对应回调
    void handleEvent();

    void setReadCallback(EventCallback cb) { readCallback_ = std::move(cb); }
    void setWriteCallback(EventCallback cb) { writeCallback_ = std::move(cb); }
    void setErrorCallback(EventCallback cb) { errorCallback_ = std::move(cb); }
    void setCloseCallback(EventCallback cb) { closeCallback_ = std::move(cb); }

    int fd () const     { return fd_; }
    int events() const  { return events_; }
    void setRevents(int revt) { revents_ = revt; }

    bool isNoneEvent() const { return events_ == 0; }


    void enableReading();
    void disableReading();
    void enableWriting();
    void disableWriting();
    void disableAll();

private:
    // 关注的事件集合变化时通知 EventLoop，由它转给 Poller。
    void update();

    EventLoop* loop_;
    const int  fd_;
    int        events_ = 0;     // 关注的事件（EPOLLIN / EPOLLOUT）
    int        revents_ = 0;    // 内核返回的就绪事件

    EventCallback readCallback_;
    EventCallback writeCallback_;
    EventCallback errorCallback_;
    EventCallback closeCallback_;
};

}//namespace mini_redis
