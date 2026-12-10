#pragma once

#include <cstdint>
#include <string>

#include "store/store.h"

namespace mini_redis {

struct AofRewriteResult {
    bool ok = false;
    uint64_t commands = 0;   // 重写后文件里有多少条命令
    uint64_t bytes = 0;      // 重写后文件有多大
};

// 把当前数据集重写成"最小命令集"，原子替换掉原 AOF。
//
// 为什么需要它：AOF 只追加，同一个 key 改一万次就有了一万条记录。
// 重写就是遍历当前数据集，每个 key 只生成一条能还原它的命令。
//
// 实现要点：
//   1. 先写临时文件（path + ".rewrite.tmp"），写完 fsync，再 rename 覆盖 ——
//      rename 在同一文件系统上是原子的，中途崩溃也不会留下半个 AOF。
//   2. 用 RPUSH 而不是 LPUSH 重建 list，否则顺序会反。
//   3. 有 TTL 的 key 补一条 PEXPIREAT（绝对时间），否则重启后 TTL 丢失。
//   4. 逻辑上已过期的 key 不写进去。
//
// 注意：这是同步重写，重写期间会阻塞事件循环。Redis 用 fork 子进程来做，
AofRewriteResult rewriteAof(const std::string& path, Store& store);

}  // namespace mini_redis
