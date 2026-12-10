#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace mini_redis {

// 一条客户端命令。args[0] 是命令名，大小写保持原样。
struct Command {
    std::vector<std::string> args;
};

// 解析结果：
//   kOk         -> 取出一条完整命令
//   kIncomplete -> 数据还不够，这是半条命令，等更多字节
//   kError      -> 协议错误，调用方应回错误并关闭连接
enum class ParseStatus { kOk, kIncomplete, kError };

// RESP2 请求解析器（增量式）。
// 必须是增量式：TCP 是字节流，一个命令可能分好几次到达，
// 甚至一个数字都会被切断（"$1" / "2\r" / "\n"）。解析器要记住"读到哪一步了"，凑够一条完整命令才返回 kOk。
// 只接受「数组 + bulk string」形式（客户端标准发法）：
//   *2\r\n$3\r\nGET\r\n$3\r\nkey\r\n
// 不支持 inline 命令（telnet 风格），收到会报协议错误。
class RespParser {
public:
    // 安全上限：防止客户端用一个假长度把内存打爆
    static constexpr int64_t kMaxBulkLen   = 64ll << 20;      // 单个参数 64MB
    static constexpr int64_t kMaxMultiBulk = 1024ll * 1024;   // 单条命令最多 1M 个参数
    static constexpr size_t  kMaxQueryBuf  = 128ull << 20;    // 未解析缓冲 128MB

    // 追加新到的字节
    void feed(const char* data, size_t len);

    // 从缓冲里尝试取出一条完整命令
    ParseStatus parse(Command* out);

    // 清空所有状态（连接关闭 / 出错后复用）
    void reset();

    // 还没被解析掉、仍留在缓冲里的字节数
    size_t buffered() const { return buf_.size() - pos_; }

    // 最近一次 kError 的原因
    const std::string& error() const { return err_; }

private:
    enum class State {
        kExpectMultiBulk,  // 期待 '*'
        kMultiBulkLen,     // 读 "*<n>\r\n" 里的 n
        kExpectBulk,       // 期待 '$'
        kBulkLen,          // 读 "$<n>\r\n" 里的 n
        kBulkBody,         // 读 n 字节正文 + 结尾 \r\n
    };

    // 把已经消费掉的前缀扔掉，避免缓冲无限增长。
    // pos_ 永远指向"当前正在读的 token 起点"，所以扔 [0, pos_) 不会丢半截 token。
    void compact();

    ParseStatus fail(const std::string& msg);

    State      state_   = State::kExpectMultiBulk;
    int64_t    argc_    = 0;      // 本条命令的参数个数
    int64_t    bulkLen_ = 0;      // 当前 bulk 的字节数
    std::vector<std::string> args_;   // 已解析出的参数（跨 feed 保留）
    std::string buf_;             // 未消费字节
    size_t      pos_    = 0;      // 解析游标
    std::string err_;
};

}  // namespace mini_redis