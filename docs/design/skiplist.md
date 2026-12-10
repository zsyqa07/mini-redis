# 跳表与 zset

> 一句话：zset = 跳表（有序 + span）+ 字典（member→score），两个结构各负责一件事。

## 1. 为什么选跳表，不选红黑树

zset 的主要操作是**范围查询**和**排名查询**：

| | 跳表 | 红黑树 |
|---|---|---|
| 实现难度 | 低（数组 + 随机层数） | 高（旋转、颜色、删除修复） |
| 范围查询 | 天然有序，沿底层链表走 | 需要中序遍历 + 回溯 |
| 排名查询 | 每层带 `span`，O(log n) | 需要额外维护子树大小 |
| 并发改造 | 容易做无锁 | 难 |

Redis 选跳表也是这个理由，这里的实现是同一套结构。

## 2. 两个结构怎么分工

```
ZSetObject
├── SkipList zsl_                       按 (score, member) 有序
└── unordered_map<string, double> dict_ member → score
```

| 操作 | 用哪个 | 复杂度 |
|---|---|---|
| `ZSCORE k m` | 字典 | O(1) |
| `ZADD` 判断"新增还是改分" | 字典 | O(1) |
| `ZRANGE` / `ZREVRANGE` | 跳表 | O(log n + k) |
| `ZRANK` / `ZREVRANK` | 字典拿分数 + 跳表算名次 | O(1) + O(log n) |

只有跳表：查分数 O(n)；只有字典：范围查询要先 O(n log n) 排序。

## 3. 排序键是 `(score, member)` 二元组

分数相同时，必须按 member 的**字节序**再排一次。否则 `ZRANGE` 的结果不可复现
（同一份数据两次查询顺序可能不同），差分测试永远飘。

```cpp
bool keyLess(const SkipListNode* n, double score, const std::string& member) {
    if (n->score < score) return true;
    if (n->score > score) return false;
    return n->member < member;      // 同分按字节序
}
```

注意这是**字节序**，不是拼音/笔画：成员是中文时，`李`（`E6 9D 8E`）排在
`赵`（`E8 B5 B5`）前面，和真 Redis 一致。

## 4. `span` 是跳表里最值钱的字段

每个指针旁边存"这一跳跨过了几个节点"。有了它，**排名**不需要从头数：

```cpp
// rank()：沿搜索路径把 span 累加
while (x->links[i].forward != nullptr && keyLessEq(x->links[i].forward, score, member)) {
    traversed += x->links[i].span;
    x = x->links[i].forward;
}
```

`ZRANGE k 50000 50010` 也一样：先按 span 一次跳到第 50000 个节点，再沿底层走 11 步。
没有 span 就只能 O(n) 走 5 万步。

## 5. 插入与删除的 span 数学

插入分三步：从最高层往下记录每层的"插入位置"（`update[]`）和"走过的距离"（`rank[]`），
然后按下面的公式重接指针与跨度：

```cpp
node->links[i].span      = update[i]->links[i].span - (rank[0] - rank[i]);
update[i]->links[i].span = (rank[0] - rank[i]) + 1;

// 新节点没有参与的高层，跨度要 +1（多跨过了一个节点）
for (int i = newLevel; i < level_; ++i) update[i]->links[i].span += 1;
```

删除是对称的：被删节点所在层用 `span += x->span - 1` 合并，其余层 `span -= 1`；
最后如果高层空了，把 `level_` 收缩回去。

这套数学只写一次，但对**每一个元素**都成立——所以下面第 8 节的结构自检非常必要。

## 6. 删除和查排名都要传 `score`

签名是 `erase(score, member)`、`rank(score, member, &out)`，和 Redis 的
`zslDelete(zsl, score, ele)` 一致。因为跳表里**存了 member 但没有反查索引**，
拿着 score 才能走出 O(log n) 的搜索路径；member→score 的字典在上层 `ZSetObject` 里。

`ZADD` 改分数时必须"先删后插"：

```cpp
if (it->second != score) {
    zsl_.erase(it->second, member);   // 顺序依赖分数，原地改会破坏有序性
    it->second = score;
    zsl_.insert(score, member);
}
```

原地改 `node->score` 是这里最隐蔽的 bug：程序不崩，只是 `ZRANGE` 从此乱序。

## 7. 随机层数

每层 25% 概率继续向上长（对应 Redis 的 `ZSKIPLIST_P = 0.25`），最高 32 层：

```cpp
while (level < kMaxLevel && (rng_() % 4) == 0) ++level;
```

期望层数是 `1/(1-p) ≈ 1.33`。实测插入 10 万个元素后 `level = 9`，
理论值 `log₄(100000) ≈ 8.3`，对得上。

随机源的**种子可以注入**（构造函数参数），测试里固定种子就能复现同一棵树。

## 8. 结构自检 `debugValidate()`

跳表的 bug 90% 出在 span 算错或指针没接对，而且这类 bug **不崩、只是结果偶尔错**。
所以写了结构自检，测试里定期调用：

1. 第 0 层必须正好串起全部节点，且除最后一个节点外 `span` 都是 1
   （**最后一个节点指向 NULL，span 是 0**——这是实现时踩过的坑）；
2. 每一层的 `span` 总和必须等于 `length_`；
3. backward 链正确、键严格递增；
4. 超出当前 `level_` 的层必须是空的。

没有这个函数，随机测试挂了只能干瞪眼；有了它可以知道是"结构坏了"，
而不是"结果不对"。

## 9. 用另一个实现当 oracle

`tests/unit/test_skiplist.cpp` 的核心是 5000 步随机操作，每一步都和
`std::set<std::pair<double, std::string>>` 对比：

- 全量顺序（`rangeByRank(0, -1)` vs 遍历 set）
- 随机成员的 `rank()`
- 每一步之后的 `debugValidate()`

分数只取 0.25 的整数倍，故意制造大量同分，专门压 tie-break 逻辑。

## 10. 实测

| 项 | 数值 |
|---|---|
| 插入 10 万个随机元素 | 0.47 µs/op（Release，本机） |
| 层数 | 9（理论 8.3） |
| 随机对比测试 | 5000 步，每 25 步一次全量对比 + 结构自检 |

## 11. 限制

- **非线程安全**：单线程模型下不需要锁；如果将来命令并行化，这里要加锁或分片。
- **节点逐个 `new/delete`**：没有内存池，插入 100 万时会有一百万次分配。
- **不支持范围删除**（`ZREMRANGEBYRANK`）：需要时按 `rangeByRank` + 逐个 `erase`
  实现，O(k log n)。

## 相关代码

| 文件 | 内容 |
|---|---|
| `src/ds/skiplist.h/.cpp` | 跳表本体（插入/删除/排名/区间/自检） |
| `src/store/object.h` | `ZSetObject`：跳表 + 字典 |
| `src/cmd/zset_cmds.cpp` | `ZADD/ZSCORE/ZRANGE/ZREVRANGE/ZCARD/ZRANK/ZREVRANK` |
| `tests/unit/test_skiplist.cpp` | 8 组定点用例 + 5000 步 oracle 随机对比 |
| `tests/unit/test_zset.cpp` | 20 组命令行为测试 |
