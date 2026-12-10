# 后续优化

按 ROI 排序。以下都是**已知限制**，不是未发现的缺陷。

## 1. 输出攒批（预计流水线场景提升 3~5 倍）

现状：`dispatch()` 里每条命令都调一次 `conn->send()`，一次可读事件里的 N 条命令会产生
N 次 `write()` 系统调用。参考实现把整批回复攒进客户端输出缓冲，一次写出。

压测佐证：50 并发无流水线时差距 2%~7%，16 层流水线时差距 6.9~7.5 倍（见 `benchmark.md`）。

做法：在 `TcpConnection` 输出侧引入"本轮 flush 一次"的机制，EventLoop 每轮末尾统一 flush。

## 2. 解析器延迟 compact（配合第 1 条）

`RespParser::compact()` 每条命令都 `buf_.erase(0, pos_)`。流水线批次里处理第 k 条时，
要搬移剩余 (N-k) 条命令的字节，整体退化为 O(N²)。

做法：记录已消费位置，仅当剩余缓冲超过阈值、或批次处理完时，才真正 erase。

## 3. 过期字典的桶收缩

`std::unordered_map::erase` 不会缩小 `bucket_count()`。大量 key 被删除后，定期删除的
`maxSteps`（桶数上限）会在稀疏桶里空转，抽样效率下降。

做法：`activeExpireCycle` 中判断 `expires_.size() * 4 < expires_.bucket_count()` 时
执行 `rehash(0)`；参考实现的字典在收缩时也做类似处理。

## 4. 命令分发表改为哈希表

当前 `find()` 线性扫描 26 个命令名，且 `executeCommand` 与 `isWriteCommand` 各扫一次，
每条命令约 30 次大小写转换 + 字符串比较。

做法：启动时构建 `unordered_map<string, const CommandSpec*>`，O(1) 查找。

## 5. 异步 AOF 重写

当前 `BGREWRITEAOF` 是同步实现：重写期间阻塞事件循环，大数据集下是一次明显停顿。
参考实现 fork 子进程完成重写，父进程继续服务。

## 6. 更多命令

`ZRANGEBYSCORE` / `ZINCRBY` / `LPOP` / `RPOP` / `Pipeline` / `RDB`。
