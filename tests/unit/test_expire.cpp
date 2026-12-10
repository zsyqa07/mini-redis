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

// 假时钟：命令层的 EXPIRE 用的是 store.nowMs()，所以这里换时钟对命令同样生效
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
    // 1. EXPIRE 不存在的 key -> 0
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        CHECK(run(s, {"expire", "nokey", "10"}) == ":0\r\n");
    }

    // 2. EXPIRE 存在 -> 1，TTL 读到 10
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        run(s, {"set", "k", "v"});
        CHECK(run(s, {"ttl", "k"}) == ":-1\r\n");     // 还没设过期
        CHECK(run(s, {"expire", "k", "10"}) == ":1\r\n");
        CHECK(run(s, {"ttl", "k"}) == ":10\r\n");
    }

    // 3. TTL 不存在 -> -2
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        CHECK(run(s, {"ttl", "nokey"}) == ":-2\r\n");
    }

    // 4. TTL 是四舍五入到秒：(剩余毫秒 + 500) / 1000
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        run(s, {"set", "k", "v"});
        run(s, {"expire", "k", "10"});
        clk.now += 500;                                // 剩 9500ms
        CHECK(run(s, {"ttl", "k"}) == ":10\r\n");
        clk.now += 100;                                // 剩 9400ms
        CHECK(run(s, {"ttl", "k"}) == ":9\r\n");
    }

    // 5. 到期后：TTL -2，GET nil
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        run(s, {"set", "k", "v"});
        run(s, {"expire", "k", "1"});
        clk.now += 1500;
        CHECK(run(s, {"ttl", "k"}) == ":-2\r\n");
        CHECK(run(s, {"get", "k"}) == "$-1\r\n");
    }

    // 6. PERSIST：去掉 TTL 保留值
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        run(s, {"set", "k", "v"});
        run(s, {"expire", "k", "100"});
        CHECK(run(s, {"persist", "k"}) == ":1\r\n");
        CHECK(run(s, {"ttl", "k"}) == ":-1\r\n");
        CHECK(run(s, {"get", "k"}) == "$1\r\nv\r\n");
    }

    // 7. PERSIST 本来就没 TTL / key 不存在 -> 0
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        run(s, {"set", "k", "v"});
        CHECK(run(s, {"persist", "k"}) == ":0\r\n");
        CHECK(run(s, {"persist", "nokey"}) == ":0\r\n");
    }

    // 8. 重新 SET 会清掉 TTL（命令层验证一遍）
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        run(s, {"set", "k", "v1"});
        run(s, {"expire", "k", "100"});
        run(s, {"set", "k", "v2"});
        CHECK(run(s, {"ttl", "k"}) == ":-1\r\n");
    }

    // 9. EXPIRE 非整数 -> 报错，且不动原来的 key
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        run(s, {"set", "k", "v"});
        CHECK(run(s, {"expire", "k", "abc"}) ==
              "-ERR value is not an integer or out of range\r\n");
        CHECK(run(s, {"ttl", "k"}) == ":-1\r\n");
        CHECK(run(s, {"expire", "k", "10abc"}) ==
              "-ERR value is not an integer or out of range\r\n");
    }

    // 10. EXPIRE 0 / 负数：立即删除，返回 1（Redis 语义）
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        run(s, {"set", "k", "v"});
        CHECK(run(s, {"expire", "k", "0"}) == ":1\r\n");
        CHECK(run(s, {"exists", "k"}) == ":0\r\n");

        run(s, {"set", "k2", "v"});
        CHECK(run(s, {"expire", "k2", "-5"}) == ":1\r\n");
        CHECK(run(s, {"ttl", "k2"}) == ":-2\r\n");
    }

    // 11. EXPIRE 超大值 -> invalid expire time，而不是溢出成负数
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        run(s, {"set", "k", "v"});
        CHECK(run(s, {"expire", "k", "99999999999999999"}) ==
              "-ERR invalid expire time in 'expire' command\r\n");
    }

    // 12. DBSIZE
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        CHECK(run(s, {"dbsize"}) == ":0\r\n");
        run(s, {"set", "a", "1"});
        run(s, {"set", "b", "2"});
        CHECK(run(s, {"dbsize"}) == ":2\r\n");
    }

    // 13. 参数个数
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        CHECK(run(s, {"expire", "k"}) ==
              "-ERR wrong number of arguments for 'expire' command\r\n");
        CHECK(run(s, {"ttl"}) ==
              "-ERR wrong number of arguments for 'ttl' command\r\n");
        CHECK(run(s, {"persist"}) ==
              "-ERR wrong number of arguments for 'persist' command\r\n");
        CHECK(run(s, {"dbsize", "x"}) ==
              "-ERR wrong number of arguments for 'dbsize' command\r\n");
    }

    std::printf("test_expire: all passed\n");
    return 0;
}
