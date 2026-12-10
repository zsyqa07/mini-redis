#include <memory>
#include <string>

#include "cmd/command.h"
#include "cmd/table.h"
#include "store/store.h"
#include "test_util.h"

using mini_redis::Command;
using mini_redis::CommandContext;
using mini_redis::ObjType;
using mini_redis::Object;
using mini_redis::RespWriter;
using mini_redis::Store;

namespace {

// 假的 hash 对象：用来验证 WRONGTYPE，不用等真的 hash 实现
class FakeHash : public Object {
public:
    ObjType type() const override { return ObjType::kHash; }
    const char* typeName() const override { return "hash"; }
};

// 跑一条命令，返回它产出的 RESP 字节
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
    // 1. SET -> +OK
    {
        Store s;
        CHECK(run(s, {"set", "k", "v"}) == "+OK\r\n");
    }

    // 2. GET 存在 / 不存在
    {
        Store s;
        CHECK(run(s, {"set", "k", "hello"}) == "+OK\r\n");
        CHECK(run(s, {"get", "k"}) == "$5\r\nhello\r\n");
        CHECK(run(s, {"get", "nokey"}) == "$-1\r\n");
    }

    // 3. 覆盖写
    {
        Store s;
        CHECK(run(s, {"set", "k", "v1"}) == "+OK\r\n");
        CHECK(run(s, {"set", "k", "v2"}) == "+OK\r\n");
        CHECK(run(s, {"get", "k"}) == "$2\r\nv2\r\n");
    }

    // 4. DEL 多个 key，返回删掉的个数
    {
        Store s;
        run(s, {"set", "a", "1"});
        run(s, {"set", "b", "2"});
        run(s, {"set", "c", "3"});
        CHECK(run(s, {"del", "a", "b", "nokey"}) == ":2\r\n");
        CHECK(run(s, {"get", "a"}) == "$-1\r\n");
        CHECK(run(s, {"get", "c"}) == "$1\r\n3\r\n");
    }

    // 5. EXISTS 多个 key；同一个 key 传两次要算两次
    {
        Store s;
        run(s, {"set", "a", "1"});
        CHECK(run(s, {"exists", "a"}) == ":1\r\n");
        CHECK(run(s, {"exists", "a", "a", "nokey"}) == ":2\r\n");
        CHECK(run(s, {"exists", "nokey"}) == ":0\r\n");
    }

    // 6. 命令名大小写不敏感
    {
        Store s;
        CHECK(run(s, {"SeT", "k", "v"}) == "+OK\r\n");
        CHECK(run(s, {"GeT", "k"}) == "$1\r\nv\r\n");
    }

    // 7. 未知命令
    {
        Store s;
        CHECK(run(s, {"foo", "bar"}) == "-ERR unknown command 'foo'\r\n");
    }

    // 8. 参数个数错误（注意报错里用小写规范名）
    {
        Store s;
        CHECK(run(s, {"get"}) == "-ERR wrong number of arguments for 'get' command\r\n");
        CHECK(run(s, {"set", "k"}) == "-ERR wrong number of arguments for 'set' command\r\n");
        CHECK(run(s, {"SET", "k", "v", "EX", "10"}) ==
              "-ERR wrong number of arguments for 'set' command\r\n");
        CHECK(run(s, {"ping", "a", "b"}) ==
              "-ERR wrong number of arguments for 'ping' command\r\n");
    }

    // 9. WRONGTYPE：值不是 string 时 GET 要报类型错误，而不是返回空
    {
        Store s;
        s.set("h", std::make_unique<FakeHash>());
        CHECK(run(s, {"get", "h"}) ==
              "-WRONGTYPE Operation against a key holding the wrong kind of value\r\n");
    }

    // 10. 二进制安全：值里带 '\0'，长度必须按字节数算
    {
        Store s;
        const std::string body("a\0b", 3);
        run(s, {"set", "k", body});
        const std::string reply = run(s, {"get", "k"});
        CHECK(reply == "$3\r\n" + body + "\r\n");
    }

    // 11. PING / ECHO 走命令表之后行为不变
    {
        Store s;
        CHECK(run(s, {"ping"}) == "+PONG\r\n");
        CHECK(run(s, {"ping", "hi"}) == "$2\r\nhi\r\n");
        CHECK(run(s, {"echo", "hello"}) == "$5\r\nhello\r\n");
    }

    std::printf("test_cmd: all passed\n");
    return 0;
}
