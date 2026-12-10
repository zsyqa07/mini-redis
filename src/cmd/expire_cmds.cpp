#include "cmd/expire_cmds.h"

#include <cstdint>

namespace mini_redis {

void cmdExpire(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    int64_t seconds = 0;
    if (!parseInt64(cmd.args[2], &seconds)) {
        out.error("ERR value is not an integer or out of range");
        return;
    }

    // 溢出保护：seconds * 1000 不能把 int64 撑爆（约 3 万年）
    constexpr int64_t kMaxSeconds = 1000000000000LL;
    if (seconds > kMaxSeconds || seconds < -kMaxSeconds) {
        out.error("ERR invalid expire time in 'expire' command");
        return;
    }

    if (!ctx.store.exists(cmd.args[1])) {
        out.integer(0);
        ctx.suppressPropagation = true;   // 没改任何东西，不用写 AOF
        return;
    }

    const int64_t now = ctx.store.nowMs();
    const int64_t expireAt = now + seconds * 1000;

    // Redis 语义：过期时间落在过去 = 立即删除这个 key，并且返回 1。
    // 不这么做的话，key 会以"逻辑过期但还占着内存"的状态躺到下次被碰到。
    if (expireAt <= now) {
        ctx.store.del(cmd.args[1]);
        out.integer(1);
        // AOF 里落 DEL 更直观：重放时这条 key 就是被删掉的
        ctx.propagateAs = {"DEL", cmd.args[1]};
        return;
    }

    ctx.store.setExpire(cmd.args[1], expireAt);
    out.integer(1);
    // 关键：AOF 里不能落 "EXPIRE k 10"。
    // 那个 10 秒是"相对现在"的，重放时已经过了几天，TTL 会从头开始算。
    // 必须落绝对时间（毫秒），重放才能还原到原本的到期时刻。
    ctx.propagateAs = {"PEXPIREAT", cmd.args[1], std::to_string(expireAt)};
}

void cmdTtl(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    const int64_t ttlMs = ctx.store.ttlMs(cmd.args[1]);
    if (ttlMs < 0) {
        out.integer(ttlMs);              // -1 没设过期 / -2 key 不存在
        return;
    }
    // Redis 是四舍五入到秒：(ttl + 500) / 1000
    out.integer((ttlMs + 500) / 1000);
}

void cmdPersist(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    const bool removed = ctx.store.persist(cmd.args[1]);
    out.integer(removed ? 1 : 0);
    if (!removed) ctx.suppressPropagation = true;
}

// PEXPIREAT key <unix 毫秒>：绝对时间版 EXPIRE。
// 它存在的最大理由是给 AOF 用 —— 重放时必须是绝对时间，否则 TTL 会漂。
void cmdPexpireat(CommandContext& ctx, const Command& cmd, RespWriter& out) {
    int64_t expireAtMs = 0;
    if (!parseInt64(cmd.args[2], &expireAtMs)) {
        out.error("ERR value is not an integer or out of range");
        return;
    }

    if (!ctx.store.exists(cmd.args[1])) {
        out.integer(0);
        ctx.suppressPropagation = true;
        return;
    }

    // 时间点在过去 = 立即删除（和 EXPIRE 一致）
    if (expireAtMs <= ctx.store.nowMs()) {
        ctx.store.del(cmd.args[1]);
        out.integer(1);
        return;
    }

    ctx.store.setExpire(cmd.args[1], expireAtMs);
    out.integer(1);
}

void cmdDbsize(CommandContext& ctx, const Command& /*cmd*/, RespWriter& out) {
    out.integer(static_cast<int64_t>(ctx.store.size()));
}

}  // namespace mini_redis
