#pragma once

#include "cmd/command.h"

namespace mini_redis {

void cmdLpush(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdRpush(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdLlen(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdLrange(CommandContext& ctx, const Command& cmd, RespWriter& out);


}  // namespace mini_redis
