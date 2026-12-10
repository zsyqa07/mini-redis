#pragma once

#include "cmd/command.h"

namespace mini_redis {

void cmdExpire(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdTtl(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdPersist(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdDbsize(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdPexpireat(CommandContext& ctx, const Command& cmd, RespWriter& out);

}  // namespace mini_redis
