#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace mini_redis {

// fsync 策略。和 Redis 的 appendfsync 一一对应。
enum class FsyncPolicy {
    kAlways,    // 每条命令都 fsync：最安全，最慢
    kEverySec,  // 每秒 fsync：默认，最多丢 1 秒
    kNo,        // 交给操作系统：最快，可能丢几秒
};

// AOF：把写命令按 RESP 格式追加到文件。
//
// 为什么直接用 RESP：一条命令在 AOF 里的样子，就是客户端发过来的样子：
//   SET k v  ->  *3\r\n$3\r\nSET\r\n$1\r\nk\r\n$1\r\nv\r\n
// 好处是重放时可以复用解析器，不需要另一套格式。
//
// 单线程前提下，append 只从事件循环线程调用，不需要加锁。
class Aof {
public:
    explicit Aof(const std::string& path, FsyncPolicy policy = FsyncPolicy::kEverySec);
    ~Aof();

    Aof(const Aof&) = delete;
    Aof& operator=(const Aof&) = delete;

    bool opened() const { return fd_ >= 0; }
    FsyncPolicy policy() const { return policy_; }
    const std::string& path() const { return path_; }

    // 追加一条命令。返回 false 表示写失败（调用方应记录并考虑拒绝写入）。
    bool append(const std::vector<std::string>& args);

    // everysec 策略下由定时器每秒调一次：把这一秒攒的数据真正刷到磁盘
    void syncIfDirty();

    // 显式落盘（关闭前、测试里用）
    bool syncNow();

    // 重新打开同一个路径（AOF 重写后必须调用）。
    // 因为 rename 换掉了文件，旧 fd 还指着已经被替换掉的那个 inode，
    // 不重开的话后续写命令会写进一个"已删除"的文件 —— 数据就丢了。
    bool reopen();

    uint64_t bytesWritten() const { return bytesWritten_; }
    uint64_t commandsWritten() const { return commandsWritten_; }

private:
    std::string  path_;
    FsyncPolicy  policy_;
    int          fd_ = -1;
    bool         dirty_ = false;
    uint64_t     bytesWritten_ = 0;
    uint64_t     commandsWritten_ = 0;
};

// 重放结果
struct AofLoadResult {
    uint64_t commands = 0;      // 成功读出的命令条数
    uint64_t validBytes = 0;    // 完整命令覆盖到的字节数（尾部半条不算）
    bool truncated = false;     // 尾部有写了一半的命令（宕机留下的）
    bool corrupted = false;     // 中间有非法字节，不能安全重放
    bool openFailed = false;    // 打不开（"文件不存在"不算失败）
};

// 逐条读出 AOF 里的命令并对每条调用 handler。
// 不直接执行命令：执行由调用方决定（server 里走同一个 executeCommand），
// 这样这一层只负责"读文件 + 解析"，不依赖命令层。
AofLoadResult loadAof(
    const std::string& path,
    const std::function<void(const std::vector<std::string>&)>& handler);

}  // namespace mini_redis
