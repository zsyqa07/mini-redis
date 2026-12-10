#include "resp/parser.h"

namespace mini_redis {

namespace {

enum class IntStatus { kOk, kNeedMore, kBad };

// 从 buf[start] 读一个十进制整数，后面必须紧跟 \r\n。
// 关键点：数据不够时返回 kNeedMore 且不移动游标 —— 下次重新扫这段数字。
IntStatus parseInt(const std::string& buf, size_t start, int64_t* out, size_t* consumed) {
    const size_t n = buf.size();
    size_t i = start;

    bool neg = false;
    if (i < n && buf[i] == '-') {
        neg = true;
        ++i;
    }

    const size_t digitsBegin = i;
    int64_t v = 0;
    while (i < n && buf[i] >= '0' && buf[i] <= '9') {
        const int d = buf[i] - '0';
        if (v > (INT64_MAX - d) / 10) return IntStatus::kBad;   // 溢出
        v = v * 10 + d;
        ++i;
    }

    if (i == digitsBegin) {
        if (i >= n) return IntStatus::kNeedMore;   // 只有一个 '-'，或者空
        return IntStatus::kBad;                    // 第一位就不是数字
    }
    if (i + 1 >= n) return IntStatus::kNeedMore;   // 还没等到 \r\n
    if (buf[i] != '\r' || buf[i + 1] != '\n') return IntStatus::kBad;

    *out = neg ? -v : v;
    *consumed = (i + 2) - start;
    return IntStatus::kOk;
}

}  // namespace

void RespParser::feed(const char* data, size_t len) {
    buf_.append(data, len);
}

void RespParser::reset() {
    state_ = State::kExpectMultiBulk;
    argc_ = 0;
    bulkLen_ = 0;
    args_.clear();
    buf_.clear();
    pos_ = 0;
    err_.clear();
}

ParseStatus RespParser::fail(const std::string& msg) {
    err_ = msg;
    return ParseStatus::kError;
}

void RespParser::compact() {
    if (pos_ == 0) return;
    buf_.erase(0, pos_);
    pos_ = 0;
}

ParseStatus RespParser::parse(Command* out) {
    if (buffered() > kMaxQueryBuf) {
        return fail("Protocol error: query buffer too large");
    }

    for (;;) {
        switch (state_) {
            case State::kExpectMultiBulk: {
                if (pos_ >= buf_.size()) {
                    compact();
                    return ParseStatus::kIncomplete;
                }
                if (buf_[pos_] != '*') {
                    return fail(std::string("Protocol error: expected '*', got '") + buf_[pos_] + "'");
                }
                ++pos_;
                state_ = State::kMultiBulkLen;
                break;
            }

            case State::kMultiBulkLen: {
                int64_t v = 0;
                size_t used = 0;
                const auto st = parseInt(buf_, pos_, &v, &used);
                if (st == IntStatus::kNeedMore) {
                    compact();
                    return ParseStatus::kIncomplete;
                }
                if (st == IntStatus::kBad) return fail("Protocol error: invalid multibulk length");
                if (v <= 0 || v > kMaxMultiBulk) return fail("Protocol error: invalid multibulk length");

                argc_ = v;
                args_.clear();
                pos_ += used;
                state_ = State::kExpectBulk;
                break;
            }

            case State::kExpectBulk: {
                if (pos_ >= buf_.size()) {
                    compact();
                    return ParseStatus::kIncomplete;
                }
                if (buf_[pos_] != '$') {
                    return fail(std::string("Protocol error: expected '$', got '") + buf_[pos_] + "'");
                }
                ++pos_;
                state_ = State::kBulkLen;
                break;
            }

            case State::kBulkLen: {
                int64_t v = 0;
                size_t used = 0;
                const auto st = parseInt(buf_, pos_, &v, &used);
                if (st == IntStatus::kNeedMore) {
                    compact();
                    return ParseStatus::kIncomplete;
                }
                if (st == IntStatus::kBad) return fail("Protocol error: invalid bulk length");
                if (v < 0 || v > kMaxBulkLen) return fail("Protocol error: invalid bulk length");

                bulkLen_ = v;
                pos_ += used;
                state_ = State::kBulkBody;
                break;
            }

            case State::kBulkBody: {
                const size_t n = static_cast<size_t>(bulkLen_);
                // 正文 + 结尾的 \r\n 都得在缓冲里才算完整
                if (buf_.size() - pos_ < n + 2) {
                    compact();
                    return ParseStatus::kIncomplete;
                }
                if (buf_[pos_ + n] != '\r' || buf_[pos_ + n + 1] != '\n') {
                    return fail("Protocol error: bulk body not terminated by CRLF");
                }
                // 二进制安全：按长度拷，遇到 '\0' 也不截断
                args_.emplace_back(buf_.data() + pos_, n);
                pos_ += n + 2;

                if (static_cast<int64_t>(args_.size()) == argc_) {
                    out->args = std::move(args_);
                    args_.clear();
                    argc_ = 0;
                    bulkLen_ = 0;
                    state_ = State::kExpectMultiBulk;
                    compact();
                    return ParseStatus::kOk;
                }
                state_ = State::kExpectBulk;
                break;
            }
        }
    }
}

}  // namespace mini_redis