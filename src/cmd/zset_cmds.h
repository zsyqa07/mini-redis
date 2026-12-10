#pragma once

#include "cmd/command.h"

namespace mini_redis {
 
void cmdZadd(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdZcard(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdZscore(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdZrank(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdZrevrank(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdZrange(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdZrevrange(CommandContext& ctx, const Command& cmd, RespWriter& out);

}  // namespace mini_redis
