#pragma once

#include "cmd/command.h"

#include <string>
#include <vector>

namespace mini_redis {

// 查表 → 校验参数个数 → 调 handler；未知命令和参数个数不对都在这里回错误。
// 放在这一层而不是 main 里，是为了单测能直接驱动命令、不用起 socket。
void executeCommand(CommandContext& ctx, const Command& cmd, RespWriter& out);

// 这条命令是不是"会改数据"的写命令（要不要进 AOF）。
// 名字不认识时返回 false。
bool isWriteCommand(const std::string& name);


// 执行命令，并判断这次执行要不要写 AOF。
// 返回应该落盘的命令（指针有效到本次调用结束）；返回 nullptr = 不用落盘。
// 规则收在这一层，main 和测试都用它，避免"两处各写一遍判断、慢慢就不一致了"。
const std::vector<std::string>* executeAndGetPropagation(
    CommandContext& ctx, const Command& cmd, RespWriter& out);

}  // namespace mini_redis
