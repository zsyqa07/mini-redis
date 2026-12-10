#include "cmd/zset_cmds.h"

#include "store/score_format.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace mini_redis {

namespace {

// 写命令专用：拿一个可写的 zset，key 不存在就创建
ZSetObject* zsetForWrite(CommandContext& ctx, RespWriter& out, const std::string& key) {
    Object* obj = ctx.store.get(key);
    if (obj == nullptr) {
        auto created = std::make_unique<ZSetObject>();
        ZSetObject* raw = created.get();
        ctx.store.set(key, std::move(created));
        return raw;
    }
    if (obj->type() != ObjType::kZSet) {
        out.error(kWrongType);
        return nullptr;
    }
    return static_cast<ZSetObject*>(obj);
}

}  // namespace

void cmdZadd(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    // argc 必须是偶数：命令 + key + (score, member) 若干对。
    // 注意这里要回 syntax error 而不是 wrong number of arguments ——
    // 实测真 Redis 就是 syntax error（arity -4 已经放行了，只是最后一对不完整）。
    if (cmd.args.size() % 2 != 0) {
        out.error("ERR syntax error");
        return;
    }

    // 先把所有 score 解析完再动手：只要有一个非法，整个命令都不生效。
    // 如果边解析边写，非法分数会让前半截命令生效 —— 这不是原子语义。
    std::vector<std::pair<double, std::string>> parsed;
    parsed.reserve((cmd.args.size() - 2) / 2);
    for (std::size_t i = 2; i + 1 < cmd.args.size(); i += 2) {
        double score = 0.0;
        if (!parseDouble(cmd.args[i], &score)) {
            out.error("ERR value is not a valid float");
            return;
        }
        parsed.emplace_back(score, cmd.args[i + 1]);
    }

    ZSetObject* z = zsetForWrite(ctx, out, cmd.args[1]);
    if (z == nullptr) return;

    int64_t added = 0;
    for (const auto& p : parsed) {
        if (z->add(p.first, p.second)) ++added;
    }
    out.integer(added);
}

void cmdZcard(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    // ZCARD 不存在的 key 回 0，不是 nil
    Object* obj = ctx.store.get(cmd.args[1]);
    if (obj == nullptr) {
        out.integer(0);
        return;
    }
    if (obj->type() != ObjType::kZSet) {
        out.error(kWrongType);
        return;
    }
    out.integer(static_cast<int64_t>(static_cast<ZSetObject*>(obj)->size()));
}

void cmdZscore(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    Object* obj = lookupObject(ctx.store, out, cmd.args[1], ObjType::kZSet);
    if (obj == nullptr) return;   // nil / WRONGTYPE

    double score = 0.0;
    if (!static_cast<const ZSetObject*>(obj)->score(cmd.args[2], &score)) {
        out.nullBulk();
        return;
    }
    out.bulk(formatScore(score));
}

namespace {

// ZRANGE / ZREVRANGE 共用一套逻辑，差别只有 reverse 一处
void zrangeGeneric(CommandContext& ctx, const Command& cmd, RespWriter& out, bool reverse) {
    int64_t start = 0;
    int64_t stop = 0;
    if (!parseInt64(cmd.args[2], &start) || !parseInt64(cmd.args[3], &stop)) {
        out.error("ERR value is not an integer or out of range");
        return;
    }

    bool withScores = false;
    if (cmd.args.size() == 5) {
        if (!equalsIgnoreCase(cmd.args[4], "withscores")) {
            out.error("ERR syntax error");
            return;
        }
        withScores = true;
    } else if (cmd.args.size() > 5) {
        out.error("ERR syntax error");
        return;
    }

    Object* obj = ctx.store.get(cmd.args[1]);
    if (obj == nullptr) {
        out.array(0);              // zset 不存在 -> 空数组（不是 nil）
        return;
    }
    if (obj->type() != ObjType::kZSet) {
        out.error(kWrongType);
        return;
    }

    const auto items = static_cast<const ZSetObject*>(obj)->rangeByRank(start, stop, reverse);
    if (withScores) {
        // WITHSCORES 是"成员、分数、成员、分数…"的扁平数组，不是一个二维结构
        out.array(items.size() * 2);
        for (const auto& item : items) {
            out.bulk(item.member);
            out.bulk(formatScore(item.score));
        }
    } else {
        out.array(items.size());
        for (const auto& item : items) out.bulk(item.member);
    }
}

}  // namespace

namespace {

// ZRANK / ZREVRANK 共用：升序排名算出来，降序就用 len-1-rank
void zrankGeneric(CommandContext& ctx, const Command& cmd, RespWriter& out, bool reverse) {
    Object* obj = lookupObject(ctx.store, out, cmd.args[1], ObjType::kZSet);
    if (obj == nullptr) return;   // key 不存在 -> nil；类型不对 -> WRONGTYPE

    const auto* z = static_cast<const ZSetObject*>(obj);
    std::size_t rank = 0;
    if (!z->rank(cmd.args[2], &rank)) {
        out.nullBulk();           // 成员不存在 -> nil
        return;
    }

    // 降序排名 = 升序排名关于中心对称
    if (reverse) rank = z->size() - 1 - rank;
    out.integer(static_cast<int64_t>(rank));
}

}  // namespace

void cmdZrange(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    zrangeGeneric(ctx, cmd, out, false);
}

void cmdZrevrange(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    zrangeGeneric(ctx, cmd, out, true);
}


void cmdZrank(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    zrankGeneric(ctx, cmd, out, false);
}

void cmdZrevrank(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    zrankGeneric(ctx, cmd, out, true);
}

}  // namespace mini_redis
