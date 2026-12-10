#include "cmd/hash_cmds.h"

#include <cstdint>
#include <memory>
#include <string>

namespace mini_redis {

namespace {

// 写命令专用：拿一个可写的 hash。key 不存在就创建，类型不对回 WRONGTYPE。
// 这里不能复用 lookupObject —— 那个"不存在回 nil"是读命令的语义，
// 而 HSET 遇到不存在的 key 必须创建。
HashObject* hashForWrite(CommandContext& ctx, RespWriter& out, const std::string& key) {
    Object* obj = ctx.store.get(key);
    if (obj == nullptr) {
        auto created = std::make_unique<HashObject>();
        HashObject* raw = created.get();
        ctx.store.set(key, std::move(created));
        return raw;
    }
    if (obj->type() != ObjType::kHash) {
        out.error(kWrongType);
        return nullptr;
    }
    return static_cast<HashObject*>(obj);
}

}  // namespace

void cmdHset(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    // arity -4 只保证至少 4 个参数；field/value 必须成对，这里自己查
    if (cmd.args.size() % 2 != 0) {
        replyWrongArity(out, "hset");
        return;
    }

    HashObject* h = hashForWrite(ctx, out, cmd.args[1]);
    if (h == nullptr) return;

    int64_t added = 0;
    for (std::size_t i = 2; i + 1 < cmd.args.size(); i += 2) {
        if (h->set(cmd.args[i], cmd.args[i + 1])) ++added;
    }
    out.integer(added);   // 只数"新增"的，覆盖不算
}

void cmdHget(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    Object* obj = lookupObject(ctx.store, out, cmd.args[1], ObjType::kHash);
    if (obj == nullptr) return;

    const auto* h = static_cast<const HashObject*>(obj);
    const std::string* v = h->get(cmd.args[2]);
    if (v == nullptr) {
        out.nullBulk();   // key 在、field 不在：nil
        return;
    }
    out.bulk(*v);
}

void cmdHdel(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    // 注意：HDEL 不存在的 key 要回 :0，不是 nil，所以不能用 lookupObject
    Object* obj = ctx.store.get(cmd.args[1]);
    if (obj == nullptr) {
        out.integer(0);
        ctx.suppressPropagation = true;   // 一个字段都没删掉，不用写 AOF
        return;
    }
    if (obj->type() != ObjType::kHash) {
        out.error(kWrongType);
        return;
    }

    auto* h = static_cast<HashObject*>(obj);
    int64_t removed = 0;
    for (std::size_t i = 2; i < cmd.args.size(); ++i) {
        if (h->erase(cmd.args[i])) ++removed;
    }

    // 关键语义：字段被删空后，整个 key 也要消失（之后 EXISTS 返回 0）。
    // 不删的话会留下一个"空 hash"的 key，和 Redis 行为不一致。
    if (h->size() == 0) ctx.store.del(cmd.args[1]);

    out.integer(removed);
    if (removed == 0) ctx.suppressPropagation = true;
}

}  // namespace mini_redis
