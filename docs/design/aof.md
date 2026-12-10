# AOF 持久化

> 一句话：追加写 + 重放 + 重写。三个坑——`EXPIRE` 要落绝对时间、`rename` 后要重开 fd、
> 尾部半条命令要截断。

## 1. 为什么直接用 RESP 存

一条命令在 AOF 里的样子，就是客户端发过来的样子：

```
SET k v   ->   *3\r\n$3\r\nSET\r\n$1\r\nk\r\n$1\r\nv\r\n
```

好处是重放时可以直接复用 `RespParser`，不需要第二套序列化格式，也不会出现
"在线解析"和"恢复解析"两套代码慢慢长偏。

## 2. 哪些命令要落盘

命令表里每条命令带一个 `write` 标志（对应 Redis 的 `CMD_WRITE`），
落盘条件是三个同时成立：

```cpp
if (cmd.args.empty() || !isWriteCommand(cmd.args[0])) return nullptr;
if (isErrorReply(out) || ctx.suppressPropagation)     return nullptr;
```

1. **是写命令**——`GET`、`TTL`、`DBSIZE` 不记；
2. **没有回错误**——`HSET` 一个 string key 报 `WRONGTYPE`，记进去重放时还会再错一次；
3. **确实改了数据**——`DEL nokey` 返回 0、`HDEL` 缺 key，都是噪音。

判断"有没有回错误"用的是"RESP 错误回复一定以 `-` 开头"，便宜且可靠。

规则集中在 `executeAndGetPropagation()` 里，`main` 和测试共用同一份判断，
避免两处各写一遍慢慢不一致。

## 3. 坑一：`EXPIRE` 必须落成绝对时间

如果 AOF 里存的是 `EXPIRE k 10`：

```
周一 10:00   EXPIRE k 10      -> AOF 里是 "EXPIRE k 10"
周二 10:00   重启重放          -> k 又活了 10 秒        <- TTL 语义全错
```

所以写命令的 handler 可以指定"AOF 里落成什么"：

```cpp
// 正常情况：落绝对毫秒时间
ctx.propagateAs = {"PEXPIREAT", key, std::to_string(expireAt)};
// 过期时间落在过去（EXPIRE k 0）：直接落 DEL，更直观
ctx.propagateAs = {"DEL", key};
```

`PEXPIREAT` 因此成为一条正式命令（Redis 也有），它存在的主要理由就是给 AOF 用。

## 4. fsync 策略

| 策略 | 做法 | 最多丢 |
|---|---|---|
| `always` | 每条 `append` 后立刻 `fdatasync` | 0 |
| `everysec` | 每秒 `fdatasync` 一次（`runRepeating(1000)`） | 1 秒 |
| `no` | 交给内核 | 几秒 |

默认 `everysec`：这是"性能 vs 安全"的折中，也是 Redis 的默认值。
用 `fdatasync` 而不是 `fsync`——AOF 不需要 inode 元数据（mtime 之类）。

文件用 `O_APPEND` 打开，重启后新命令只会往后接，不会覆盖历史。

## 5. 重放：和在线执行共用一套逻辑

```cpp
mini_redis::loadAof(path, [this](const std::vector<std::string>& args) {
    Command cmd; cmd.args = args;
    RespWriter sink;                      // 重放期间的回复没人要
    CommandContext ctx{store_};
    mini_redis::executeCommand(ctx, cmd, sink);   // 同一个入口
});
```

重放**不写 AOF** 是结构保证，不是开关：写 AOF 的动作在 `dispatch()`（网络入口）里，
重放直接调 `executeCommand`，天然绕开。

读 AOF 用 64KB 分块喂给解析器，一次读到的可能是 0 条、1 条或 N 条完整命令；
文件不存在（首次启动）不算错误。

## 6. 坑二：尾部半条命令怎么截断

宕机时最后一条命令可能只写了一半（比如 `*3\r\n$3\r\nSE`）。处理方式：

1. 能解析出的命令全部执行；
2. 尾部剩余的字节**不算错误**，把文件截断到最后一个完整命令的末尾；
3. 中间出现非法字节才视为损坏，拒绝启动（带着半截数据跑起来比起不来更危险）。

**这里有个坑**：截断位置不能用"读到的总字节数 − 解析器缓冲剩余字节数"来算。
因为半条命令的**头部**（`*3\r\n$3\r\n`）已经被解析器消费掉了，`buffered()` 里只剩
正文那几个字节，直接相减会把截断点算大，留下半条残渣，下次启动直接判损坏。

正确做法：累计"已完成命令的字节数之和"。每条命令占多少字节，用同一个 `RespWriter`
编一遍得到，不用手写"数字有几位"这种易错逻辑。

## 7. 重写：用当前数据集重新生成历史

`BGREWRITEAOF` 遍历数据集，每个 key 只生成一条能还原它的命令：

| 类型 | 命令 |
|---|---|
| string | `SET key value` |
| hash | `HSET key f1 v1 f2 v2 ...`（每 64 个元素一条） |
| list | `RPUSH key e1 e2 ...`（**必须 RPUSH**，LPUSH 会把顺序倒过来） |
| zset | `ZADD key score1 m1 ...`（升序，每 64 个元素一条） |
| 有 TTL | 追加一条 `PEXPIREAT key <绝对毫秒>`，**必须在数据命令之后**（否则 SET 会清掉 TTL） |

分块是为了避免"一个 10 万元素的 list 变成一条巨大命令"，重放时一次性占满内存。
Redis 的 `AOF_REWRITE_ITEMS_PER_CMD` 也是 64。

写临时文件 → `fdatasync` → `rename` 覆盖原文件。`rename` 在同一文件系统上是原子的：
要么是旧 AOF，要么是完整的新 AOF，不会出现"写了一半"。

## 8. 坑三：`rename` 之后必须重开 fd

`rename` 替换的是**目录项**，进程手里的 fd 仍然指向**已被 unlink 的旧 inode**。
不重新打开的话：

```
重写 -> rename -> 继续用旧 fd 写 -> 全写进"已删除"的文件 -> 重启后这些数据消失
```

而且**不会报任何错**。所以重写完成后必须：

```cpp
const auto r = rewriteAof(aofPath_, store_);
if (!r.ok) return "ERR AOF rewrite failed";
if (!aof_.reopen()) return "ERR cannot reopen AOF after rewrite";   // 关键
```

这个 bug 单元测试抓不到，是靠 e2e 里"重写后再写一条 → `kill -9` → 重启还能读到"
这条断言发现的。它现在在 `scripts/smoke.sh` 的第 5 节里。

## 9. 实测

| 场景 | 结果 |
|---|---|
| 100 次覆盖写 + 三种类型 | AOF 103 条 / 3054 字节 → 重写后 4 条 / 193 字节 |
| `kill -9` 后重启 | 启动重放 5 条，四种类型数据全在，过期 key 不复活 |
| 人为追加半条命令 | 启动时截断 282 → 272 字节，数据不丢 |
| everysec 的代价 | AOF 写真实文件 vs `/dev/null`：SET 吞吐约差 8% |

## 10. 已知限制

- **重写是同步的**：重写期间阻塞事件循环。Redis fork 子进程做，这里没有那个复杂度。
- **没有自动重写**：只在显式 `BGREWRITEAOF` 时压缩（Redis 会按增长比例自动触发）。
- **没有 RDB 混合格式**（`aof-use-rdb-preamble`）。
- **写失败只打日志**：磁盘满时不会停止接受写命令（Redis 会以 `MISCONF` 拒绝写入）。

都记在 [roadmap](../roadmap.md) 里。

## 相关代码

| 文件 | 内容 |
|---|---|
| `src/persistence/aof.h/.cpp` | 追加写、fsync 策略、加载与截断 |
| `src/persistence/aof_rewrite.h/.cpp` | 重写 |
| `src/cmd/table.cpp` | `executeAndGetPropagation()`（落盘规则） |
| `src/cmd/expire_cmds.cpp` | `EXPIRE` → `PEXPIREAT` 的改写 |
| `src/main/main.cpp` | 启动重放、everysec 定时器、重写后重开 fd |
| `tests/unit/test_aof.cpp` | 23 组：编码、加载、截断、重放一致性、重写 |
| `scripts/smoke.sh` 第 2/4/5 节 | 落盘条件、`kill -9` 重放、重写后重开 fd |
