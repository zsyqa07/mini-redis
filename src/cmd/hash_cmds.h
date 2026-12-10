#pragma once

#include "cmd/command.h"

namespace mini_redis {

void cmdHset(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdHget(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdHdel(CommandContext& ctx, const Command& cmd, RespWriter& out);

}  // namespace mini_redis
