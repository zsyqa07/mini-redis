#include "cmd/admin_cmds.h"

#include <string>

namespace mini_redis {

void cmdBgrewriteaof(CommandContext& ctx, const Command& /*cmd*/, RespWriter& out) {
    if (!ctx.rewriteAofHook) {
        out.error("ERR BGREWRITEAOF is not available in this context");
        return;
    }

    // 注意：这里是"同步重写"（重写期间会阻塞事件循环），
    // 但回复文案仍按 Redis 的来 —— 客户端按这个字符串判断命令是否被接受。
    const std::string err = ctx.rewriteAofHook();
    if (!err.empty()) {
        out.error(err);
        return;
    }
    out.simple("Background append only file rewriting started");
}

}  // namespace mini_redis
