# mini-redis

[![CI](https://github.com/zsyqa07/mini-redis/actions/workflows/ci.yml/badge.svg)](https://github.com/zsyqa07/mini-redis/actions/workflows/ci.yml)

用 C++17 实现的 Redis 子集：官方 `redis-cli` 可以直接连上来跑 `SET`/`ZADD`/`ZRANGE`，
支持 string / hash / list / zset 四种类型、键过期、AOF 持久化（追加 + 重放 + 重写）。

网络层复用了自研游戏服务器的 epoll Reactor；这个项目的重点在
**RESP 协议解析、跳表、过期策略和 AOF**，不在网络。

## 特性

- **26 条命令**，覆盖 4 种数据类型（见下方命令表）
- **RESP2 增量解析**：正确处理半包、多包、二进制安全输入；非法输入回 `-ERR` 并断开
- **zset 基于跳表**：`(score, member)` 有序、每层带 span，排名与区间查询 O(log n)
- **过期**：惰性删除 + 每 100ms 定期抽样删除（过期率 >25% 续抽，单轮有上限）
- **AOF**：追加写（`everysec` fsync）、启动重放、`BGREWRITEAOF` 重写；`kill -9` 后重启数据不丢
- **单线程**：所有命令在 EventLoop 线程串行执行

## 快速开始

```bash
cmake -B build -S . && cmake --build build -j
./build/mini_redis 6380                       # AOF 默认写 ./appendonly.aof

# 另一个终端
redis-cli -p 6380 set name 张三
redis-cli -p 6380 get name
redis-cli -p 6380 zadd board 100 张三 250 李四
redis-cli -p 6380 zrevrange board 0 -1 withscores
redis-cli -p 6380 ttl board
```

## 命令表

| 类型 | 命令 |
|---|---|
| 连接 | `PING` `ECHO` |
| string | `SET` `GET` `DEL` `EXISTS` `DBSIZE` |
| 过期 | `EXPIRE` `PEXPIREAT` `TTL` `PERSIST` |
| hash | `HSET` `HGET` `HDEL` |
| list | `LPUSH` `RPUSH` `LRANGE` `LLEN` |
| zset | `ZADD` `ZSCORE` `ZCARD` `ZRANGE` `ZREVRANGE` `ZRANK` `ZREVRANK` |
| 运维 | `BGREWRITEAOF` |

## 架构

```
redis-cli ──TCP──▶ EventLoop(epoll) ──▶ TcpConnection(字节流)
                                          │
                                          ▼
                                    RespParser(增量状态机)
                                          │ 一条命令
                                          ▼
                    CommandTable ──────▶ handler(string / hash / list / zset / admin)
                                          │
                    ┌─────────────────────┼─────────────────────┐
                    ▼                     ▼                     ▼
              Store(dict+expires)     RespWriter             Aof(append)
                    │                                           ▲
                    └── Object ── String/Hash/List/ZSetObject ───┘
                                        │
                                   SkipList(ds/)
```

## 测试

| 层次 | 内容 | 命令 |
|---|---|---|
| 单元测试（10 组） | 解析器 12 组用例、跳表 5000 步 oracle 对比、过期边界、AOF 重放/重写 | `cd build && ctest` |
| 冒烟测试（21 项） | main 层接线：定期删除生效、AOF 落盘条件、`kill -9` 重启、重写后重开 fd | `bash scripts/smoke.sh` |
| 差分测试（111 条） | 同一串命令打给 mini-redis 和 Valkey，**逐字节**比对回复 | `python3 scripts/diff_test.py` |
| 压测 | 无流水线 / 单连接 / 流水线三组场景 | `BIN=./build-rel/mini_redis bash scripts/bench.sh` |

差分结果：**111 条严格比对全部一致**，5 条已知差异记录在
[docs/known-differences.md](docs/known-differences.md)。

## 设计文档

| 文档 | 一句话 |
|---|---|
| [RESP 协议解析](docs/design/resp-protocol.md) | 增量状态机、半包、上限、二进制安全 |
| [跳表与 zset](docs/design/skiplist.md) | `(score, member)` 有序、span 排名、oracle 测试 |
| [键过期](docs/design/expiration.md) | 惰性 + 定期删除、25% 规则、抽样为什么必须随机 |
| [AOF 持久化](docs/design/aof.md) | 追加/重放/重写，以及三个踩过的坑 |
| [单线程模型](docs/design/single-thread.md) | 为什么快、代价是什么、怎么量化 |

## 性能

单机 Ryzen 7 7735H，两边均开启 AOF，Release 构建（详见 [docs/benchmark.md](docs/benchmark.md)）：

| 场景 | mini vs Valkey |
|---|---|
| 单连接（一来一回） | **快 11%~14%** |
| 50 并发无流水线 | 慢 2%~7% |
| 16 层流水线 | 慢 6.9~7.5 倍 |

流水线的差距来自架构取舍：每条命令单独 `write()`（未攒批），且解析器每命令
`compact()` 一次、流水线下退化为 O(n²)。这是**已知限制**，不是未发现的 bug。

![benchmark](docs/benchmark.png)

## 与 Redis 的差异

见 [docs/known-differences.md](docs/known-differences.md)。主要有：

- 不支持 `SET` 的 `EX/PX/NX/XX` 选项（多余参数报 arity 错，真 Redis 报 syntax error）
- 不支持 inline 命令（telnet 风格）
- 未知命令的错误文案简化
- 极端量级的小数分数格式化与 Redis 的 fpconv 有差异

后续优化计划（输出攒批、解析器延迟 compact 等）见 [docs/roadmap.md](docs/roadmap.md)。

## 目录结构

```
src/net/          从 rt-server 复用的 epoll Reactor（已重命名命名空间）
src/resp/         RESP 增量解析器 + 回复编码器
src/ds/           跳表
src/store/        Object 类型、Store（dict + expires）、分数格式化
src/cmd/          命令表、分发、各类型 handler
src/persistence/  AOF 追加写、重放、重写
src/main/         组装：EventLoop + Acceptor + Store + Aof
tests/unit/       单元测试
scripts/          smoke.sh / diff_test.py / bench.sh
docs/             设计文档（design/）、压测结果、已知差异、后续优化
```

## License

[MIT](LICENSE)
