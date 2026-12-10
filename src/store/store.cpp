#include "store/store.h"

#include <chrono>
#include <utility>
#include <vector>
#include <algorithm>

namespace mini_redis {

int64_t wallClockMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

Store::Store(ClockFn clock, uint32_t sampleSeed)
    : clock_(std::move(clock)), rng_(sampleSeed) {}

bool Store::expireIfNeeded(const std::string& key, int64_t now) {
    const auto it = expires_.find(key);
    if (it == expires_.end() || it->second > now) return false;

    expires_.erase(it);
    dict_.erase(key);
    return true;
}

Object* Store::get(const std::string& key) {
    const int64_t now = clock_();
    const auto it = dict_.find(key);
    if (it == dict_.end()) return nullptr;
    if (expireIfNeeded(key, now)) return nullptr;   // 惰性删除：读的时候顺手清理
    return it->second.get();
}

bool Store::exists(const std::string& key) { return get(key) != nullptr; }

void Store::set(const std::string& key, std::unique_ptr<Object> obj) {
    dict_[key] = std::move(obj);   // 覆盖旧值，旧的 unique_ptr 自动释放
    expires_.erase(key);           // SET 会清掉这个 key 原有的 TTL
}

bool Store::del(const std::string& key) {
    const int64_t now = clock_();
    // 已过期的 key 视为不存在：DEL 它应该返回 0
    if (expireIfNeeded(key, now)) return false;

    const bool erased = dict_.erase(key) > 0;
    expires_.erase(key);
    return erased;
}

bool Store::setExpire(const std::string& key, int64_t expireAtMs) {
    const int64_t now = clock_();
    if (expireIfNeeded(key, now)) return false;          // 已过期 = 不存在
    if (dict_.find(key) == dict_.end()) return false;

    expires_[key] = expireAtMs;
    return true;
}

bool Store::persist(const std::string& key) {
    const int64_t now = clock_();
    if (expireIfNeeded(key, now)) return false;      // 已过期 = 不存在
    if (dict_.find(key) == dict_.end()) return false;
    return expires_.erase(key) > 0;                  // 本来就没 TTL 也要返回 0
}


int64_t Store::ttlMs(const std::string& key) {
    const int64_t now = clock_();
    if (expireIfNeeded(key, now)) return -2;
    if (dict_.find(key) == dict_.end()) return -2;

    const auto it = expires_.find(key);
    if (it == expires_.end()) return -1;

    const int64_t remain = it->second - now;
    return remain > 0 ? remain : 0;
}

void Store::forEachLive(
    const std::function<void(const std::string&, const Object&, int64_t)>& fn) {
    const int64_t now = clock_();
    for (const auto& entry : dict_) {
        const auto exp = expires_.find(entry.first);
        if (exp != expires_.end() && exp->second <= now) continue;   // 已过期，跳过
        fn(entry.first, *entry.second, exp != expires_.end() ? exp->second : -1);
    }
}

size_t Store::activeExpireCycle(size_t maxSample, size_t* examined) {
    if (examined != nullptr) *examined = 0;
    if (expires_.empty() || maxSample == 0) return 0;

    const int64_t now = clock_();
    const size_t bucketCount = expires_.bucket_count();
    if (bucketCount == 0) return 0;

    // 起点必须随机。不能用"上一轮起点 + 1"：
    // 一轮要扫约 maxSample * bucketCount / N 个桶才凑够 maxSample 个 key，
    // 窗口宽度远大于 1；起点只前进 1 的话，每轮看到的几乎是同一批 key，
    // 把整张表轮一遍要 O(bucketCount) 轮 —— 实测 1000 个 TTL key 要 109 秒。
    // 随机起点让每个 key 被抽到的概率均匀，不依赖"轮转赶上来"。
    const size_t start = static_cast<size_t>(rng_()) % bucketCount;

    // 再兜一个桶数上限：TTL key 很少时凑不满 maxSample，
    // 不加这个上限就会一路扫完整张表，等于每轮做一次全表扫描。
    // Redis 的 dictGetSomeKeys 用的也是 maxsteps = count * 10。
    const size_t maxSteps = std::min(bucketCount, maxSample * 10);

    std::vector<std::string> expired;
    size_t seen = 0;
    size_t steps = 0;

    for (; steps < maxSteps && seen < maxSample; ++steps) {
        const size_t bucket = (start + steps) % bucketCount;
        for (auto it = expires_.begin(bucket);
             it != expires_.end(bucket) && seen < maxSample; ++it) {
            ++seen;
            if (it->second <= now) expired.push_back(it->first);
        }
    }

    // 先收集再删除：不能在遍历 expires_ 的同时改它
    for (const auto& key : expired) {
        expires_.erase(key);
        dict_.erase(key);
    }

    if (examined != nullptr) *examined = seen;
    return expired.size();
}

}  // namespace mini_redis
