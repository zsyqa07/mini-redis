#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "ds/skiplist.h"
#include "test_util.h"

using mini_redis::SkipList;

namespace {

// oracle：std::set 按 (score, member) 升序，正好和跳表的排序规则一致
using Oracle = std::set<std::pair<double, std::string>>;

Oracle::const_iterator findMember(const Oracle& o, const std::string& m) {
    return std::find_if(o.begin(), o.end(),
                        [&m](const std::pair<double, std::string>& p) { return p.second == m; });
}

// 把跳表整表取出来，和 oracle 逐项比
void checkSameAsOracle(const SkipList& sl, const Oracle& o) {
    CHECK(sl.size() == o.size());
    const auto all = sl.rangeByRank(0, -1);
    CHECK(all.size() == o.size());
    std::size_t i = 0;
    for (const auto& p : o) {
        CHECK(all[i].member == p.second);
        CHECK(all[i].score == p.first);
        ++i;
    }
}

}  // namespace

int main() {
    // 1. 空表
    {
        SkipList sl(1);
        CHECK(sl.empty());
        CHECK(sl.size() == 0);
        CHECK(sl.rangeByRank(0, -1).empty());
        CHECK(sl.rangeByScore(0, 100).empty());
        CHECK(sl.debugValidate());
        std::size_t r = 0;
        CHECK(!sl.rank(1.0, "x", &r));
    }

    // 2. 单元素：插入、排名、按名次取
    {
        SkipList sl(1);
        sl.insert(10, "a");
        CHECK(sl.size() == 1);
        CHECK(sl.debugValidate());

        const auto all = sl.rangeByRank(0, -1);
        CHECK(all.size() == 1 && all[0].member == "a" && all[0].score == 10);

        std::size_t r = 999;
        CHECK(sl.rank(10, "a", &r) && r == 0);

        CHECK(sl.erase(10, "a"));
        CHECK(sl.empty());
        CHECK(sl.debugValidate());
        CHECK(!sl.erase(10, "a"));      // 再删一次 false
    }

    // 3. 乱序插入后按分数有序
    {
        SkipList sl(1);
        const double scores[] = {30, 10, 20};
        const char* names[] = {"c", "a", "b"};
        for (int i = 0; i < 3; ++i) sl.insert(scores[i], names[i]);
        CHECK(sl.debugValidate());

        const auto all = sl.rangeByRank(0, -1);
        CHECK(all.size() == 3);
        CHECK(all[0].member == "a" && all[0].score == 10);
        CHECK(all[1].member == "b" && all[1].score == 20);
        CHECK(all[2].member == "c" && all[2].score == 30);

        std::size_t r = 0;
        CHECK(sl.rank(10, "a", &r) && r == 0);
        CHECK(sl.rank(20, "b", &r) && r == 1);
        CHECK(sl.rank(30, "c", &r) && r == 2);
        CHECK(!sl.rank(20, "c", &r));    // 分数和 member 对不上
    }

    // 4. 同分时按 member 字典序
    {
        SkipList sl(1);
        sl.insert(5, "b");
        sl.insert(5, "a");
        sl.insert(5, "c");
        CHECK(sl.debugValidate());
        const auto all = sl.rangeByRank(0, -1);
        CHECK(all.size() == 3);
        CHECK(all[0].member == "a");
        CHECK(all[1].member == "b");
        CHECK(all[2].member == "c");
    }

    // 5. 删除：头、尾、中间、不存在
    {
        SkipList sl(1);
        for (int i = 0; i < 5; ++i) sl.insert(i, "m" + std::to_string(i));
        CHECK(sl.erase(0, "m0"));              // 头
        CHECK(sl.debugValidate());
        CHECK(sl.erase(4, "m4"));              // 尾
        CHECK(sl.debugValidate());
        CHECK(sl.erase(2, "m2"));              // 中间
        CHECK(sl.debugValidate());
        CHECK(!sl.erase(99, "nope"));          // 不存在
        CHECK(sl.size() == 2);
        const auto all = sl.rangeByRank(0, -1);
        CHECK(all.size() == 2 && all[0].member == "m1" && all[1].member == "m3");
    }

    // 6. 区间：负下标、越界、start > stop
    {
        SkipList sl(1);
        for (int i = 0; i < 5; ++i) sl.insert(i, "m" + std::to_string(i));

        auto r = sl.rangeByRank(0, 2);
        CHECK(r.size() == 3 && r[0].member == "m0" && r[2].member == "m2");

        r = sl.rangeByRank(-2, -1);
        CHECK(r.size() == 2 && r[0].member == "m3" && r[1].member == "m4");

        r = sl.rangeByRank(0, 100);            // 尾部越界 -> 裁剪
        CHECK(r.size() == 5);

        r = sl.rangeByRank(-100, 100);         // 两头都越界 -> 全量
        CHECK(r.size() == 5);

        r = sl.rangeByRank(3, 1);              // start > stop -> 空
        CHECK(r.empty());

        r = sl.rangeByRank(10, 20);            // 起点越界 -> 空
        CHECK(r.empty());
    }

    // 7. rangeByScore：闭区间
    {
        SkipList sl(1);
        sl.insert(1, "a");
        sl.insert(2, "b");
        sl.insert(2, "c");
        sl.insert(3, "d");

        auto r = sl.rangeByScore(2, 3);
        CHECK(r.size() == 3);
        CHECK(r[0].member == "b" && r[1].member == "c" && r[2].member == "d");

        r = sl.rangeByScore(2, 2);
        CHECK(r.size() == 2);

        r = sl.rangeByScore(4, 10);
        CHECK(r.empty());

        r = sl.rangeByScore(3, 1);             // min > max
        CHECK(r.empty());

        r = sl.rangeByScore(-10, 100);
        CHECK(r.size() == 4);
    }

    // 8. 随机对比：每一步都和 std::set 这个 oracle 对一遍
    {
        SkipList sl(20261203);
        Oracle oracle;
        std::mt19937 rng(20261203);
        std::uniform_int_distribution<int> memberDist(0, 199);

        for (int step = 0; step < 5000; ++step) {
            const std::string m = "m" + std::to_string(memberDist(rng));
            // 分数只取 0.25 的整数倍，制造大量同分
            const double score = static_cast<double>(rng() % 400) / 4.0;
            const auto it = findMember(oracle, m);

            if (rng() % 3 != 2) {
                // 插入/更新：跳表不允重复，先删旧的再插
                if (it != oracle.end()) {
                    CHECK(sl.erase(it->first, m));
                    oracle.erase(it);
                }
                sl.insert(score, m);
                oracle.insert({score, m});
            } else {
                // 删除：只有分数也对才删得掉
                if (it != oracle.end()) {
                    CHECK(sl.erase(it->first, m));
                    oracle.erase(it);
                } else {
                    CHECK(!sl.erase(score, m));
                }
            }

            if (step % 25 == 0 || step == 4999) {
                CHECK(sl.debugValidate());
                checkSameAsOracle(sl, oracle);

                // 随机抽一个 member 验排名
                const std::string probe = "m" + std::to_string(memberDist(rng));
                const auto pit = findMember(oracle, probe);
                std::size_t r = 0;
                if (pit == oracle.end()) {
                    CHECK(!sl.rank(score, probe, &r));
                } else {
                    const std::size_t expect =
                        static_cast<std::size_t>(std::distance(oracle.begin(), pit));
                    CHECK(sl.rank(pit->first, probe, &r));
                    CHECK(r == expect);
                }
            }
        }

        CHECK(sl.debugValidate());
        checkSameAsOracle(sl, oracle);
        std::printf("random: %zu 个元素，最终 size=%zu, level=%d\n",
                    oracle.size(), sl.size(), sl.level());
    }

    std::printf("test_skiplist: all passed\n");
    return 0;
}
