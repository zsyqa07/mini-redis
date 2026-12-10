#include <cstdint>
#include <string>

#include "cmd/command.h"
#include "cmd/table.h"
#include "store/store.h"
#include "test_util.h"

using mini_redis::Command;
using mini_redis::CommandContext;
using mini_redis::RespWriter;
using mini_redis::Store;

namespace {

struct FakeClock {
    int64_t now = 1000000;
};

std::string run(Store& store, std::initializer_list<std::string> args) {
    Command cmd;
    cmd.args.assign(args.begin(), args.end());
    RespWriter out;
    CommandContext ctx{store};
    mini_redis::executeCommand(ctx, cmd, out);
    return out.str();
}

}  // namespace

int main() {
    // 1. ZADD 新成员 -> 1，ZSCORE 读回
    {
        Store s;
        CHECK(run(s, {"zadd", "z", "10", "a"}) == ":1\r\n");
        CHECK(run(s, {"zscore", "z", "a"}) == "$2\r\n10\r\n");
    }

    // 2. ZADD 已有成员改分 -> 0（不算新增），且跳表里的顺序跟着变
    {
        Store s;
        run(s, {"zadd", "z", "10", "a"});
        run(s, {"zadd", "z", "30", "b"});
        CHECK(run(s, {"zadd", "z", "20", "a"}) == ":0\r\n");   // a 从 10 改到 20
        CHECK(run(s, {"zscore", "z", "a"}) == "$2\r\n20\r\n");
        CHECK(run(s, {"zrange", "z", "0", "-1"}) == "*2\r\n$1\r\na\r\n$1\r\nb\r\n");
    }

    // 3. ZADD 多对，返回新增个数
    {
        Store s;
        CHECK(run(s, {"zadd", "z", "1", "a", "2", "b", "3", "c"}) == ":3\r\n");
        CHECK(run(s, {"zadd", "z", "9", "a", "4", "d"}) == ":1\r\n");  // a 更新，d 新增
        CHECK(run(s, {"zscore", "z", "a"}) == "$1\r\n9\r\n");
        CHECK(run(s, {"zscore", "z", "d"}) == "$1\r\n4\r\n");
    }

    // 4. 分数格式：整数不带小数点，小数用最短往返表示
    {
        Store s;
        run(s, {"zadd", "z", "3.0", "a", "0.1", "b", "1.5", "c", "-2.25", "d", "inf", "e"});
        CHECK(run(s, {"zscore", "z", "a"}) == "$1\r\n3\r\n");
        CHECK(run(s, {"zscore", "z", "b"}) == "$3\r\n0.1\r\n");
        CHECK(run(s, {"zscore", "z", "c"}) == "$3\r\n1.5\r\n");
        CHECK(run(s, {"zscore", "z", "d"}) == "$5\r\n-2.25\r\n");
        CHECK(run(s, {"zscore", "z", "e"}) == "$3\r\ninf\r\n");
    }

    // 5. ZADD 有非法分数时，整条命令都不生效
    {
        Store s;
        run(s, {"zadd", "z", "1", "a"});
        CHECK(run(s, {"zadd", "z", "2", "b", "abc", "c"}) ==
              "-ERR value is not a valid float\r\n");
        CHECK(run(s, {"zrange", "z", "0", "-1"}) == "*1\r\n$1\r\na\r\n");  // 只有 a，b 没进去
        CHECK(run(s, {"zadd", "z", "nan", "x"}) == "-ERR value is not a valid float\r\n");
    }

    // 6. ZRANGE 升序 + 负下标 + 越界
    {
        Store s;
        run(s, {"zadd", "z", "1", "a", "2", "b", "3", "c"});
        CHECK(run(s, {"zrange", "z", "0", "-1"}) == "*3\r\n$1\r\na\r\n$1\r\nb\r\n$1\r\nc\r\n");
        CHECK(run(s, {"zrange", "z", "0", "1"}) == "*2\r\n$1\r\na\r\n$1\r\nb\r\n");
        CHECK(run(s, {"zrange", "z", "-2", "-1"}) == "*2\r\n$1\r\nb\r\n$1\r\nc\r\n");
        CHECK(run(s, {"zrange", "z", "0", "100"}) == "*3\r\n$1\r\na\r\n$1\r\nb\r\n$1\r\nc\r\n");
        CHECK(run(s, {"zrange", "z", "5", "10"}) == "*0\r\n");
        CHECK(run(s, {"zrange", "z", "2", "1"}) == "*0\r\n");
        CHECK(run(s, {"zrange", "nokey", "0", "-1"}) == "*0\r\n");
    }

    // 7. ZREVRANGE 降序（负下标的语义是"从大到小数"）
    {
        Store s;
        run(s, {"zadd", "z", "1", "a", "2", "b", "3", "c"});
        CHECK(run(s, {"zrevrange", "z", "0", "-1"}) ==
              "*3\r\n$1\r\nc\r\n$1\r\nb\r\n$1\r\na\r\n");
        CHECK(run(s, {"zrevrange", "z", "0", "1"}) == "*2\r\n$1\r\nc\r\n$1\r\nb\r\n");
        CHECK(run(s, {"zrevrange", "z", "-1", "-1"}) == "*1\r\n$1\r\na\r\n");
        CHECK(run(s, {"zrevrange", "nokey", "0", "-1"}) == "*0\r\n");
    }

    // 8. WITHSCORES：扁平数组，成员分数交替
    {
        Store s;
        run(s, {"zadd", "z", "1", "a", "2", "b"});
        CHECK(run(s, {"zrange", "z", "0", "-1", "withscores"}) ==
              "*4\r\n$1\r\na\r\n$1\r\n1\r\n$1\r\nb\r\n$1\r\n2\r\n");
        CHECK(run(s, {"zrange", "z", "0", "-1", "WITHSCORES"}) ==
              "*4\r\n$1\r\na\r\n$1\r\n1\r\n$1\r\nb\r\n$1\r\n2\r\n");
        CHECK(run(s, {"zrevrange", "z", "0", "-1", "withscores"}) ==
              "*4\r\n$1\r\nb\r\n$1\r\n2\r\n$1\r\na\r\n$1\r\n1\r\n");
        CHECK(run(s, {"zrange", "z", "0", "-1", "badopt"}) == "-ERR syntax error\r\n");
        CHECK(run(s, {"zrange", "z", "0", "-1", "withscores", "x"}) == "-ERR syntax error\r\n");
    }

    // 9. 同分按 member 字典序
    {
        Store s;
        run(s, {"zadd", "z", "5", "b", "5", "a", "5", "c"});
        CHECK(run(s, {"zrange", "z", "0", "-1"}) ==
              "*3\r\n$1\r\na\r\n$1\r\nb\r\n$1\r\nc\r\n");
        CHECK(run(s, {"zrevrange", "z", "0", "-1"}) ==
              "*3\r\n$1\r\nc\r\n$1\r\nb\r\n$1\r\na\r\n");
    }

    // 10. ZSCORE 缺成员 / 缺 key -> nil
    {
        Store s;
        run(s, {"zadd", "z", "1", "a"});
        CHECK(run(s, {"zscore", "z", "nope"}) == "$-1\r\n");
        CHECK(run(s, {"zscore", "nokey", "a"}) == "$-1\r\n");
    }

    // 11. 类型不对
    {
        Store s;
        run(s, {"set", "str", "v"});
        const std::string wrong =
            "-WRONGTYPE Operation against a key holding the wrong kind of value\r\n";
        CHECK(run(s, {"zadd", "str", "1", "a"}) == wrong);
        CHECK(run(s, {"zscore", "str", "a"}) == wrong);
        CHECK(run(s, {"zrange", "str", "0", "-1"}) == wrong);
        CHECK(run(s, {"zrevrange", "str", "0", "-1"}) == wrong);
        CHECK(run(s, {"get", "str"}) == "$1\r\nv\r\n");
    }

    // 12. 参数错误
    {
        Store s;
        CHECK(run(s, {"zadd", "z", "1"}) ==
              "-ERR wrong number of arguments for 'zadd' command\r\n");
        CHECK(run(s, {"zadd", "z", "1", "a", "2"}) == "-ERR syntax error\r\n");
        CHECK(run(s, {"zscore", "z"}) ==
              "-ERR wrong number of arguments for 'zscore' command\r\n");
        CHECK(run(s, {"zrange", "z", "0"}) ==
              "-ERR wrong number of arguments for 'zrange' command\r\n");
        CHECK(run(s, {"zrange", "z", "x", "y"}) ==
              "-ERR value is not an integer or out of range\r\n");
    }

    // 13. 对已有 zset 做 ZADD 不会清掉 TTL
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        run(s, {"zadd", "z", "1", "a"});
        run(s, {"expire", "z", "100"});
        CHECK(run(s, {"ttl", "z"}) == ":100\r\n");
        run(s, {"zadd", "z", "2", "b"});
        CHECK(run(s, {"ttl", "z"}) == ":100\r\n");
    }

    // 14. 二进制安全的 member
    {
        Store s;
        const std::string m("a\0b", 3);
        CHECK(run(s, {"zadd", "z", "1", m}) == ":1\r\n");
        CHECK(run(s, {"zscore", "z", m}) == "$1\r\n1\r\n");
        CHECK(run(s, {"zrange", "z", "0", "-1"}) == "*1\r\n$3\r\n" + m + "\r\n");
    }

        // 15. ZCARD：不存在的 key 回 0
    {
        Store s;
        CHECK(run(s, {"zcard", "z"}) == ":0\r\n");
        run(s, {"zadd", "z", "1", "a"});
        CHECK(run(s, {"zcard", "z"}) == ":1\r\n");
        run(s, {"zadd", "z", "2", "b", "3", "c"});
        CHECK(run(s, {"zcard", "z"}) == ":3\r\n");
        CHECK(run(s, {"zcard", "nokey"}) == ":0\r\n");
    }

    // 16. ZRANK / ZREVRANK：0-based
    {
        Store s;
        run(s, {"zadd", "z", "10", "a", "20", "b", "30", "c"});
        CHECK(run(s, {"zrank", "z", "a"}) == ":0\r\n");
        CHECK(run(s, {"zrank", "z", "b"}) == ":1\r\n");
        CHECK(run(s, {"zrank", "z", "c"}) == ":2\r\n");
        CHECK(run(s, {"zrevrank", "z", "a"}) == ":2\r\n");
        CHECK(run(s, {"zrevrank", "z", "b"}) == ":1\r\n");
        CHECK(run(s, {"zrevrank", "z", "c"}) == ":0\r\n");
    }

    // 17. 改分之后排名跟着变（跳表挪位置 + span 一起更新的验证）
    {
        Store s;
        run(s, {"zadd", "z", "10", "a", "20", "b", "30", "c"});
        CHECK(run(s, {"zrank", "z", "a"}) == ":0\r\n");
        run(s, {"zadd", "z", "40", "a"});                  // a 变成最大
        CHECK(run(s, {"zrank", "z", "a"}) == ":2\r\n");
        CHECK(run(s, {"zrevrank", "z", "a"}) == ":0\r\n");
        CHECK(run(s, {"zrank", "z", "b"}) == ":0\r\n");    // b 顺位前移
    }

    // 18. ZRANK 缺成员 / 缺 key -> nil
    {
        Store s;
        run(s, {"zadd", "z", "1", "a"});
        CHECK(run(s, {"zrank", "z", "nope"}) == "$-1\r\n");
        CHECK(run(s, {"zrank", "nokey", "a"}) == "$-1\r\n");
        CHECK(run(s, {"zrevrank", "z", "nope"}) == "$-1\r\n");
    }

    // 19. 交叉验证：对每个成员，ZRANK 必须等于它在 ZRANGE 里的下标
    {
        Store s;
        run(s, {"zadd", "z", "5", "e", "1", "a", "3", "c", "3", "d", "1", "b"});
        const int64_t n = 5;
        for (int64_t i = 0; i < n; ++i) {
            const std::string idx = std::to_string(i);
            const std::string one = run(s, {"zrange", "z", idx, idx});
            // one 形如 "*1\r\n$1\r\nx\r\n"：跳过数组头和 bulk 头，取中间正文
            const std::size_t crlf1 = one.find("\r\n");
            const std::size_t crlf2 = one.find("\r\n", crlf1 + 2);
            CHECK(crlf2 != std::string::npos);
            const std::string member = one.substr(crlf2 + 2, one.size() - (crlf2 + 2) - 2);
            CHECK(run(s, {"zrank", "z", member}) == ":" + idx + "\r\n");
            const std::string rev = std::to_string(n - 1 - i);
            CHECK(run(s, {"zrevrank", "z", member}) == ":" + rev + "\r\n");
        }
    }

    // 20. 类型不对 + 参数个数
    {
        Store s;
        run(s, {"set", "str", "v"});
        const std::string wrong =
            "-WRONGTYPE Operation against a key holding the wrong kind of value\r\n";
        CHECK(run(s, {"zcard", "str"}) == wrong);
        CHECK(run(s, {"zrank", "str", "a"}) == wrong);
        CHECK(run(s, {"zrevrank", "str", "a"}) == wrong);

        CHECK(run(s, {"zcard"}) ==
              "-ERR wrong number of arguments for 'zcard' command\r\n");
        CHECK(run(s, {"zcard", "z", "x"}) ==
              "-ERR wrong number of arguments for 'zcard' command\r\n");
        CHECK(run(s, {"zrank", "z"}) ==
              "-ERR wrong number of arguments for 'zrank' command\r\n");
        CHECK(run(s, {"zrevrank", "z"}) ==
              "-ERR wrong number of arguments for 'zrevrank' command\r\n");
    }


    std::printf("test_zset: all passed\n");
    return 0;
}
