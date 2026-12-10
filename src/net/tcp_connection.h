#pragma once

#include <cstdint>
#include <functional>
#include <memory>

#include "net/buffer.h"

namespace mini_redis {

class Channel;
class EventLoop;

// 一个 TCP 连接：fd + 读缓冲 + 写缓冲 + 状态机。
// 纯字节流：读到什么就交给上层，不做任何分帧 —— RESP 是自描述协议，
// 边界由上层 RespParser 判断。

class TcpConnection : public std::enable_shared_from_this<TcpConnection> {
public:
    using ConnId = uint64_t;
    using Ptr = std::shared_ptr<TcpConnection>;

    enum class State { kConnecting, kConnected, kDisconnecting, kDisconnected };

    // 网络层只负责"读到了新字节"，不理解内容；半包拼接由上层解析器负责。
    using MessageCallback =
        std::function<void(const Ptr&, const char* data, size_t len)>;
    using CloseCallback = std::function<void(const Ptr&)>;

    TcpConnection(EventLoop* loop, int fd, ConnId id);
    ~TcpConnection();

    TcpConnection(const TcpConnection&) = delete;
    TcpConnection& operator=(const TcpConnection&) = delete;

    ConnId id() const { return id_; }
    int    fd() const { return fd_; }
    State  state() const { return state_; }
    bool   connected() const { return state_ == State::kConnected; }

    void setMessageCallback(MessageCallback cb) { messageCallback_ = std::move(cb); }
    void setCloseCallback(CloseCallback cb)     { closeCallback_   = std::move(cb); }

    void connectEstablished();

    // 异步：入队后立即返回。线程安全（内部会切到 loop 线程）。
    void send(const void* data, size_t len);

    // 优雅关闭：发完已入队的数据后关闭写端
    void shutdown();

    // 立即关闭（出错/超限时用）
    void forceClose();


    int64_t lastActive() const { return lastActiveMicros_; }

private:
    void handleRead();
    void handleWrite();
    void handleError();
    void handleClose();

    void sendInLoop(const void* data, size_t len);
    void shutdownInLoop();
    void forceCloseInLoop();

    EventLoop* loop_;
    const int  fd_;
    const ConnId id_;

    std::unique_ptr<Channel> channel_;
    State  state_;
    Buffer inputBuffer_;
    Buffer outputBuffer_;

    int64_t lastActiveMicros_;

    bool writing_;   // 是否已注册 EPOLLOUT（避免重复注册）

    MessageCallback messageCallback_;
    CloseCallback   closeCallback_;
};

} // namespace mini_redis