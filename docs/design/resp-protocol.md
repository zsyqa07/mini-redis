# RESP 协议解析

> 一句话：RESP 没有长度前缀，命令边界只能由解析器自己判断，所以必须是增量的状态机。

## 1. 协议长什么样

RESP2 只有五种类型，靠首字节区分：

| 首字节 | 类型 | 例子 |
|---|---|---|
| `+` | 简单字符串 | `+OK\r\n` |
| `-` | 错误 | `-ERR unknown command 'foo'\r\n` |
| `:` | 整数 | `:42\r\n` |
| `$` | 批量字符串 | `$5\r\nhello\r\n`（`$-1` 表示 null） |
| `*` | 数组 | `*2\r\n...`（`*-1` 表示 null） |

客户端请求固定是"数组 + 批量字符串"，没有其他形式：

```
*2\r\n$3\r\nGET\r\n$3\r\nkey\r\n
```

## 2. 为什么不能"读到数据就按 `\r\n` 切"

因为 TCP 是字节流。下面这个 PING 分三次到达：

```
第 1 次：*1\r\n$4\r\nPI
第 2 次：NG\r
第 3 次：\n
```

"一次性读完再切分"在这里直接失败；更麻烦的是**批量字符串里允许出现 `\r\n`**
（`ECHO "a\r\nb"` 是合法请求），所以按分隔符切分连语义都不对。

对照实验：第一版服务器（还没有解析器）收到这三次字节回了**三个** `+PONG`；
接上 `RespParser` 之后只回**一个**。同源的半包测试现在在 `scripts/smoke.sh` 里。

## 3. 状态机

五个状态，对应 RESP 数组的两层结构（数组长度 + 每个 bulk 的长度 + 正文）：

| 状态 | 期待读到 | 读完后 |
|---|---|---|
| `kExpectMultiBulk` | `*` | → `kMultiBulkLen` |
| `kMultiBulkLen` | `*` 后面的十进制数 + `\r\n` | 记录 `argc_` → `kExpectBulk` |
| `kExpectBulk` | `$` | → `kBulkLen` |
| `kBulkLen` | `$` 后面的十进制数 + `\r\n` | 记录 `bulkLen_` → `kBulkBody` |
| `kBulkBody` | `bulkLen_` 字节正文 + `\r\n` | 存进 `args_`；没凑满参数回 `kExpectBulk`，凑满则整条命令完成 |

对外只有三种结果：

```cpp
enum class ParseStatus {
    kOk,          // 取出一条完整命令
    kIncomplete,  // 数据不够，等下一批字节
    kError,       // 协议错误：回 -ERR 并断开
};
```

用返回值而不是异常：协议错误是**正常的控制流**（恶意输入、客户端 bug），
用异常处理会让调用点看不出"这里会导致断开"。

## 4. 游标策略：不前进、重扫 token

最容易写错的是**数字被切断**。`$12\r\n` 可能分两次到：先 `"$1"`，再 `"2\r\n"`。

两种写法：

1. 记住"已经读到了数字 1"，下次接着拼；
2. **游标不动**，下次从头重扫这段数字。

这里选 2。原因：token 最长也就几十字节，重扫的代价可以忽略；而写法 1 要为每个
数字字段维护"读到第几位 + 已有的值"，状态数量翻倍，bug 也翻倍。

```cpp
// 数据不够时返回 kNeedMore，且游标不动 —— 下次重新扫这段数字
IntStatus parseInt(const std::string& buf, size_t start, int64_t* out, size_t* consumed);
```

配套的 `compact()` 只丢弃 `[0, pos_)`。`pos_` 永远指向"当前正在读的 token 起点"，
所以它前面的字节一定已经彻底消化完，可以安全扔掉。这样长连接跑几百万条命令，
缓冲也不会增长——测试里连续 2000 条 PING 后 `buffered() == 0`。

## 5. 三道防线

RESP 的长度是客户端自己声明的，必须设上限：

| 上限 | 值 | 防什么 | 对应 Redis 的配置 |
|---|---|---|---|
| `kMaxBulkLen` | 64MB | `$999999999` 一个假长度直接 OOM | `proto-max-bulk-len`（512MB） |
| `kMaxMultiBulk` | 1M | `*100000000` 分配一亿个 string | multibulk 上限 |
| `kMaxQueryBuf` | 128MB | 慢慢喂字节把缓冲撑爆 | `client-query-buffer-limit`（1GB） |

## 6. 二进制安全

批量字符串按**长度**构造，不依赖结尾的 `\0`：

```cpp
args_.emplace_back(buf_.data() + pos_, n);   // n 来自协议里的长度
```

所以值里带 `\0`、`\r\n`、任意字节都没问题。测试用 `"a\0b"`、`"\r\n\0ab"` 覆盖。

## 7. 回复编码

`RespWriter` 把回复写进内部 `std::string`，支持链式调用：

```cpp
out.array(2).bulk("a").bulk("b");    // *2\r\n$1\r\na\r\n$1\r\nb\r\n
```

`error()` 只负责加 `-` 和 `\r\n`，**`ERR ` 前缀由调用方给**。因为错误不一定以
`ERR` 开头：`WRONGTYPE` 是另一种合法错误类型，编码器不该猜语义。

## 8. 不做的事

- **不支持 inline 命令**（telnet 风格的 `PING\r\n`），收到回协议错误并断开。
  `redis-cli`、`redis-py` 都发标准 RESP 数组，不受影响。见
  [known-differences](../known-differences.md)。
- **不支持 RESP3**：客户端发 `HELLO 3` 会得到 `unknown command`。

## 9. 测试

`tests/unit/test_resp_parser.cpp` 共 12 组，重点是：

- **逐字节喂**：33 字节的命令拆成 33 次 `feed`，最后一个字节之前必须一直是
  `kIncomplete`，最后一个字节才 `kOk`。
- **任意位置切成两半**：把 33 字节命令的**全部 32 个切点**都试一遍。
  手写用例很难覆盖到"`$1` 和 `2\r\n` 被切开"这种边界，循环一次全包。
- **一个包里两条命令**：`feed` 一次，`parse` 两次。
- **协议错误**：非 `*` 开头、`*0`、`*-1`、`$abc`、正文后不是 CRLF、
  参数个数/单个 bulk 超限，共 11 个反例。
- **大参数**：1MB 的 bulk。

## 相关代码

| 文件 | 内容 |
|---|---|
| `src/resp/parser.h/.cpp` | 增量解析状态机 |
| `src/resp/writer.h/.cpp` | 回复编码 |
| `tests/unit/test_resp_parser.cpp` | 12 组解析测试 |
| `tests/unit/test_resp_writer.cpp` | 9 组编码测试（含 writer→parser 回环） |
