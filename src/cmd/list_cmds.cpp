#include "cmd/list_cmds.h"

#include <cstdint>
#include <memory>
#include <string>

namespace mini_redis {

namespace {

// 写命令专用：拿一个可写的 list，key 不存在就创建
ListObject* listForWrite(CommandContext& ctx, RespWriter& out, const std::string& key) {
    Object* obj = ctx.store.get(key);
    if (obj == nullptr) {
        auto created = std::make_unique<ListObject>();
        ListObject* raw = created.get();
        ctx.store.set(key, std::move(created));
        return raw;
    }
    if (obj->type() != ObjType::kList) {
        out.error(kWrongType);
        return nullptr;
    }
    return static_cast<ListObject*>(obj);
}

}  // namespace

void cmdLpush(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    ListObject* l = listForWrite(ctx, out, cmd.args[1]);
    if (l == nullptr) return;

    // 逐个 push 到头部：LPUSH k a b c 的结果是 c, b, a
    // （每个元素都插到当前头部，所以最后一个参数最后插、排在最前）
    std::size_t len = 0;
    for (std::size_t i = 2; i < cmd.args.size(); ++i) {
        len = l->pushFront(cmd.args[i]);
    }
    out.integer(static_cast<int64_t>(len));
}

void cmdRpush(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    ListObject* l = listForWrite(ctx, out, cmd.args[1]);
    if (l == nullptr) return;

    // 顺序追加到尾部：RPUSH k a b c 的结果是 a, b, c
    std::size_t len = 0;
    for (std::size_t i = 2; i < cmd.args.size(); ++i) {
        len = l->pushBack(cmd.args[i]);
    }
    out.integer(static_cast<int64_t>(len));
}

void cmdLlen(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    // LLEN 不存在的 key 回 0，不是 nil
    Object* obj = ctx.store.get(cmd.args[1]);
    if (obj == nullptr) {
        out.integer(0);
        return;
    }
    if (obj->type() != ObjType::kList) {
        out.error(kWrongType);
        return;
    }
    out.integer(static_cast<int64_t>(static_cast<ListObject*>(obj)->size()));
}

void cmdLrange(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    int64_t start = 0;
    int64_t stop = 0;
    if (!parseInt64(cmd.args[2], &start) || !parseInt64(cmd.args[3], &stop)) {
        out.error("ERR value is not an integer or out of range");
        return;
    }

    // LRANGE 不存在的 key 回空数组，不是 nil
    Object* obj = ctx.store.get(cmd.args[1]);
    if (obj == nullptr) {
        out.array(0);
        return;
    }
    if (obj->type() != ObjType::kList) {
        out.error(kWrongType);
        return;
    }

    const auto& items = static_cast<ListObject*>(obj)->items();
    const int64_t len = static_cast<int64_t>(items.size());

    // 下标语义（照 Redis 的 lrangeCommand）：
    //   负数 = 从尾部倒着数；start 小于 0 时夹到 0；stop 超出时夹到最后一个
    if (start < 0) start += len;
    if (stop < 0) stop += len;
    if (start < 0) start = 0;

    if (start > stop || start >= len) {
        out.array(0);           // 区间为负或起点越界 -> 空数组
        return;
    }
    if (stop >= len) stop = len - 1;

    const std::size_t count = static_cast<std::size_t>(stop - start + 1);
    out.array(count);
    for (int64_t i = start; i <= stop; ++i) {
        out.bulk(items[static_cast<std::size_t>(i)]);
    }
}

}  // namespace mini_redis
