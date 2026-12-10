#include "ds/skiplist.h"

#include <algorithm>
#include <utility>

namespace mini_redis {

namespace {

// forward 的 (score, member) 是否严格小于目标
bool keyLess(const SkipListNode* n, double score, const std::string& member) {
    if (n->score < score) return true;
    if (n->score > score) return false;
    return n->member < member;
}

// forward 的 (score, member) 是否 <= 目标（找 rank 时用）
bool keyLessEq(const SkipListNode* n, double score, const std::string& member) {
    if (n->score < score) return true;
    if (n->score > score) return false;
    return n->member <= member;
}

}  // namespace

SkipList::SkipList() : SkipList(0) {}

SkipList::SkipList(uint32_t seed) : rng_(seed) {
    header_ = new SkipListNode();
    header_->links.resize(kMaxLevel);
}

SkipList::~SkipList() {
    SkipListNode* x = header_->links[0].forward;
    while (x != nullptr) {
        SkipListNode* next = x->links[0].forward;
        delete x;
        x = next;
    }
    delete header_;
}

int SkipList::randomLevel() {
    int level = 1;
    // 每层 25% 概率继续往上长，和 Redis 的 ZSKIPLIST_P = 0.25 一致。
    // 期望层数是 1/(1-p) ≈ 1.33，最高 32 层足够撑住 2^32 个元素。
    while (level < kMaxLevel && (rng_() % 4) == 0) {
        ++level;
    }
    return level;
}

void SkipList::insert(double score, const std::string& member) {
    SkipListNode* update[kMaxLevel];
    std::size_t   rank[kMaxLevel];

    // 1. 从最高层往下，记下每层"应该插在谁后面"，顺便算出走过的排名
    SkipListNode* x = header_;
    for (int i = level_ - 1; i >= 0; --i) {
        rank[i] = (i == level_ - 1) ? 0 : rank[i + 1];
        while (x->links[i].forward != nullptr &&
               keyLess(x->links[i].forward, score, member)) {
            rank[i] += x->links[i].span;
            x = x->links[i].forward;
        }
        update[i] = x;
    }

    // 2. 新节点的层数可能比当前最高层还高，那些新层要从 header 起步
    const int newLevel = randomLevel();
    if (newLevel > level_) {
        for (int i = level_; i < newLevel; ++i) {
            rank[i] = 0;
            update[i] = header_;
            header_->links[i].span = length_;   // 新层横跨整个链表
        }
        level_ = newLevel;
    }

    // 3. 建节点，把各层指针和 span 接上
    auto* node = new SkipListNode();
    node->score = score;
    node->member = member;
    node->links.resize(static_cast<std::size_t>(newLevel));

    for (int i = 0; i < newLevel; ++i) {
        node->links[i].forward = update[i]->links[i].forward;
        update[i]->links[i].forward = node;
        // 新节点到它 forward 的跨度 = 原来更新点到 forward 的跨度 - 中间被新节点插走的
        node->links[i].span = update[i]->links[i].span - (rank[0] - rank[i]);
        update[i]->links[i].span = (rank[0] - rank[i]) + 1;
    }
    // 没有新节点参与的高层：跨度要 +1（多跨过了一个节点）
    for (int i = newLevel; i < level_; ++i) {
        update[i]->links[i].span += 1;
    }

    // 4. backward 链和 tail
    node->backward = (update[0] == header_) ? nullptr : update[0];
    if (node->links[0].forward != nullptr) {
        node->links[0].forward->backward = node;
    } else {
        tail_ = node;
    }

    ++length_;
}

bool SkipList::erase(double score, const std::string& member) {
    SkipListNode* update[kMaxLevel];

    SkipListNode* x = header_;
    for (int i = level_ - 1; i >= 0; --i) {
        while (x->links[i].forward != nullptr &&
               keyLess(x->links[i].forward, score, member)) {
            x = x->links[i].forward;
        }
        update[i] = x;
    }

    x = x->links[0].forward;
    if (x == nullptr || x->score != score || x->member != member) {
        return false;   // 没有这个 (score, member)
    }

    for (int i = 0; i < level_; ++i) {
        if (update[i]->links[i].forward == x) {
            update[i]->links[i].span += x->links[i].span - 1;
            update[i]->links[i].forward = x->links[i].forward;
        } else {
            // x 没有这一层，但链表的该层跨度少了一个节点
            update[i]->links[i].span -= 1;
        }
    }

    if (x->links[0].forward != nullptr) {
        x->links[0].forward->backward = x->backward;
    } else {
        tail_ = x->backward;
    }

    delete x;
    --length_;

    // 高层可能空了，把 level_ 收缩回去
    while (level_ > 1 && header_->links[level_ - 1].forward == nullptr) {
        --level_;
    }
    return true;
}

bool SkipList::rank(double score, const std::string& member, std::size_t* out) const {
    std::size_t traversed = 0;   // 已经走过的节点数（1-based 排名）
    const SkipListNode* x = header_;

    for (int i = level_ - 1; i >= 0; --i) {
        while (x->links[i].forward != nullptr &&
               keyLessEq(x->links[i].forward, score, member)) {
            traversed += x->links[i].span;
            x = x->links[i].forward;
        }
        if (x != header_ && x->score == score && x->member == member) {
            *out = traversed - 1;   // 转成 0-based
            return true;
        }
    }
    return false;
}

std::vector<SkipList::Item> SkipList::rangeByRank(int64_t start, int64_t stop) const {
    std::vector<Item> out;
    if (length_ == 0) return out;

    const int64_t len = static_cast<int64_t>(length_);
    if (start < 0) start += len;
    if (stop < 0) stop += len;
    if (start < 0) start = 0;
    if (start > stop || start >= len) return out;
    if (stop >= len) stop = len - 1;

    // 用 span 一次跳到第 start 个节点，不用从头一个个走
    const SkipListNode* x = header_;
    int64_t traversed = 0;
    for (int i = level_ - 1; i >= 0; --i) {
        while (x->links[i].forward != nullptr &&
               traversed + static_cast<int64_t>(x->links[i].span) <= start) {
            traversed += static_cast<int64_t>(x->links[i].span);
            x = x->links[i].forward;
        }
    }
    x = x->links[0].forward;

    for (int64_t i = start; i <= stop && x != nullptr; ++i) {
        out.push_back(Item{x->member, x->score});
        x = x->links[0].forward;
    }
    return out;
}

std::vector<SkipList::Item> SkipList::rangeByScore(double minScore, double maxScore) const {
    std::vector<Item> out;
    if (length_ == 0 || minScore > maxScore) return out;

    // 找到第一个 score >= minScore 的节点
    const SkipListNode* x = header_;
    for (int i = level_ - 1; i >= 0; --i) {
        while (x->links[i].forward != nullptr &&
               x->links[i].forward->score < minScore) {
            x = x->links[i].forward;
        }
    }
    x = x->links[0].forward;

    while (x != nullptr && x->score <= maxScore) {
        out.push_back(Item{x->member, x->score});
        x = x->links[0].forward;
    }
    return out;
}

bool SkipList::debugValidate() const {
    if (level_ < 1 || level_ > kMaxLevel) return false;
    if (header_->links.size() != static_cast<std::size_t>(kMaxLevel)) return false;

    // 1. 第 0 层必须正好串起全部节点，且 span 规则正确、backward 链正确
    std::size_t count = 0;
    const SkipListNode* prev = nullptr;
    for (const SkipListNode* x = header_->links[0].forward; x != nullptr;
         x = x->links[0].forward) {
        // 第 0 层：除最后一个节点外 span 都是 1（最后一个指向 NULL，span 是 0）
        const std::size_t expectSpan = (x->links[0].forward == nullptr) ? 0 : 1;
        if (x->links[0].span != expectSpan) return false;
        if (x->backward != prev) return false;
        if (x->links.size() < 1) return false;
        if (prev != nullptr && !keyLess(prev, x->score, x->member)) return false;  // 严格递增
        prev = x;
        ++count;
    }
    if (count != length_) return false;
    if (tail_ != prev) return false;

    // 2. 每一层的 span 总和必须等于 length_（span 是"跨过几个节点"）
    for (int i = 0; i < level_; ++i) {
        std::size_t spanSum = 0;
        const SkipListNode* x = header_;
        while (x->links[i].forward != nullptr) {
            spanSum += x->links[i].span;
            const SkipListNode* f = x->links[i].forward;
            if (f->links.size() <= static_cast<std::size_t>(i)) return false;
            if (f->score < x->score) return false;
            if (f->score == x->score && f->member <= x->member) return false;
            x = f;
        }
        spanSum += x->links[i].span;   // 最后一个节点的 span（指向 NULL，通常是 0）
        if (spanSum != length_) return false;
    }

    // 3. 超出 level_ 的层必须是空的
    for (int i = level_; i < kMaxLevel; ++i) {
        if (header_->links[i].forward != nullptr) return false;
    }
    return true;
}

}  // namespace mini_redis
