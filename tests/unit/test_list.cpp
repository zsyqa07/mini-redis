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
    // 1. LPUSH 单值 -> 长度 1
    {
        Store s;
        CHECK(run(s, {"lpush", "l", "a"}) == ":1\r\n");
        CHECK(run(s, {"lrange", "l", "0", "-1"}) == "*1\r\n$1\r\na\r\n");
    }

    // 2. LPUSH 多值：每个都插到头部，所以顺序是反的
    {
        Store s;
        CHECK(run(s, {"lpush", "l", "a", "b", "c"}) == ":3\r\n");
        CHECK(run(s, {"lrange", "l", "0", "-1"}) == "*3\r\n$1\r\nc\r\n$1\r\nb\r\n$1\r\na\r\n");
    }

    // 3. LRANGE 区间：越界会被裁剪，不是报错
    {
        Store s;
        run(s, {"lpush", "l", "a", "b", "c"});      // 列表: c b a
        CHECK(run(s, {"lrange", "l", "0", "1"}) == "*2\r\n$1\r\nc\r\n$1\r\nb\r\n");
        CHECK(run(s, {"lrange", "l", "1", "2"}) == "*2\r\n$1\r\nb\r\n$1\r\na\r\n");
        CHECK(run(s, {"lrange", "l", "0", "100"}) == "*3\r\n$1\r\nc\r\n$1\r\nb\r\n$1\r\na\r\n");
        CHECK(run(s, {"lrange", "l", "5", "10"}) == "*0\r\n");
    }

    // 4. 负下标
    {
        Store s;
        run(s, {"lpush", "l", "a", "b", "c"});      // c b a
        CHECK(run(s, {"lrange", "l", "-1", "-1"}) == "*1\r\n$1\r\na\r\n");
        CHECK(run(s, {"lrange", "l", "-2", "-1"}) == "*2\r\n$1\r\nb\r\n$1\r\na\r\n");
        CHECK(run(s, {"lrange", "l", "-100", "-1"}) ==
              "*3\r\n$1\r\nc\r\n$1\r\nb\r\n$1\r\na\r\n");
        CHECK(run(s, {"lrange", "l", "-100", "-50"}) == "*0\r\n");
    }

    // 5. start > stop -> 空数组
    {
        Store s;
        run(s, {"lpush", "l", "a", "b", "c"});
        CHECK(run(s, {"lrange", "l", "2", "1"}) == "*0\r\n");
    }

    // 6. 不存在的 key
    {
        Store s;
        CHECK(run(s, {"lrange", "nokey", "0", "-1"}) == "*0\r\n");
        CHECK(run(s, {"llen", "nokey"}) == ":0\r\n");
    }

    // 7. LLEN
    {
        Store s;
        CHECK(run(s, {"llen", "l"}) == ":0\r\n");
        run(s, {"lpush", "l", "a"});
        CHECK(run(s, {"llen", "l"}) == ":1\r\n");
        run(s, {"lpush", "l", "b", "c"});
        CHECK(run(s, {"llen", "l"}) == ":3\r\n");
    }

    // 8. 类型不对：string / hash 上的 list 命令都回 WRONGTYPE
    {
        Store s;
        run(s, {"set", "str", "v"});
        run(s, {"hset", "h", "f", "v"});
        const std::string wrong =
            "-WRONGTYPE Operation against a key holding the wrong kind of value\r\n";
        CHECK(run(s, {"lpush", "str", "x"}) == wrong);
        CHECK(run(s, {"llen", "str"}) == wrong);
        CHECK(run(s, {"lrange", "str", "0", "-1"}) == wrong);
        CHECK(run(s, {"lpush", "h", "x"}) == wrong);
        CHECK(run(s, {"get", "str"}) == "$1\r\nv\r\n");   // 原值没被破坏
    }

    // 9. 反向：list 上执行 GET / HGET
    {
        Store s;
        run(s, {"lpush", "l", "a"});
        const std::string wrong =
            "-WRONGTYPE Operation against a key holding the wrong kind of value\r\n";
        CHECK(run(s, {"get", "l"}) == wrong);
        CHECK(run(s, {"hget", "l", "f"}) == wrong);
    }

    // 10. 参数错误
    {
        Store s;
        CHECK(run(s, {"lpush", "l"}) ==
              "-ERR wrong number of arguments for 'lpush' command\r\n");
        CHECK(run(s, {"llen"}) ==
              "-ERR wrong number of arguments for 'llen' command\r\n");
        CHECK(run(s, {"lrange", "l", "0"}) ==
              "-ERR wrong number of arguments for 'lrange' command\r\n");
        CHECK(run(s, {"lrange", "l", "x", "y"}) ==
              "-ERR value is not an integer or out of range\r\n");
    }

    // 11. LPUSH 到已有 list 不会清掉它的 TTL
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        run(s, {"lpush", "l", "a"});
        run(s, {"expire", "l", "100"});
        CHECK(run(s, {"ttl", "l"}) == ":100\r\n");
        run(s, {"lpush", "l", "b"});
        CHECK(run(s, {"ttl", "l"}) == ":100\r\n");
    }

    // 12. 二进制安全
    {
        Store s;
        const std::string body("a\0b", 3);
        run(s, {"lpush", "l", body});
        CHECK(run(s, {"lrange", "l", "0", "-1"}) == "*1\r\n$3\r\n" + body + "\r\n");
    }

    // 13. RPUSH：顺序追加到尾部，和 LPUSH 相反
    {
        Store s;
        CHECK(run(s, {"rpush", "l", "a", "b", "c"}) == ":3\r\n");
        CHECK(run(s, {"lrange", "l", "0", "-1"}) ==
              "*3\r\n$1\r\na\r\n$1\r\nb\r\n$1\r\nc\r\n");

        // LPUSH 到同一个 list 会插到最前
        run(s, {"lpush", "l", "z"});
        CHECK(run(s, {"lrange", "l", "0", "-1"}) ==
              "*4\r\n$1\r\nz\r\n$1\r\na\r\n$1\r\nb\r\n$1\r\nc\r\n");
    }

    // 14. RPUSH 的类型检查与 TTL 保留
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        run(s, {"rpush", "l", "a"});
        run(s, {"expire", "l", "100"});
        CHECK(run(s, {"ttl", "l"}) == ":100\r\n");
        run(s, {"rpush", "l", "b"});
        CHECK(run(s, {"ttl", "l"}) == ":100\r\n");

        run(s, {"set", "str", "v"});
        CHECK(run(s, {"rpush", "str", "x"}) ==
              "-WRONGTYPE Operation against a key holding the wrong kind of value\r\n");
        CHECK(run(s, {"rpush", "l"}) ==
              "-ERR wrong number of arguments for 'rpush' command\r\n");
    }

    std::printf("test_list: all passed\n");
    return 0;
}
