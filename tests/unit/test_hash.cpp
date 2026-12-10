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
    // 1. HSET 新 key -> 1，HGET 读回
    {
        Store s;
        CHECK(run(s, {"hset", "h", "f", "v"}) == ":1\r\n");
        CHECK(run(s, {"hget", "h", "f"}) == "$1\r\nv\r\n");
    }

    // 2. HSET 已有字段 -> 0（覆盖也算成功，但不算新增）
    {
        Store s;
        run(s, {"hset", "h", "f", "v1"});
        CHECK(run(s, {"hset", "h", "f", "v2"}) == ":0\r\n");
        CHECK(run(s, {"hget", "h", "f"}) == "$2\r\nv2\r\n");
    }

    // 3. HSET 多个字段，返回新增个数
    {
        Store s;
        CHECK(run(s, {"hset", "h", "a", "1", "b", "2", "c", "3"}) == ":3\r\n");
        CHECK(run(s, {"hset", "h", "a", "9", "d", "4"}) == ":1\r\n");   // a 覆盖，d 新增
        CHECK(run(s, {"hget", "h", "a"}) == "$1\r\n9\r\n");
        CHECK(run(s, {"hget", "h", "d"}) == "$1\r\n4\r\n");
    }

    // 4. HGET 缺 field / 缺 key -> nil
    {
        Store s;
        run(s, {"hset", "h", "f", "v"});
        CHECK(run(s, {"hget", "h", "nofield"}) == "$-1\r\n");
        CHECK(run(s, {"hget", "nokey", "f"}) == "$-1\r\n");
    }

    // 5. 类型不对：string 上 HGET / HSET / HDEL 都回 WRONGTYPE
    {
        Store s;
        run(s, {"set", "str", "v"});
        CHECK(run(s, {"hget", "str", "f"}) ==
              "-WRONGTYPE Operation against a key holding the wrong kind of value\r\n");
        CHECK(run(s, {"hset", "str", "f", "x"}) ==
              "-WRONGTYPE Operation against a key holding the wrong kind of value\r\n");
        CHECK(run(s, {"hdel", "str", "f"}) ==
              "-WRONGTYPE Operation against a key holding the wrong kind of value\r\n");
        // 原值不能被破坏
        CHECK(run(s, {"get", "str"}) == "$1\r\nv\r\n");
    }

    // 6. 反向：hash 上执行 GET -> WRONGTYPE
    {
        Store s;
        run(s, {"hset", "h", "f", "v"});
        CHECK(run(s, {"get", "h"}) ==
              "-WRONGTYPE Operation against a key holding the wrong kind of value\r\n");
    }

    // 7. HDEL 单字段 / 多字段（含不存在的）
    {
        Store s;
        run(s, {"hset", "h", "a", "1", "b", "2", "c", "3"});
        CHECK(run(s, {"hdel", "h", "a"}) == ":1\r\n");
        CHECK(run(s, {"hdel", "h", "a"}) == ":0\r\n");                 // 再删没有了
        CHECK(run(s, {"hdel", "h", "b", "nofield", "c"}) == ":2\r\n");
    }

    // 8. HDEL 删空最后一个字段后，整个 key 消失
    {
        Store s;
        run(s, {"hset", "h", "f", "v"});
        CHECK(run(s, {"hdel", "h", "f"}) == ":1\r\n");
        CHECK(run(s, {"exists", "h"}) == ":0\r\n");
        CHECK(run(s, {"hget", "h", "f"}) == "$-1\r\n");
        CHECK(run(s, {"dbsize"}) == ":0\r\n");
    }

    // 9. HDEL 不存在的 key -> :0（不是 nil）
    {
        Store s;
        CHECK(run(s, {"hdel", "nokey", "f"}) == ":0\r\n");
    }

    // 10. HSET 奇参数个数 -> wrong number of arguments
    {
        Store s;
        CHECK(run(s, {"hset", "h", "a", "1", "b"}) ==
              "-ERR wrong number of arguments for 'hset' command\r\n");
        CHECK(run(s, {"hset", "h"}) ==
              "-ERR wrong number of arguments for 'hset' command\r\n");
    }

    // 11. 对已存在的 hash 做 HSET 不会清掉它的 TTL
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        run(s, {"hset", "h", "f", "v"});
        run(s, {"expire", "h", "100"});
        CHECK(run(s, {"ttl", "h"}) == ":100\r\n");
        run(s, {"hset", "h", "g", "v2"});
        CHECK(run(s, {"ttl", "h"}) == ":100\r\n");   // TTL 还在
    }

    // 12. 二进制安全：field / value 带 '\0'
    {
        Store s;
        const std::string field("f\0x", 3);
        const std::string value("v\0y", 3);
        CHECK(run(s, {"hset", "h", field, value}) == ":1\r\n");
        const std::string reply = run(s, {"hget", "h", field});
        CHECK(reply == "$3\r\n" + value + "\r\n");
    }

    std::printf("test_hash: all passed\n");
    return 0;
}
