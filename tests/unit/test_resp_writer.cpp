#include <cstdint>
#include <string>

#include "resp/parser.h"
#include "resp/writer.h"
#include "test_util.h"

using mini_redis::Command;
using mini_redis::ParseStatus;
using mini_redis::RespParser;
using mini_redis::RespWriter;

int main() {
    // 1. 简单字符串
    {
        RespWriter w;
        w.simple("OK");
        CHECK(w.str() == "+OK\r\n");
    }

    // 2. 错误
    {
        RespWriter w;
        w.error("ERR unknown command 'foo'");
        CHECK(w.str() == "-ERR unknown command 'foo'\r\n");
    }

    // 3. 整数（含负数、边界）
    {
        RespWriter w;
        w.integer(0).integer(-1).integer(INT64_MAX).integer(INT64_MIN);
        CHECK(w.str() == ":0\r\n:-1\r\n:9223372036854775807\r\n:-9223372036854775808\r\n");
    }

    // 4. bulk：空串、普通串
    {
        RespWriter w;
        w.bulk(std::string());
        CHECK(w.str() == "$0\r\n\r\n");
        w.clear();
        w.bulk("hello");
        CHECK(w.str() == "$5\r\nhello\r\n");
    }

    // 5. bulk 二进制安全
    {
        const std::string body("\r\n\0ab", 5);
        RespWriter w;
        w.bulk(body);
        CHECK(w.str().size() == 4 + body.size() + 2);   // "$5\r\n" 是 4 字节
        CHECK(w.str() == "$5\r\n" + body + "\r\n");
    }

    // 6. null bulk / null array / 数组头
    {
        RespWriter w;
        w.nullBulk();
        CHECK(w.str() == "$-1\r\n");
        w.clear();
        w.nullArray();
        CHECK(w.str() == "*-1\r\n");
        w.clear();
        w.array(3);
        CHECK(w.str() == "*3\r\n");
    }

    // 7. 链式：数组 + 元素
    {
        RespWriter w;
        w.array(2).bulk("a").nullBulk();
        CHECK(w.str() == "*2\r\n$1\r\na\r\n$-1\r\n");
    }

    // 8. take 移出并清空
    {
        RespWriter w;
        w.simple("PONG");
        const std::string s = w.take();
        CHECK(s == "+PONG\r\n");
        CHECK(w.str().empty());
    }

    // 9. 交叉验证：writer 编出来的数组，能被我们的 parser 原样解析回来
    {
        RespWriter w;
        w.array(3).bulk("SET").bulk("k").bulk("v");
        RespParser p;
        p.feed(w.str().data(), w.str().size());
        Command c;
        CHECK(p.parse(&c) == ParseStatus::kOk);
        CHECK(c.args.size() == 3);
        CHECK(c.args[0] == "SET" && c.args[1] == "k" && c.args[2] == "v");
    }

    std::printf("test_resp_writer: all passed\n");
    return 0;
}