#include "persistence/aof.h"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>

#include "resp/writer.h"
#include "resp/parser.h"

namespace mini_redis {

namespace {

// 一条命令在 AOF 里占多少字节。
// AOF 是自己按规范 RESP 写出去的，所以能用同一个编码器精确算出来 ——
// 不用手写"数字有几位"这样的逻辑，也就不会算错。
uint64_t encodedLength(const std::vector<std::string>& args) {
    RespWriter w;
    w.array(args.size());
    for (const auto& a : args) w.bulk(a);
    return static_cast<uint64_t>(w.str().size());
}

}  // namespace

Aof::Aof(const std::string& path, FsyncPolicy policy)
    : path_(path), policy_(policy) {
    // O_APPEND：多条命令只会往后接，不会覆盖已有的 AOF
    fd_ = ::open(path_.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd_ < 0) {
        std::perror(("open " + path_).c_str());
    }
}

Aof::~Aof() {
    if (fd_ >= 0) {
        syncNow();
        ::close(fd_);
        fd_ = -1;
    }
}

bool Aof::append(const std::vector<std::string>& args) {
    if (fd_ < 0 || args.empty()) return false;

    // 复用 RESP 编码器：AOF 的格式就是客户端请求的格式
    RespWriter w;
    w.array(args.size());
    for (const auto& arg : args) w.bulk(arg);

    const std::string& buf = w.str();
    std::size_t off = 0;
    while (off < buf.size()) {
        const ssize_t n = ::write(fd_, buf.data() + off, buf.size() - off);
        if (n < 0) {
            if (errno == EINTR) continue;      // 被信号打断，重试
            std::perror("AOF write");
            return false;
        }
        off += static_cast<std::size_t>(n);
    }

    bytesWritten_ += buf.size();
    ++commandsWritten_;
    dirty_ = true;

    if (policy_ == FsyncPolicy::kAlways) return syncNow();
    return true;
}

void Aof::syncIfDirty() {
    if (dirty_) syncNow();
}

AofLoadResult loadAof(
    const std::string& path,
    const std::function<void(const std::vector<std::string>&)>& handler) {
    AofLoadResult result;

    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        // 文件不存在是正常的：第一次启动，没有历史数据
        if (errno != ENOENT) result.openFailed = true;
        return result;
    }

    RespParser parser;
    uint64_t fedBytes = 0;
    uint64_t completedBytes = 0;   // 已经完整读出来的命令一共占多少字节
    char buf[64 * 1024];

    for (;;) {
        const ssize_t n = ::read(fd, buf, sizeof buf);
        if (n < 0) {
            if (errno == EINTR) continue;
            result.openFailed = true;
            break;
        }
        if (n == 0) break;   // EOF

        fedBytes += static_cast<uint64_t>(n);
        parser.feed(buf, static_cast<std::size_t>(n));

        // 一次喂进去的可能包含 0 条、1 条或多条完整命令
        for (;;) {
            Command cmd;
            const ParseStatus st = parser.parse(&cmd);
            if (st == ParseStatus::kOk) {
                handler(cmd.args);
                ++result.commands;
                completedBytes += encodedLength(cmd.args);
                continue;
            }
            if (st == ParseStatus::kError) result.corrupted = true;
            break;
        }
        if (result.corrupted) break;
    }

    ::close(fd);

    // 注意：不能用 "解析器缓冲里剩多少字节" 来算截断点。
    // 半条命令被吃掉的那部分（"*3\r\n$3\r\n" 这种头）已经从缓冲里消费掉了，
    // buffered() 只剩正文那几字节，直接减会算多。
    // 用"完整命令的字节数之和"才是真正的截断位置。
    result.validBytes = completedBytes;
    if (!result.corrupted && fedBytes > completedBytes) result.truncated = true;
    return result;
}

bool Aof::reopen() {
    if (fd_ >= 0) {
        syncNow();
        ::close(fd_);
        fd_ = -1;
    }
    fd_ = ::open(path_.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    dirty_ = false;
    return fd_ >= 0;
}

bool Aof::syncNow() {
    if (fd_ < 0) return false;
    if (!dirty_) return true;

    // fdatasync 比 fsync 少刷 inode 元数据（mtime 之类），AOF 用不着
    if (::fdatasync(fd_) < 0) {
        std::perror("AOF fdatasync");
        return false;
    }
    dirty_ = false;
    return true;
}

}  // namespace mini_redis
