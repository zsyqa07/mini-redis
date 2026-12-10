# 键过期

> 一句话：惰性删除保证正确性，定期删除保证内存，两半缺一不可。

## 1. 为什么两种策略都要

| 只做惰性删除 | 只做定期删除 |
|---|---|
| 正确性没问题（读到就删） | 内存不会泄漏 |
| **冷 key 永远不释放** | **CPU 花在可能没人访问的数据上** |

所以两边都做：读路径顺手清理（几乎零额外成本），后台定时器兜住冷数据。

## 2. 数据结构：为什么 TTL 单独一个字典

```cpp
std::unordered_map<std::string, std::unique_ptr<Object>> dict_;      // 数据
std::unordered_map<std::string, int64_t>                 expires_;   // key → 到期时间(ms)
```

把 `expireAt` 塞进每个 value 也能实现，但定期删除就退化了：
要"抽 20 个带 TTL 的 key"，只能**全表扫描**，O(总 key 数)。
`expires_` 通常远小于总 key 数，扫它的代价低得多。Redis 同样是 `dict` + `expires` 两个字典。

## 3. 惰性删除：读路径顺手清

`get / exists / del / ttlMs / setExpire` 入口都先调 `expireIfNeeded`：

```cpp
Object* Store::get(const std::string& key) {
    const int64_t now = clock_();
    auto it = dict_.find(key);
    if (it == dict_.end()) return nullptr;
    if (expireIfNeeded(key, now)) return nullptr;   // 过期 → 删掉并当作不存在
    return it->second.get();
}
```

由此得到几个"看起来像特例、其实是同一条规则"的行为：

- `DEL` 一个已经过期的 key 返回 `0`（它本来就不存在了）；
- `TTL` 对过期 key 返回 `-2`，而不是 `0` 或负数；
- `SET` 之后 TTL 被清空（`Store::set` 里 `expires_.erase(key)`），和 Redis 一致。

## 4. 定期删除：抽 20 个、过期率超 25% 就续抽

`EventLoop` 每 100ms 触发一次（Redis 的 `hz=10` 也是 100ms）：

```cpp
for (int round = 0; round < kMaxRoundsPerTick; ++round) {   // 单 tick 最多 16 轮
    const size_t deleted = store_.activeExpireCycle(20, &examined);
    if (examined == 0) break;               // 没有带 TTL 的 key
    if (deleted * 4 <= examined) break;     // 过期比例 <= 25%，这轮收工
}
```

**单 tick 轮数上限是必须的**：单线程下任何无界循环都会变成全局停顿。
16 轮 × 20 个 = 最多 320 个 key/tick，宁可下一个 100ms 再继续。

## 5. 抽样起点必须随机

最初的实现用"游标每轮 +1"：从上一个起点往后挪一个桶继续扫。

**实测**：1000 个带 TTL 的 key，要 **109 秒** 才能把每个 key 轮一遍。
原因是每轮要扫约 `20 × 桶数 / N` 个桶才凑够 20 个样本，窗口宽度远大于 1，
起点只挪 1 的话，每轮看到的几乎是同一批 key。

改成两层修正：

```cpp
const size_t start    = static_cast<size_t>(rng_()) % bucketCount;  // 随机起点
const size_t maxSteps = std::min(bucketCount, maxSample * 10);       // 步数上限
```

- 随机起点：每个 key 被抽到的概率均匀，不依赖"轮转赶上来"。
- `maxSteps`：TTL key 很少时凑不满样本，不加限制就会扫完整张表（等于每轮做一次
  全表扫描）。Redis 的 `dictGetSomeKeys` 同样用 `count * 10` 作步数上限。

随机源种子可注入，所以测试里可以**确定地**断言清理结果。

## 6. 用墙钟而不是单调钟

过期时间是**绝对 Unix 毫秒**：AOF 里存的是 `PEXPIREAT <ms>`，重启后必须对得上，
单调钟做不到这一点。代价是**修改系统时间会影响 TTL**（把表调快，key 提前过期）——
Redis 也有同样的行为。

时钟做成可注入的 `std::function`，测试里换掉就能精确控制"什么时候过期"，不用 `sleep`：

```cpp
Store s([&clk] { return clk.now; });   // 测试里的假时钟
```

## 7. 一个容易误解的地方

`Store::size()`（以及 `DBSIZE`）统计的是**字典条目数**，里面可能还躺着
"逻辑上已过期、但还没被惰性/定期删除碰到"的 key。真 Redis 的 `DBSIZE` 也是这样。

所以验证定期删除是否生效，不能靠 `GET`（那可能是惰性删除干的），
要靠 `DBSIZE` 在**不访问任何 key** 的情况下自己下降：

```
设置 100 个 1 秒 TTL 的 key 后 DBSIZE = 101
等 2.5 秒（期间不碰任何 key）后 DBSIZE = 1
```

这条断言在 `scripts/smoke.sh` 里，是"定期删除真的在跑"的证据。

## 8. 边界与测试

| 场景 | 期望 |
|---|---|
| `EXPIRE k 0` / 负数 | 立即删除，返回 1 |
| `EXPIRE k <非整数>` | `-ERR value is not an integer or out of range`，不改状态 |
| `EXPIRE k 99999999999999999` | `-ERR invalid expire time`（防溢出成负数） |
| `TTL` 取整 | 四舍五入 `(ttlMs + 500) / 1000`，不是截断 |
| 过期时刻 == 当前时间 | 视为已过期（`<=`） |
| `SET` 覆盖 | 清掉旧 TTL |

`tests/unit/test_expire.cpp` 20 组、`tests/unit/test_store.cpp` 11 组覆盖这些边界。

## 相关代码

| 文件 | 内容 |
|---|---|
| `src/store/store.h/.cpp` | `dict_` + `expires_`、惰性删除、`activeExpireCycle` |
| `src/main/main.cpp` | 100ms 定时器 + 25%/16 轮策略 |
| `src/cmd/expire_cmds.cpp` | `EXPIRE/TTL/PERSIST/PEXPIREAT` |
| `tests/unit/test_store.cpp` | 惰性/定期删除的确定性测试（假时钟） |
| `tests/unit/test_expire.cpp` | 命令层边界 |
