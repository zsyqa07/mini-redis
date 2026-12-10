#include <string>
#include <vector>

#include "resp/parser.h"
#include "test_util.h"

using mini_redis::Command;
using mini_redis::ParseStatus;
using mini_redis::RespParser;

namespace {

// 一直 parse 到不再是 kOk，把取出的命令全部收进 got
ParseStatus drain(RespParser& p, std::vector<Command>* got) {
    ParseStatus st = ParseStatus::kIncomplete;
    for (;;) {
        Command c;
        st = p.parse(&c);
        if (st != ParseStatus::kOk) return st;
        got->push_back(std::move(c));
    }
}

void feedStr(RespParser& p, const std::string& s) { p.feed(s.data(), s.size()); }

}  // namespace

int main() {
    const std::string kCmd = "*3\r\n$3\r\nSET\r\n$3\r\nfoo\r\n$5\r\nhello\r\n";

    // 1. 一次喂全：一条命令，参数正确
    {
        RespParser p;
        feedStr(p, kCmd);
        std::vector<Command> got;
        CHECK(drain(p, &got) == ParseStatus::kIncomplete);
        CHECK(got.size() == 1);
        CHECK(got[0].args.size() == 3);
        CHECK(got[0].args[0] == "SET");
        CHECK(got[0].args[1] == "foo");
        CHECK(got[0].args[2] == "hello");
        CHECK(p.buffered() == 0);
    }

    // 2. 逐字节喂：中途永远 kIncomplete，最后一个字节才 kOk
    {
        RespParser p;
        int okCount = 0;
        for (size_t i = 0; i < kCmd.size(); ++i) {
            p.feed(&kCmd[i], 1);
            Command c;
            const ParseStatus st = p.parse(&c);
            CHECK(st != ParseStatus::kError);
            if (st == ParseStatus::kOk) ++okCount;
            if (i + 1 < kCmd.size()) CHECK(st == ParseStatus::kIncomplete);
        }
        CHECK(okCount == 1);
    }

    // 3. 在任意位置切成两半，都应该解析出同一条命令
    {
        for (size_t split = 1; split < kCmd.size(); ++split) {
            RespParser p;
            feedStr(p, kCmd.substr(0, split));
            Command c;
            CHECK(p.parse(&c) == ParseStatus::kIncomplete);
            feedStr(p, kCmd.substr(split));
            CHECK(p.parse(&c) == ParseStatus::kOk);
            CHECK(c.args.size() == 3 && c.args[2] == "hello");
            Command extra;
            CHECK(p.parse(&extra) == ParseStatus::kIncomplete);
        }
    }

    // 4. 一个包里塞两条命令：第一次 parse 拿第一条，第二次拿第二条
    {
        RespParser p;
        feedStr(p, std::string("*1\r\n$4\r\nPING\r\n") + "*2\r\n$4\r\nECHO\r\n$2\r\nhi\r\n");
        std::vector<Command> got;
        CHECK(drain(p, &got) == ParseStatus::kIncomplete);
        CHECK(got.size() == 2);
        CHECK(got[0].args[0] == "PING");
        CHECK(got[1].args[0] == "ECHO" && got[1].args[1] == "hi");
    }

    // 5. 空 bulk（$0）是合法参数，不是"空命令"
    {
        RespParser p;
        feedStr(p, "*2\r\n$4\r\nECHO\r\n$0\r\n\r\n");
        Command c;
        CHECK(p.parse(&c) == ParseStatus::kOk);
        CHECK(c.args.size() == 2);
        CHECK(c.args[1].empty());
    }

    // 6. 二进制安全：参数里带 \r\n 和 \0 也不能被截断
    {
        const std::string body("\r\n\0ab", 5);
        RespParser p;
        feedStr(p, "*2\r\n$4\r\nECHO\r\n$5\r\n" + body + "\r\n");
        Command c;
        CHECK(p.parse(&c) == ParseStatus::kOk);
        CHECK(c.args[1].size() == 5);
        CHECK(c.args[1] == body);
    }

    // 7. 命令名大小写保持原样（由命令表决定是否忽略大小写）
    {
        RespParser p;
        feedStr(p, "*1\r\n$4\r\nPiNg\r\n");
        Command c;
        CHECK(p.parse(&c) == ParseStatus::kOk);
        CHECK(c.args[0] == "PiNg");
    }

    // 8. 协议错误
    {
        const char* bad[] = {
            "+PING\r\n",              // 内联命令，本项目不支持
            "-ERR x\r\n",             // 不是数组
            "*0\r\n",                 // 参数个数 <= 0
            "*-1\r\n",
            "*1x\r\n",                // 长度后面不是 CRLF
            "*1\r\n$-1\r\n",          // bulk 长度不允许负
            "*1\r\n$abc\r\n",
            "*1\r\n$3\r\nabcd\r\n",   // 正文后面不是 CRLF
            "*1\r\nPING\r\n",         // 缺 '$'
            "*2000000\r\n",           // 参数个数超限
            "*1\r\n$70000000\r\n",    // 单个 bulk 超限（64MB）
        };
        for (const char* s : bad) {
            RespParser p;
            feedStr(p, s);
            Command c;
            const ParseStatus st = p.parse(&c);
            if (st != ParseStatus::kError) std::fprintf(stderr, "应当报错但没有: %s\n", s);
            CHECK(st == ParseStatus::kError);
            CHECK(!p.error().empty());
        }
    }

    // 9. 报错后 reset 可复用
    {
        RespParser p;
        feedStr(p, "*0\r\n");
        Command c;
        CHECK(p.parse(&c) == ParseStatus::kError);
        p.reset();
        CHECK(p.error().empty());
        feedStr(p, "*1\r\n$4\r\nPING\r\n");
        CHECK(p.parse(&c) == ParseStatus::kOk);
    }

    // 10. 半包跨多次 feed 保留已解析的参数（状态机真正"记住进度"）
    {
        RespParser p;
        feedStr(p, "*2\r\n$4\r\nPING\r\n");
        Command c;
        CHECK(p.parse(&c) == ParseStatus::kIncomplete);
        CHECK(p.buffered() == 0);            // 已消化的部分不应堆在缓冲里
        feedStr(p, "$2\r\nhi\r\n");
        CHECK(p.parse(&c) == ParseStatus::kOk);
        CHECK(c.args.size() == 2 && c.args[1] == "hi");
    }

    // 11. 1MB 大参数
    {
        const std::string big(1u << 20, 'x');
        RespParser p;
        feedStr(p, "*2\r\n$4\r\nECHO\r\n$1048576\r\n" + big + "\r\n");
        Command c;
        CHECK(p.parse(&c) == ParseStatus::kOk);
        CHECK(c.args[1].size() == big.size());
    }

    // 12. 连续 2000 条命令，缓冲不膨胀
    {
        RespParser p;
        for (int i = 0; i < 2000; ++i) {
            feedStr(p, "*1\r\n$4\r\nPING\r\n");
            Command c;
            CHECK(p.parse(&c) == ParseStatus::kOk);
            CHECK(p.buffered() == 0);
        }
    }

    std::printf("test_resp_parser: all passed\n");
    return 0;
}