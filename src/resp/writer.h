#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace mini_redis {

// RESP2 回复编码器：所有方法都往内部 buffer 追加，支持链式调用。
//   RespWriter w;
//   w.array(2).bulk("a").bulk("b");
class RespWriter {
public:
    // +OK\r\n
    RespWriter& simple(const std::string& s);
    // -ERR ...\r\n   （msg 需要自带 "ERR " 前缀，和 Redis 的 addReplyError 一致）
    RespWriter& error(const std::string& msg);
    // :123\r\n
    RespWriter& integer(int64_t v);
    // $5\r\nhello\r\n
    RespWriter& bulk(const std::string& s);
    RespWriter& bulk(const char* data, size_t len);
    // $-1\r\n
    RespWriter& nullBulk();
    // *3\r\n
    RespWriter& array(size_t n);
    // *-1\r\n
    RespWriter& nullArray();

    const std::string& str() const { return buf_; }
    std::string take();     // 移出内容并清空，适合交给 send
    void clear();

private:
    std::string buf_;
};

}  // namespace mini_redis
