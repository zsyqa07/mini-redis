#pragma once

#include "cmd/command.h"

namespace mini_redis {

void cmdPing(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdEcho(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdSet(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdGet(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdDel(CommandContext& ctx, const Command& cmd, RespWriter& out);
void cmdExists(CommandContext& ctx, const Command& cmd, RespWriter& out);

}  // namespace mini_redis
