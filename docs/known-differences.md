# 与 Redis 的已知差异

本项目与 Valkey 9.2.1 做过逐字节差分对比（`scripts/diff_test.py`，111 条命令）。
下面 5 处是**有意保留**的差异；其余命令的回复与参考实现完全一致。

## 1. `SET` 的选项未实现

| 命令 | mini-redis | Valkey |
|---|---|---|
| `SET k v EX 10` | `-ERR wrong number of arguments for 'set'` | `+OK` |
| `TTL k`（接上一条） | `:-1` | `:10` |
| `SET k v EX abc` | `-ERR wrong number of arguments for 'set'` | `-ERR value is not an integer or out of range` |
| `SET k v extra` | `-ERR wrong number of arguments for 'set'` | `-ERR syntax error` |

原因：`EX/PX/NX/XX/KEEPTTL` 属于后续范围，`SET` 的 arity 固定为 3。
这里选择"显式失败"：多余参数直接报错，而不是静默忽略——静默忽略会让调用方
以为设置了过期，实际没有。

## 2. 不支持 inline 命令

`+PING\r\n`（telnet 风格）会得到协议错误并断开连接。`redis-cli`、`redis-py`
等客户端都发标准 RESP 数组，不受影响。

## 3. 未知命令的错误文案简化

| | 回复 |
|---|---|
| mini-redis | `-ERR unknown command 'FOOBAR'` |
| Valkey | `-ERR unknown command 'FOOBAR', with args beginning with: ` |

## 4. 极端量级的分数格式化

`ZSCORE` / `ZRANGE ... WITHSCORES` 需要把 double 转成字符串。本项目按量级分区：
`|v| < 2^62` 用定点、其余用科学计数法（指数不带前导零）。Valkey 使用 fpconv（Grisu），
对"指数 ≤ -6 且有效数字很多"的值会选择科学计数法：

| 值 | mini-redis | Valkey |
|---|---|---|
| `1.2345678901234567e-6` | `0.0000012345678901234567` | `1.2345678901234567e-6` |

正常业务分数（整数、1~2 位小数、排行榜量级）完全一致。

## 5. 命令集合更小

只实现 26 条命令。主从复制、哨兵、集群、事务、Pipeline、RDB、LRU 淘汰、
多 DB 均不支持——这些是范围外的设计选择，不是缺口。
