#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <unordered_map>

#include "store/object.h"

namespace mini_redis {

// 当前时间的 Unix 毫秒数。
// 用墙钟而不是单调钟：过期时间是绝对时间，AOF 里也要存，
// 重启后必须对得上 —— 这是 Redis 的选择，代价是改系统时间会影响 TTL。
int64_t wallClockMs();

class Store {
public:
    // 时钟可注入；随机源的种子也可注入
    // （固定种子 = 抽样顺序可复现，测试里可以断言确定的结果）
    using ClockFn = std::function<int64_t()>;
    explicit Store(ClockFn clock = wallClockMs, uint32_t sampleSeed = 0);

    // 查：惰性过期在这里发生。返回 nullptr = 不存在或已过期（已顺手删掉）。
    // 返回的是非拥有指针，只在这次命令处理期间有效。
    Object* get(const std::string& key);
    bool exists(const std::string& key);

    // 写：覆盖旧值，并且清掉过期时间（与 SET 语义一致）
    void set(const std::string& key, std::unique_ptr<Object> obj);

    // 删：返回是否真的删掉了（DEL 的返回值）
    bool del(const std::string& key);

    // 当前时间（毫秒）。命令层算绝对过期时间要用它 ——
    // 必须走同一个时钟，否则测试里换的假时钟对命令层不生效。
    int64_t nowMs() const { return clock_(); }

    // 过期：返回 false = key 不存在
    bool setExpire(const std::string& key, int64_t expireAtMs);
    // 去掉 TTL 但保留值。返回是否真的去掉了（PERSIST 的返回值）
    bool persist(const std::string& key);
    // -2 不存在 / -1 永不过期 / >=0 剩余毫秒
    int64_t ttlMs(const std::string& key);

    // 定期删除：抽样检查最多 maxSample 个带 TTL 的 key，删掉已过期的。
    // 返回删掉几个；examined 回传"实际看了几个"，
    // 调用方据此算过期比例，决定要不要马上再来一轮（Redis 的 25% 规则）。
    size_t activeExpireCycle(size_t maxSample, size_t* examined = nullptr);

    // 遍历"当前还有效"的 key（逻辑上已过期的不给）。
    // AOF 重写用它：重写出来的文件里不该出现已经过期的 key。
    void forEachLive(
        const std::function<void(const std::string& key, const Object& obj,
                                 int64_t expireAtMs)>& fn);

    // 注意：size() 是 dict 的条目数，里面可能还躺着"逻辑上已过期、
    // 但还没被惰性/定期删除碰到"的 key。真 Redis 的 DBSIZE 也是这样。
    size_t size() const { return dict_.size(); }
    size_t expiresSize() const { return expires_.size(); }

private:
    // 如果这个 key 已过期：删掉它并返回 true
    bool expireIfNeeded(const std::string& key, int64_t now);

    std::unordered_map<std::string, std::unique_ptr<Object>> dict_;
    // 单独存一份 key -> 过期时间。为什么不只写在对象里？
    // 因为定期删除要"抽 20 个带 TTL 的 key"，全表扫是 O(总 key 数)，
    // 而 expires_ 通常远小于总 key 数。Redis 也是这么拆成两个 dict 的。
    std::unordered_map<std::string, int64_t> expires_;
    ClockFn clock_;
    // 定期删除的随机源：每轮从它取一个桶当起点。
    // 起点必须随机 —— 固定起点或"每轮 +1"会让每轮几乎看到同一批 key，
    // 冷 key 要等很久才轮得到（实测 1000 个 TTL key 要 109 秒）。
    // 种子可注入：测试固定种子 = 抽样顺序可复现，能断言确定结果；
    // 生产想更随机就在构造时传 std::random_device{}()。
    std::mt19937 rng_;
};

}  // namespace mini_redis
