#pragma once

#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace mini_redis {

// 跳表节点。结构照 Redis 的 zskiplistNode：
//   - backward：指向前一个节点，给"从尾往前"的遍历用（ZREVRANGE）
//   - links[i].span：这一层从本节点往前跳了几步。没有 span 就只能算排名 O(n)
struct SkipListNode {
    double score = 0.0;
    std::string member;

    SkipListNode* backward = nullptr;

    struct Link {
        SkipListNode* forward = nullptr;
        std::size_t   span    = 0;
    };
    std::vector<Link> links;   // 这个节点占了几层
};

// 有序跳表：按 (score, member) 升序，member 唯一。
//
// 和 Redis 的 zskiplist 对齐的三点：
//   1. 排序键是 (score, member) 二元组 —— 分数相同时按成员字典序，所以顺序是确定的
//   2. 每层带 span —— rank / rangeByRank 都是 O(log n + k)，不是 O(n)
//   3. 删除和查排名都要调用方一起给 score —— 有 score 才能走出 O(log n) 的搜索路径
//
// member -> score 的字典不在这里，在 ZSetObject 里。
// Redis 也是这么分的：zset 同时挂一个 dict 和一个 zskiplist，
// 跳表只管"有序"，字典只管"按 member 查"，各司其职。
class SkipList {
public:
    static constexpr int kMaxLevel = 32;

    struct Item {
        std::string member;
        double      score;
    };

    SkipList();
    explicit SkipList(uint32_t seed);
    ~SkipList();

    SkipList(const SkipList&) = delete;
    SkipList& operator=(const SkipList&) = delete;

    // 插入。调用方必须保证 (score, member) 之前不在表里：
    // 重复插入会破坏有序性 —— "member 是否已存在"由上层字典判断。
    void insert(double score, const std::string& member);

    // 删除 (score, member)。score 只用来定位，必须和插入时一致。
    bool erase(double score, const std::string& member);

    // 0-based 排名。不存在返回 false。
    bool rank(double score, const std::string& member, std::size_t* out) const;

    // 升序 [start, stop]，闭区间，负下标表示从尾部数（语义同 LRANGE）
    std::vector<Item> rangeByRank(int64_t start, int64_t stop) const;

    // 升序 [minScore, maxScore]，闭区间
    std::vector<Item> rangeByScore(double minScore, double maxScore) const;

    std::size_t size() const { return length_; }
    bool empty() const { return length_ == 0; }
    int level() const { return level_; }

    // 仅测试用：检查 span 总和、前后指针、有序性是否自洽。
    // 跳表写错的时候，90% 的问题都能被这个函数抓出来。
    bool debugValidate() const;

private:
    int randomLevel();

    SkipListNode* header_;          // 哨兵节点，不放数据，但有 kMaxLevel 层
    SkipListNode* tail_ = nullptr;  // 最后一个节点，backward 链的起点
    std::size_t   length_ = 0;
    int           level_ = 1;       // 当前实际用到的最高层（1-based）
    std::mt19937  rng_;
};

}  // namespace mini_redis
