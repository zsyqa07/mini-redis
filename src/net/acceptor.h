#pragma once

#include <cstdint>
#include <functional>

#include "net/channel.h"

namespace mini_redis {

class EventLoop;

// Acceptor 只管一件事：监听端口，把新连接变成 fd 交出去。
// 它不创建 Channel、不管连接生命周期 —— 那是上层的事。
class Acceptor {
public:
    using NewConnectionCallback = std::function<void(int sockfd)>;

    Acceptor(EventLoop* loop, uint16_t port);
    ~Acceptor();

    Acceptor(const Acceptor&) = delete;
    Acceptor& operator=(const Acceptor&) = delete;

    void setNewConnectionCallback(NewConnectionCallback cb) { cb_ = std::move(cb); }

    // 实际监听端口（构造时传 0 可用于测试，让内核分配）
    uint16_t port() const;

private:
    void handleRead();

    // 保留：后续可用于断言/日志；目前只赋值不读取
    [[maybe_unused]] EventLoop*           loop_;
    int                  listenFd_;
    Channel              acceptChannel_;
    NewConnectionCallback cb_;
};

} // namespace mini_redis
