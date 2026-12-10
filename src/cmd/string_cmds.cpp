#include "cmd/string_cmds.h"

#include <cstdint>
#include <memory>
#include <string>

namespace mini_redis {

void cmdPing(CommandContext& /*ctx*/, const Command& cmd, RespWriter& out) {
    // PING / PING msg：Redis 的 arity 是 -1，多参数要在这里自己拦
    if (cmd.args.size() == 1) {
        out.simple("PONG");
    } else if (cmd.args.size() == 2) {
        out.bulk(cmd.args[1]);
    } else {
        replyWrongArity(out, "ping");
    }
}

void cmdEcho(CommandContext& /*ctx*/, const Command& cmd, RespWriter& out) {
    out.bulk(cmd.args[1]);
}

void cmdSet(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    // 目前只支持 SET key value。
    // EX/PX/NX/XX/KEEPTTL 尚未实现，多传参数会被 arity 拦住（arity = 3）；
    // 差异与取舍说明见 docs/known-differences.md。
    ctx.store.set(cmd.args[1], std::make_unique<StringObject>(cmd.args[2]));
    out.simple("OK");
}

void cmdGet(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    Object* obj = lookupObject(ctx.store, out, cmd.args[1], ObjType::kString);
    if (obj == nullptr) return;   // 不存在回 nil / 类型不对回 WRONGTYPE，已由 helper 写好
    out.bulk(static_cast<const StringObject*>(obj)->value());
}

void cmdDel(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    int64_t deleted = 0;
    for (std::size_t i = 1; i < cmd.args.size(); ++i) {
        if (ctx.store.del(cmd.args[i])) ++deleted;
    }
    out.integer(deleted);
    if (deleted == 0) ctx.suppressPropagation = true;   // 一个都没删掉
}

void cmdExists(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    int64_t count = 0;
    // 注意：同一个 key 传两次要算两次，Redis 就是这么数的
    for (std::size_t i = 1; i < cmd.args.size(); ++i) {
        if (ctx.store.exists(cmd.args[i])) ++count;
    }
    out.integer(count);
}

}  // namespace mini_redis
