#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include <memory>

#include "cmd/command.h"
#include "cmd/table.h"
#include "persistence/aof.h"
#include "persistence/aof_rewrite.h"
#include "resp/parser.h"
#include "store/store.h"
#include "test_util.h"

using mini_redis::Aof;
using mini_redis::Command;
using mini_redis::CommandContext;
using mini_redis::FsyncPolicy;
using mini_redis::RespParser;
using mini_redis::RespWriter;
using mini_redis::Store;
using mini_redis::AofLoadResult;
using mini_redis::loadAof;

namespace {

using mini_redis::AofRewriteResult;
using mini_redis::rewriteAof;

const char* kPath = "test_appendonly.aof";

std::string readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

void removeFile(const std::string& path) { std::remove(path.c_str()); }

struct FakeClock {
    int64_t now = 1000000;
};

CommandContext run(Store& store, std::initializer_list<std::string> args, RespWriter* out) {
    Command cmd;
    cmd.args.assign(args.begin(), args.end());
    CommandContext ctx{store};
    mini_redis::executeCommand(ctx, cmd, *out);
    return ctx;
}

}  // namespace

int main() {
    // 1. 追加一条 SET，文件内容就是 RESP 原文
    {
        removeFile(kPath);
        {
            Aof aof(kPath, FsyncPolicy::kNo);
            CHECK(aof.opened());
            CHECK(aof.append({"SET", "k", "v"}));
        }
        CHECK(readFile(kPath) == "*3\r\n$3\r\nSET\r\n$1\r\nk\r\n$1\r\nv\r\n");
        removeFile(kPath);
    }

    // 2. 多条追加按顺序拼接
    {
        removeFile(kPath);
        {
            Aof aof(kPath, FsyncPolicy::kNo);
            aof.append({"SET", "a", "1"});
            aof.append({"DEL", "a"});
            CHECK(aof.commandsWritten() == 2);
            CHECK(aof.bytesWritten() ==
                  std::string("*3\r\n$3\r\nSET\r\n$1\r\na\r\n$1\r\n1\r\n").size() +
                      std::string("*2\r\n$3\r\nDEL\r\n$1\r\na\r\n").size());
        }
        CHECK(readFile(kPath) ==
              "*3\r\n$3\r\nSET\r\n$1\r\na\r\n$1\r\n1\r\n*2\r\n$3\r\nDEL\r\n$1\r\na\r\n");
        removeFile(kPath);
    }

    // 3. 二进制安全的参数
    {
        removeFile(kPath);
        const std::string body("a\0b", 3);
        {
            Aof aof(kPath, FsyncPolicy::kNo);
            aof.append({"SET", "k", body});
        }
        CHECK(readFile(kPath) == "*3\r\n$3\r\nSET\r\n$1\r\nk\r\n$3\r\n" + body + "\r\n");
        removeFile(kPath);
    }

    // 4. 交叉验证：AOF 文件的内容能被我们自己的解析器原样解析回来
    {
        removeFile(kPath);
        {
            Aof aof(kPath, FsyncPolicy::kNo);
            aof.append({"ZADD", "board", "250", "李四"});
            aof.append({"HSET", "u", "name", "张三"});
        }
        const std::string content = readFile(kPath);
        RespParser p;
        p.feed(content.data(), content.size());

        Command c1;
        CHECK(p.parse(&c1) == mini_redis::ParseStatus::kOk);
        CHECK(c1.args.size() == 4 && c1.args[0] == "ZADD" && c1.args[3] == "李四");

        Command c2;
        CHECK(p.parse(&c2) == mini_redis::ParseStatus::kOk);
        CHECK(c2.args.size() == 4 && c2.args[0] == "HSET" && c2.args[3] == "张三");
        removeFile(kPath);
    }

    // 5. O_APPEND：第二次打开是往后接，不会覆盖已有内容
    {
        removeFile(kPath);
        {
            Aof aof(kPath, FsyncPolicy::kNo);
            aof.append({"SET", "a", "1"});
        }
        {
            Aof aof2(kPath, FsyncPolicy::kNo);
            aof2.append({"SET", "b", "2"});
        }
        CHECK(readFile(kPath) ==
              "*3\r\n$3\r\nSET\r\n$1\r\na\r\n$1\r\n1\r\n*3\r\n$3\r\nSET\r\n$1\r\nb\r\n$1\r\n2\r\n");
        removeFile(kPath);
    }

    // 6. isWriteCommand：写命令必须全部标对，否则 AOF 会漏记
    {
        const char* writes[] = {"set", "del", "hset", "hdel", "lpush",
                                "expire", "persist", "pexpireat", "zadd"};
        for (const char* n : writes) CHECK(mini_redis::isWriteCommand(n));

        const char* reads[] = {"get", "exists", "ttl", "dbsize", "ping", "echo",
                               "hget", "llen", "lrange", "zcard", "zrange",
                               "zrank", "zrevrank", "zscore"};
        for (const char* n : reads) CHECK(!mini_redis::isWriteCommand(n));

        CHECK(!mini_redis::isWriteCommand("nosuchcmd"));
        CHECK(mini_redis::isWriteCommand("SET"));   // 大小写不敏感
    }

    // 7. EXPIRE 落盘时必须变成 PEXPIREAT + 绝对时间
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        RespWriter out;
        run(s, {"set", "k", "v"}, &out);
        out.clear();
        CommandContext ctx = run(s, {"expire", "k", "10"}, &out);

        CHECK(out.str() == ":1\r\n");
        CHECK(!ctx.suppressPropagation);
        CHECK(ctx.propagateAs.size() == 3);
        CHECK(ctx.propagateAs[0] == "PEXPIREAT");
        CHECK(ctx.propagateAs[1] == "k");
        CHECK(ctx.propagateAs[2] == "1010000");   // now(1000000) + 10*1000
    }

    // 8. EXPIRE 到过去的时间：落 DEL
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        RespWriter out;
        run(s, {"set", "k", "v"}, &out);
        out.clear();
        CommandContext ctx = run(s, {"expire", "k", "0"}, &out);
        CHECK(ctx.propagateAs.size() == 2);
        CHECK(ctx.propagateAs[0] == "DEL" && ctx.propagateAs[1] == "k");
    }

    // 9. 没改数据的写命令不落盘
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        RespWriter out;

        CommandContext del = run(s, {"del", "nokey"}, &out);
        CHECK(del.suppressPropagation);

        out.clear();
        CommandContext hdel = run(s, {"hdel", "nokey", "f"}, &out);
        CHECK(hdel.suppressPropagation);

        out.clear();
        CommandContext persist = run(s, {"persist", "nokey"}, &out);
        CHECK(persist.suppressPropagation);

        out.clear();
        CommandContext expire = run(s, {"expire", "nokey", "10"}, &out);
        CHECK(expire.suppressPropagation);
    }

    // 10. 有改动的写命令不许被 suppress
    {
        Store s;
        RespWriter out;
        CommandContext set = run(s, {"set", "k", "v"}, &out);
        CHECK(!set.suppressPropagation);

        CommandContext del = run(s, {"del", "k"}, &out);
        CHECK(!del.suppressPropagation);
    }

    // 11. isErrorReply：错误回复不写 AOF
    {
        RespWriter ok;
        ok.simple("OK");
        CHECK(!mini_redis::isErrorReply(ok));

        RespWriter err;
        err.error("ERR boom");
        CHECK(mini_redis::isErrorReply(err));

        RespWriter empty;
        CHECK(!mini_redis::isErrorReply(empty));
    }

    std::printf("test_aof: all passed\n");
    return 0;

        // 12. loadAof：文件不存在时安全返回（首次启动就是这种情况）
    {
        const AofLoadResult r = loadAof("no_such_file.aof", [](const std::vector<std::string>&) {});
        CHECK(r.commands == 0);
        CHECK(!r.truncated && !r.corrupted && !r.openFailed);
        CHECK(r.validBytes == 0);
    }

    // 13. loadAof 按顺序读回命令
    {
        removeFile(kPath);
        {
            Aof aof(kPath, FsyncPolicy::kNo);
            aof.append({"set", "k", "v"});
            aof.append({"del", "k"});
        }
        std::vector<std::vector<std::string>> got;
        const AofLoadResult r = loadAof(kPath, [&got](const std::vector<std::string>& a) {
            got.push_back(a);
        });
        CHECK(r.commands == 2);
        CHECK(!r.truncated && !r.corrupted && !r.openFailed);
        CHECK(r.validBytes == readFile(kPath).size());
        CHECK(got.size() == 2);
        CHECK(got[0] == std::vector<std::string>({"set", "k", "v"}));
        CHECK(got[1] == std::vector<std::string>({"del", "k"}));
        removeFile(kPath);
    }

    // 14. 尾部半条命令（宕机时写了一半）-> truncated，validBytes 指向完整部分
    {
        removeFile(kPath);
        {
            Aof aof(kPath, FsyncPolicy::kNo);
            aof.append({"set", "k", "v"});
        }
        const std::string good = readFile(kPath);
        {
            std::ofstream f(kPath, std::ios::binary | std::ios::app);
            f << "*3\r\n$3\r\nSE";     // 半条命令
        }
        std::vector<std::vector<std::string>> got;
        const AofLoadResult r = loadAof(kPath, [&got](const std::vector<std::string>& a) {
            got.push_back(a);
        });
        CHECK(r.commands == 1);
        CHECK(r.truncated);
        CHECK(!r.corrupted);
        CHECK(r.validBytes == good.size());
        CHECK(got.size() == 1 && got[0][0] == "set");
        removeFile(kPath);
    }

    // 15. 中间是非法内容 -> corrupted（不能安全重放）
    {
        removeFile(kPath);
        {
            std::ofstream f(kPath, std::ios::binary);
            f << "+PING\r\n";
        }
        const AofLoadResult r = loadAof(kPath, [](const std::vector<std::string>&) {});
        CHECK(r.corrupted);
        removeFile(kPath);
    }

    // 16. 端到端一致性：写一批命令 -> AOF -> 重放到新 Store，数据必须一模一样
    {
        removeFile(kPath);
        Store s1;
        {
            Aof aof(kPath, FsyncPolicy::kNo);
            const auto run1 = [&](std::initializer_list<std::string> args) {
                Command cmd;
                cmd.args.assign(args.begin(), args.end());
                RespWriter out;
                CommandContext ctx{s1};
                const std::vector<std::string>* log =
                    mini_redis::executeAndGetPropagation(ctx, cmd, out);
                if (log != nullptr) aof.append(*log);
            };
            run1({"set", "a", "1"});
            run1({"hset", "h", "f", "v"});
            run1({"lpush", "l", "x", "y"});
            run1({"zadd", "z", "10", "m1", "20", "m2"});
            run1({"expire", "z", "1000"});
            run1({"del", "a"});
        }

        Store s2;
        const AofLoadResult r = loadAof(kPath, [&s2](const std::vector<std::string>& args) {
            Command cmd;
            cmd.args = args;
            RespWriter sink;
            CommandContext ctx{s2};
            mini_redis::executeCommand(ctx, cmd, sink);
        });
        CHECK(r.commands == 6);
        CHECK(!r.truncated && !r.corrupted);

        CHECK(s1.size() == s2.size());
        CHECK(!s2.exists("a"));

        // 逐条比对一批只读命令的回复，比"看某个字段"更全面
        const std::vector<std::vector<std::string>> probes = {
            {"hget", "h", "f"},
            {"lrange", "l", "0", "-1"},
            {"zrange", "z", "0", "-1", "WITHSCORES"},
            {"ttl", "z"},
        };
        for (const auto& probe : probes) {
            RespWriter o1;
            RespWriter o2;
            Command c;
            c.args = probe;
            CommandContext x1{s1};
            mini_redis::executeCommand(x1, c, o1);
            c.args = probe;
            CommandContext x2{s2};
            mini_redis::executeCommand(x2, c, o2);
            CHECK(o1.str() == o2.str());
        }

        removeFile(kPath);
    }

      // 18. 重写：把 100 次覆盖写压成 1 条，值取最后一次
    {
        removeFile(kPath);
        Store s;
        s.set("k", std::make_unique<mini_redis::StringObject>("v99"));

        Aof aof(kPath, FsyncPolicy::kNo);
        for (int i = 0; i < 100; ++i) aof.append({"SET", "k", "v" + std::to_string(i)});
        aof.syncNow();

        const AofRewriteResult r = rewriteAof(kPath, s);
        CHECK(r.ok);
        CHECK(r.commands == 1);

        const AofLoadResult lr = loadAof(kPath, [](const std::vector<std::string>&) {});
        CHECK(lr.commands == 1);
        removeFile(kPath);
    }

    // 19. 重写 + 重放：四种类型 + TTL 都要原样还原
    {
        removeFile(kPath);
        FakeClock clk;
        Store s1([&clk] { return clk.now; });

        s1.set("str", std::make_unique<mini_redis::StringObject>("hello"));
        auto h = std::make_unique<mini_redis::HashObject>();
        h->set("f1", "v1");
        h->set("f2", "v2");
        s1.set("h", std::move(h));
        auto l = std::make_unique<mini_redis::ListObject>();
        l->pushBack("a");
        l->pushBack("b");
        l->pushBack("c");
        s1.set("l", std::move(l));
        auto z = std::make_unique<mini_redis::ZSetObject>();
        z->add(3.5, "m1");
        z->add(1.0, "m2");
        z->add(2.0, "m3");
        s1.set("z", std::move(z));
        s1.setExpire("str", clk.now + 60000);

        const AofRewriteResult r = rewriteAof(kPath, s1);
        CHECK(r.ok);

        Store s2([&clk] { return clk.now; });
        const AofLoadResult lr = loadAof(kPath, [&s2](const std::vector<std::string>& args) {
            Command cmd;
            cmd.args = args;
            RespWriter sink;
            CommandContext ctx{s2};
            mini_redis::executeCommand(ctx, cmd, sink);
        });
        CHECK(!lr.truncated && !lr.corrupted);
        CHECK(s1.size() == s2.size());

        const std::vector<std::vector<std::string>> probes = {
            {"get", "str"},
            {"hget", "h", "f1"},
            {"hget", "h", "f2"},
            {"lrange", "l", "0", "-1"},
            {"zrange", "z", "0", "-1", "WITHSCORES"},
            {"ttl", "str"},
        };
        for (const auto& probe : probes) {
            RespWriter o1;
            RespWriter o2;
            Command c;
            c.args = probe;
            CommandContext x1{s1};
            mini_redis::executeCommand(x1, c, o1);
            c.args = probe;
            CommandContext x2{s2};
            mini_redis::executeCommand(x2, c, o2);
            CHECK(o1.str() == o2.str());
        }
        removeFile(kPath);
    }

    // 20. 重写：空数据集 -> 空文件
    {
        removeFile(kPath);
        Store s;
        {
            Aof aof(kPath, FsyncPolicy::kNo);
            aof.append({"SET", "k", "v"});
        }
        const AofRewriteResult r = rewriteAof(kPath, s);
        CHECK(r.ok);
        CHECK(r.commands == 0);
        CHECK(readFile(kPath).empty());
        removeFile(kPath);
    }

    // 21. 重写：逻辑上已过期的 key 不该写进去
    {
        removeFile(kPath);
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        s.set("alive", std::make_unique<mini_redis::StringObject>("1"));
        s.set("dead", std::make_unique<mini_redis::StringObject>("2"));
        s.setExpire("dead", clk.now + 10);

        clk.now += 20;   // dead 过期

        const AofRewriteResult r = rewriteAof(kPath, s);
        CHECK(r.ok);
        CHECK(r.commands == 1);   // 只有 alive

        std::vector<std::vector<std::string>> got;
        loadAof(kPath, [&got](const std::vector<std::string>& a) { got.push_back(a); });
        CHECK(got.size() == 1 && got[0][1] == "alive");
        removeFile(kPath);
    }

    // 22. 重写：大集合会分块（> 64 个元素），分块后重放仍然正确
    {
        removeFile(kPath);
        Store s1;
        auto l = std::make_unique<mini_redis::ListObject>();
        for (int i = 0; i < 200; ++i) l->pushBack("e" + std::to_string(i));
        s1.set("biglist", std::move(l));

        auto h = std::make_unique<mini_redis::HashObject>();
        for (int i = 0; i < 200; ++i) h->set("f" + std::to_string(i), "v" + std::to_string(i));
        s1.set("bighash", std::move(h));

        const AofRewriteResult r = rewriteAof(kPath, s1);
        CHECK(r.ok);
        CHECK(r.commands > 2);   // 至少被切成了多块

        Store s2;
        loadAof(kPath, [&s2](const std::vector<std::string>& args) {
            Command cmd;
            cmd.args = args;
            RespWriter sink;
            CommandContext ctx{s2};
            mini_redis::executeCommand(ctx, cmd, sink);
        });

        RespWriter o1;
        RespWriter o2;
        Command c;
        c.args = {"lrange", "biglist", "0", "-1"};
        CommandContext x1{s1};
        mini_redis::executeCommand(x1, c, o1);
        c.args = {"lrange", "biglist", "0", "-1"};
        CommandContext x2{s2};
        mini_redis::executeCommand(x2, c, o2);
        CHECK(o1.str() == o2.str());
        CHECK(o1.str().size() > 200);
        removeFile(kPath);
    }

    // 23. BGREWRITEAOF：没有钩子时明确报错；有钩子时按 Redis 文案回复
    {
        Store s;
        RespWriter out;
        Command cmd;
        cmd.args = {"bgrewriteaof"};

        CommandContext noHook{s};
        mini_redis::executeCommand(noHook, cmd, out);
        CHECK(mini_redis::isErrorReply(out));

        out.clear();
        CommandContext ok{s};
        ok.rewriteAofHook = [] { return std::string(); };
        mini_redis::executeCommand(ok, cmd, out);
        CHECK(out.str() == "+Background append only file rewriting started\r\n");

        out.clear();
        CommandContext bad{s};
        bad.rewriteAofHook = [] { return std::string("ERR boom"); };
        mini_redis::executeCommand(bad, cmd, out);
        CHECK(out.str() == "-ERR boom\r\n");
    }
  

}
