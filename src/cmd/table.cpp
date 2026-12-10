#include "cmd/table.h"

#include <cstddef>
#include <string>

#include "cmd/expire_cmds.h"
#include "cmd/hash_cmds.h"
#include "cmd/list_cmds.h"
#include "cmd/string_cmds.h"
#include "cmd/zset_cmds.h"
#include "cmd/admin_cmds.h"

namespace mini_redis {

namespace {

// 一条命令的元信息。Redis 也是"名字 + arity + handler"三件套。
// 表按名字排好序，命令多了可以换二分查找；现在 6 条，线性扫足够。
struct CommandSpec {
    const char*     name;    // 全小写
    int             arity;   // >0 精确（含命令名），<0 至少 |arity|
    bool            write;   // true = 会改数据，执行成功后要写 AOF
    CommandHandler  handler;
};

const CommandSpec kCommands[] = {
    {"bgrewriteaof", 1, false, cmdBgrewriteaof},
    {"dbsize",      1, false, cmdDbsize},
    {"del",        -2, true,  cmdDel},
    {"echo",        2, false, cmdEcho},
    {"exists",     -2, false, cmdExists},
    {"expire",      3, true,  cmdExpire},
    {"get",         2, false, cmdGet},
    {"hdel",       -3, true,  cmdHdel},
    {"hget",        3, false, cmdHget},
    {"hset",       -4, true,  cmdHset},
    {"llen",        2, false, cmdLlen},
    {"lpush",      -3, true,  cmdLpush},
    {"lrange",      4, false, cmdLrange},
    {"rpush",      -3, true,  cmdRpush},
    {"persist",     2, true,  cmdPersist},
    {"pexpireat",   3, true,  cmdPexpireat},
    {"ping",       -1, false, cmdPing},
    {"set",         3, true,  cmdSet},
    {"ttl",         2, false, cmdTtl},
    {"zadd",       -4, true,  cmdZadd},
    {"zcard",       2, false, cmdZcard},
    {"zrange",     -4, false, cmdZrange},
    {"zrank",       3, false, cmdZrank},
    {"zrevrange",  -4, false, cmdZrevrange},
    {"zrevrank",    3, false, cmdZrevrank},
    {"zscore",      3, false, cmdZscore},  
};

constexpr std::size_t kCommandCount = sizeof(kCommands) / sizeof(kCommands[0]);

const CommandSpec* find(const std::string& name) {
    for (std::size_t i = 0; i < kCommandCount; ++i) {
        if (equalsIgnoreCase(name, kCommands[i].name)) return &kCommands[i];
    }
    return nullptr;
}

}  // namespace

void executeCommand(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    if (cmd.args.empty()) {
        out.error("ERR empty command");
        return;
    }

    const CommandSpec* spec = find(cmd.args[0]);
    if (spec == nullptr) {
        // Redis 的原文更啰嗦,会带上后面的参数，这里简化
        out.error("ERR unknown command '" + cmd.args[0] + "'");
        return;
    }

    if (!arityOk(spec->arity, cmd.args.size())) {
        // 报错时用命令的规范小写名，和 Redis 一致：即使输入 SET 也报 'set'
        replyWrongArity(out, spec->name);
        return;
    }

    spec->handler(ctx, cmd, out);
}


const std::vector<std::string>* executeAndGetPropagation(
    CommandContext& ctx, const Command& cmd, RespWriter& out) {
    executeCommand(ctx, cmd, out);

    // 三个条件缺一不可：是写命令、没回错误、确实改了数据
    if (cmd.args.empty() || !isWriteCommand(cmd.args[0])) return nullptr;
    if (isErrorReply(out) || ctx.suppressPropagation) return nullptr;

    // handler 指定了落盘形式就用它的（EXPIRE -> PEXPIREAT），否则落原命令
    return ctx.propagateAs.empty() ? &cmd.args : &ctx.propagateAs;
}

bool isWriteCommand(const std::string& name) {
    const CommandSpec* spec = find(name);
    return spec != nullptr && spec->write;
}

}  // namespace mini_redis
