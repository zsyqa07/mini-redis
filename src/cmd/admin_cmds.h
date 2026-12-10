#pragma once

#include "cmd/command.h"

namespace mini_redis {

void cmdBgrewriteaof(CommandContext& ctx, const Command& cmd, RespWriter& out);

}  // namespace mini_redis
