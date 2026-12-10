#include "resp/writer.h"

namespace mini_redis {

namespace {
constexpr char kCRLF[] = "\r\n";
}

RespWriter& RespWriter::simple(const std::string& s) {
    buf_.push_back('+');
    buf_.append(s);
    buf_.append(kCRLF, 2);
    return *this;
}

RespWriter& RespWriter::error(const std::string& msg) {
    buf_.push_back('-');
    buf_.append(msg);
    buf_.append(kCRLF, 2);
    return *this;
}

RespWriter& RespWriter::integer(int64_t v) {
    buf_.push_back(':');
    buf_.append(std::to_string(v));
    buf_.append(kCRLF, 2);
    return *this;
}

RespWriter& RespWriter::bulk(const std::string& s) {
    return bulk(s.data(), s.size());
}

RespWriter& RespWriter::bulk(const char* data, size_t len) {
    buf_.push_back('$');
    buf_.append(std::to_string(len));
    buf_.append(kCRLF, 2);
    buf_.append(data, len);   // 二进制安全：按长度拷，遇 '\0' 不截断
    buf_.append(kCRLF, 2);
    return *this;
}

RespWriter& RespWriter::nullBulk() {
    buf_.append("$-1\r\n", 5);
    return *this;
}

RespWriter& RespWriter::array(size_t n) {
    buf_.push_back('*');
    buf_.append(std::to_string(n));
    buf_.append(kCRLF, 2);
    return *this;
}

RespWriter& RespWriter::nullArray() {
    buf_.append("*-1\r\n", 5);
    return *this;
}

std::string RespWriter::take() {
    std::string out;
    out.swap(buf_);
    return out;
}

void RespWriter::clear() { buf_.clear(); }

}  // namespace mini_redis
