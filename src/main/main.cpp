#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <unordered_map>
#include <sys/types.h>
#include <unistd.h>
#include <vector>

#include "cmd/command.h"
#include "cmd/table.h"
#include "net/acceptor.h"
#include "net/eventloop.h"
#include "net/tcp_connection.h"
#include "resp/parser.h"
#include "resp/writer.h"
#include "store/store.h"
#include "persistence/aof.h"
#include "persistence/aof_rewrite.h"

namespace {

using mini_redis::Acceptor;
using mini_redis::Command;
using mini_redis::CommandContext;
using mini_redis::EventLoop;
using mini_redis::ParseStatus;
using mini_redis::RespParser;
using mini_redis::RespWriter;
using mini_redis::Store;
using mini_redis::TcpConnection;
using mini_redis::Aof;
using mini_redis::FsyncPolicy;

void sendReply(const TcpConnection::Ptr& conn, RespWriter& w) {
    const std::string& out = w.str();
    if (!out.empty()) conn->send(out.data(), out.size());
}

// 一条连接的全部状态：socket + 它私有的解析器。
// 解析器的半包进度必须跟着连接走，不能全局共享。
struct Connection {
    TcpConnection::Ptr conn;
    RespParser parser;
};

class Server {
public:
    Server(EventLoop* loop, uint16_t port, const std::string& aofPath)
        : loop_(loop), acceptor_(loop, port), aof_(aofPath),  aofPath_(aofPath) {

        // 先把历史数据装回来，再开始接受命令
        replayAof(aofPath);

        if (!aof_.opened()) {
            std::fprintf(stderr, "无法打开 AOF 文件: %s\n", aofPath.c_str());
            std::exit(1);
        }
        
        //注册回调和定时器
        acceptor_.setNewConnectionCallback([this](int fd) { onNewConnection(fd); });

        // 定期删除：100ms 一轮。Redis 默认 hz=10，也是 100ms。
        // 惰性删除只能保证"被访问到的过期 key 会被清掉"，
        // 冷 key 不删就会一直占内存 —— 这一行才是防止内存泄漏的那一半。
        expireTimerId_ = loop_->runRepeating(100, [this] { activeExpireCycle(); });

        // everysec 策略：每秒把这一秒攒下的写命令 fdatasync 一次。
        // Redis 默认策略的实现方式 —— 不是每条都同步，
        // 用"最多丢 1 秒"换吞吐。
        if (aof_.policy() == FsyncPolicy::kEverySec) {
            aofSyncTimerId_ = loop_->runRepeating(1000, [this] { aof_.syncIfDirty(); });
        }
    }
    uint16_t port() const { return acceptor_.port(); }

private:
    void onNewConnection(int fd) {
        auto conn = std::make_shared<TcpConnection>(loop_, fd, nextId_++);
        auto state = std::make_unique<Connection>();
        state->conn = conn;
        conns_[conn->id()] = std::move(state);

        conn->setMessageCallback(
            [this](const TcpConnection::Ptr& c, const char* data, size_t len) {
                onMessage(c, data, len);
            });
        conn->setCloseCallback([this](const TcpConnection::Ptr& c) { conns_.erase(c->id()); });

        conn->connectEstablished();
    }

    void onMessage(const TcpConnection::Ptr& conn, const char* data, size_t len) {
        auto it = conns_.find(conn->id());
        if (it == conns_.end()) return;
        Connection& st = *it->second;

        st.parser.feed(data, len);

        // 一次 read 里可能有 0 条、1 条或 N 条完整命令，必须循环到 kIncomplete
        for (;;) {
            Command cmd;
            const ParseStatus status = st.parser.parse(&cmd);

            if (status == ParseStatus::kIncomplete) return;   // 半包，等下一批

            if (status == ParseStatus::kError) {
                RespWriter w;
                w.error(st.parser.error());
                sendReply(conn, w);
                conn->shutdown();   // 先把错误发完，再断开
                return;
            }

            dispatch(conn, cmd);

            if (conn->state() != TcpConnection::State::kConnected) return;
        }
    }

    // 一次定时器触发做的事：抽 20 个带 TTL 的 key，过期比例高了就继续抽。
    // 迁移自 Redis 的 activeExpireCycle：靠"比例"决定要不要加班，
    // 而不是一次扫全表（那会把事件循环卡住）。
    void activeExpireCycle() {
        constexpr size_t kSamplePerRound = 20;
        // 轮数上限：宁可下个 100ms 再继续，也不能让一次清理长时间占用事件循环。
        // 单线程模型下，任何"不设上限的循环"都是延迟毛刺的来源。
        constexpr int kMaxRoundsPerTick = 16;

        for (int round = 0; round < kMaxRoundsPerTick; ++round) {
            size_t examined = 0;
            const size_t deleted = store_.activeExpireCycle(kSamplePerRound, &examined);
            if (examined == 0) break;                 // 已经没有带 TTL 的 key 了
            if (deleted * 4 <= examined) break;        // 过期比例 <= 25%，这轮就收工
        }
    }


    void dispatch(const TcpConnection::Ptr& conn, const Command& cmd) {
        RespWriter w;
        CommandContext ctx{store_};

        // BGREWRITEAOF 这种"服务器级命令"要操作 AOF 文件，命令层不该知道路径，
        // 所以由这里注入钩子。
        ctx.rewriteAofHook = [this] { return doRewriteAof(); };

        // 执行 + 决定要不要落 AOF（规则在 cmd/table.cpp 里，测试也能复用）
        const std::vector<std::string>* toLog =
            mini_redis::executeAndGetPropagation(ctx, cmd, w);
        if (toLog != nullptr) {
            aof_.append(*toLog);
        }
        sendReply(conn, w);
    }

    // BGREWRITEAOF 的实际动作。返回空串 = 成功。
    std::string doRewriteAof() {
        const mini_redis::AofRewriteResult r = mini_redis::rewriteAof(aofPath_, store_);
        if (!r.ok) return "ERR AOF rewrite failed";

        // 关键：rename 之后旧 fd 指向的是已经被替换掉的 inode。
        // 不重新打开，后面的写命令都会写进一个"已删除"的文件 —— 数据静默丢失。
        if (!aof_.reopen()) return "ERR cannot reopen AOF after rewrite";

        std::printf("AOF 重写完成: %llu 条命令, %llu 字节\n",
                    static_cast<unsigned long long>(r.commands),
                    static_cast<unsigned long long>(r.bytes));
        std::fflush(stdout);
        return {};
    }

    // 启动时把 AOF 里的命令重放一遍。
    // 关键：走的是同一个 executeCommand —— 在线执行和恢复逻辑永远只有一套，
    // 不会出现"现在是对的、重启后是错的"这种两套行为。
    void replayAof(const std::string& path) {
        const mini_redis::AofLoadResult r =
            mini_redis::loadAof(path, [this](const std::vector<std::string>& args) {
                Command cmd;
                cmd.args = args;
                RespWriter sink;              // 重放期间的回复没人要
                CommandContext ctx{store_};
                mini_redis::executeCommand(ctx, cmd, sink);
            });

        if (r.openFailed) {
            std::fprintf(stderr, "读取 AOF 失败: %s\n", path.c_str());
            std::exit(1);
        }
        if (r.corrupted) {
            std::fprintf(stderr, "AOF 内容损坏，拒绝启动（避免带着半截数据跑起来）: %s\n",
                         path.c_str());
            std::exit(1);
        }
        if (r.truncated) {
            // 宕机时最后一条可能只写了一半：截掉它，保留前面完整的部分。
            // 这就是 Redis 的 aof-load-truncated yes 的默认行为。
            if (::truncate(path.c_str(), static_cast<off_t>(r.validBytes)) != 0) {
                std::perror("截断 AOF 失败");
                std::exit(1);
            }
            std::printf("AOF 尾部有半条命令，已截断到 %llu 字节\n",
                        static_cast<unsigned long long>(r.validBytes));
        }

        std::printf("从 AOF 重放 %llu 条命令，启动时 DBSIZE=%zu\n",
                    static_cast<unsigned long long>(r.commands), store_.size());
        std::fflush(stdout);
    }

    EventLoop* loop_;
    Acceptor acceptor_;
    Store store_;                 // 单线程，所有命令在这里串行访问
    Aof aof_;                     // 追加写日志，写命令成功后落盘
    std::string aofPath_;         // 重写时要重新打开这个路径
    uint64_t aofSyncTimerId_{0};
    uint64_t expireTimerId_{0};   // 优雅关闭时可以 loop_->cancelTimer(expireTimerId_)
    TcpConnection::ConnId nextId_{0};
    std::unordered_map<TcpConnection::ConnId, std::unique_ptr<Connection>> conns_;
};

}  // namespace

int main(int argc, char** argv) {
    uint16_t port = 6380;
    if (argc > 1) {
        port = static_cast<uint16_t>(std::atoi(argv[1]));
    }

    // 第二个参数是 AOF 路径，默认放在当前目录
    std::string aofPath = "appendonly.aof";
    if (argc > 2) {
        aofPath = argv[2];
    }

    EventLoop loop;
    Server server(&loop, port, aofPath);

    std::printf("mini-redis listening on 127.0.0.1:%u, AOF: %s\n",
                    static_cast<unsigned>(server.port()), aofPath.c_str());
    std::fflush(stdout);

    loop.loop();
    return 0;
}
