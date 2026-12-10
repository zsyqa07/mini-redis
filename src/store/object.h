#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "ds/skiplist.h"

namespace mini_redis {

// 值类型标签。后面 hash/list/zset 各加一个。
enum class ObjType : uint8_t { kString, kHash, kList, kZSet };

// 所有值类型的基类，对应 Redis 的 robj。
// 好处：Store 只存 Object*，将来加一种新类型不用改 Store 一行代码；
// 命令层用 type() 做类型检查，类型不对就回 -WRONGTYPE。
class Object {
public:
    Object() = default;
    Object(const Object&) = delete;
    Object& operator=(const Object&) = delete;
    virtual ~Object() = default;

    virtual ObjType type() const = 0;
    virtual const char* typeName() const = 0;   // "string" / "hash" / ...
};

class StringObject final : public Object {
public:
    explicit StringObject(std::string value) : value_(std::move(value)) {}

    ObjType type() const override { return ObjType::kString; }
    const char* typeName() const override { return "string"; }

    const std::string& value() const { return value_; }
    void setValue(std::string value) { value_ = std::move(value); }
    std::size_t size() const { return value_.size(); }

private:
    std::string value_;
};

// 哈希：field -> value。对应 Redis 的 hash 类型。
class HashObject final : public Object {
public:
    ObjType type() const override { return ObjType::kHash; }
    const char* typeName() const override { return "hash"; }

    // 返回 true = 这个 field 是新增的。
    // HSET 的返回值是"新增了几个字段"，所以必须区分新增和覆盖。
    bool set(const std::string& field, std::string value) {
        const auto it = fields_.find(field);
        if (it == fields_.end()) {
            fields_.emplace(field, std::move(value));
            return true;
        }
        it->second = std::move(value);
        return false;
    }

    // 不存在返回 nullptr（HGET 靠它决定回 nil 还是 bulk）
    const std::string* get(const std::string& field) const {
        const auto it = fields_.find(field);
        return it == fields_.end() ? nullptr : &it->second;
    }

    // 返回 true = 真的删掉了
    bool erase(const std::string& field) { return fields_.erase(field) > 0; }

    std::size_t size() const { return fields_.size(); }

    // AOF 重写要遍历全部字段
    const std::unordered_map<std::string, std::string>& fields() const { return fields_; }

private:
    std::unordered_map<std::string, std::string> fields_;
};

// 列表：双向队列。对应 Redis 的 list 类型。
// 用 deque 而不是 vector：头尾插入都是 O(1)，正中插入才 O(n)，
// 而 list 的主要操作（LPUSH/LPOP/RPUSH/RPOP）全在两端。
class ListObject final : public Object {
public:
    ObjType type() const override { return ObjType::kList; }
    const char* typeName() const override { return "list"; }

    // 返回 push 之后的长度（LPUSH 的返回值就是它）
    std::size_t pushFront(const std::string& value) {
        items_.push_front(value);
        return items_.size();
    }

    // 尾部插入（RPUSH）。AOF 重写要用它：LPUSH 会把顺序倒过来，RPUSH 才能原样重建。
    std::size_t pushBack(const std::string& value) {
        items_.push_back(value);
        return items_.size();
    }

    std::size_t size() const { return items_.size(); }
    const std::deque<std::string>& items() const { return items_; }

private:
    std::deque<std::string> items_;
};

// 有序集合：跳表 + member->score 字典。对应 Redis 的 zset。
//
// 为什么必须是两个结构：
//   - 跳表：按 (score, member) 有序，撑起 ZRANGE / ZRANK 这类操作
//   - 字典：按 member 直接查到 score，撑起 ZSCORE，也是 ZADD 判断"新增还是更新"的依据
//
// 只有跳表：查 score 要 O(n)；只有字典：范围查询要 O(n log n) 排序。
// Redis 的 zset 就是这两个结构挂在同一个对象上，这里照做。
class ZSetObject final : public Object {
public:
    ObjType type() const override { return ObjType::kZSet; }
    const char* typeName() const override { return "zset"; }

    // 返回 true = 新增成员；false = 成员已存在（分数可能被改成新的）
    // ZADD 的返回值只数"新增"，所以这个区分是必须的。
    bool add(double score, const std::string& member) {
        const auto it = dict_.find(member);
        if (it != dict_.end()) {
            if (it->second != score) {
                zsl_.erase(it->second, member);   // 分数变了：先在跳表里挪位置
                it->second = score;
                zsl_.insert(score, member);
            }
            return false;
        }
        dict_.emplace(member, score);
        zsl_.insert(score, member);
        return true;
    }

    bool remove(const std::string& member) {
        const auto it = dict_.find(member);
        if (it == dict_.end()) return false;
        zsl_.erase(it->second, member);
        dict_.erase(it);
        return true;
    }

    bool score(const std::string& member, double* out) const {
        const auto it = dict_.find(member);
        if (it == dict_.end()) return false;
        *out = it->second;
        return true;
    }

    std::size_t size() const { return dict_.size(); }

    // 升序取出全部成员。AOF 重写要用（按顺序重放 ZADD 才能还原）。
    std::vector<SkipList::Item> items() const { return zsl_.rangeByRank(0, -1); }

    // 0-based 排名（升序）。不存在返回 false。
    // 分数只有字典知道，所以先查字典再让跳表用 span 去算 —— 这就是 "member -> score"
    // 字典存在的第二个理由（第一个是 ZSCORE）。
    bool rank(const std::string& member, std::size_t* out) const {
        const auto it = dict_.find(member);
        if (it == dict_.end()) return false;
        return zsl_.rank(it->second, member, out);
    }

    // 按排名区间取。reverse = true 时 start/stop 是"从大到小"的名次。
    // 归一化和镜像都在这儿做，命令层不用关心。
    std::vector<SkipList::Item> rangeByRank(int64_t start, int64_t stop, bool reverse) const {
        const int64_t len = static_cast<int64_t>(zsl_.size());
        if (len == 0) return {};

        // 1. 先按"升序名次"归一化
        if (start < 0) start += len;
        if (stop < 0) stop += len;
        if (start < 0) start = 0;
        if (start > stop || start >= len) return {};
        if (stop >= len) stop = len - 1;

        if (!reverse) return zsl_.rangeByRank(start, stop);

        // 2. 降序的 [start, stop] 等于"升序的 [len-1-stop, len-1-start] 再反转"
        auto items = zsl_.rangeByRank(len - 1 - stop, len - 1 - start);
        std::reverse(items.begin(), items.end());
        return items;
    }

private:
    SkipList zsl_;
    std::unordered_map<std::string, double> dict_;
};

}  // namespace mini_redis
