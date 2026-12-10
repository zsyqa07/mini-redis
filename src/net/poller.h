#pragma once

#include<sys/epoll.h>

#include<cstdint>
#include<map>
#include<vector>

namespace mini_redis {

class Channel;
class EventLoop;

//Poller只负责一件事，把就绪的fd翻译成活跃的channel列表
//不认识回调、协议、业务
class Poller {
public:
    using ChannelList = std::vector<Channel*>;

    explicit Poller(EventLoop* loop);
    ~Poller();

    //阻塞等待，最多timeoutMs毫秒，-1=永久
    //就绪的Channel追加到activeChannels，返回本次醒来的微秒时间戳
    //返回的时间戳而不是让调用方各取当前时间，一次唤醒可能有上千个事件
    //他们属于同一时刻应该共享同一时间点
    int64_t poll(int timeoutMs, ChannelList* activeChannels);

    //幂等，未注册则ADD，已经注册则MOD，ADD/MOD由Poller判断，Channel不管
    void updateChannel(Channel* channel);

    //从epoll摘除并删除映射
    //Channel析构前必须调用，否则内核会指向已经销毁对象的指针
    void removeChannel(Channel* channel);

    bool hasChannel(Channel* channel) const;

private:
    //把event_[0..numEvents)里的data.ptr收集到activeChannels
    void fillActiveChannels(int numEvents, ChannelList* activeChannels) const;

    using ChannelMap = std::map<int, Channel*>;

    // 保留：后续可用于断言/日志；目前只赋值不读取
    [[maybe_unused]] EventLoop* loop_;
    int epollFd_;
    ChannelMap channels_;
    //复用的接受缓冲区，用vector成员而不是每次pool重建
    //避免每次唤醒都做一次堆分配
    std::vector<struct epoll_event> events_;
};

}//namespace mini_redis
