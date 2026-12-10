#include <cstdint>
#include <memory>
#include <string>

#include "store/store.h"
#include "test_util.h"

using mini_redis::ObjType;
using mini_redis::Object;
using mini_redis::Store;
using mini_redis::StringObject;

namespace {

// 假时钟：测试里手动推进时间，不用 sleep，也不会 flaky
struct FakeClock {
    int64_t now = 1000000;
};

std::unique_ptr<StringObject> str(const std::string& v) {
    return std::make_unique<StringObject>(v);
}

std::string valueOf(Store& s, const std::string& key) {
    Object* o = s.get(key);
    if (o == nullptr) return "<none>";
    if (o->type() != ObjType::kString) return "<wrongtype>";
    return static_cast<StringObject*>(o)->value();
}

}  // namespace

int main() {
    // 1. set / get / 类型标签
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        CHECK(s.get("k") == nullptr);
        s.set("k", str("hello"));
        Object* o = s.get("k");
        CHECK(o != nullptr);
        CHECK(o->type() == ObjType::kString);
        CHECK(std::string(o->typeName()) == "string");
        CHECK(static_cast<StringObject*>(o)->value() == "hello");
        CHECK(s.size() == 1);
    }

    // 2. 覆盖写：值换了，key 还是一个
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        s.set("k", str("v1"));
        s.set("k", str("v2"));
        CHECK(s.size() == 1);
        CHECK(valueOf(s, "k") == "v2");
    }

    // 3. del / exists，且 del 会清掉 TTL 记录
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        s.set("k", str("v"));
        s.setExpire("k", clk.now + 1000);
        CHECK(s.exists("k"));
        CHECK(s.del("k"));
        CHECK(!s.exists("k"));
        CHECK(!s.del("k"));          // 再删一次返回 false
        CHECK(s.size() == 0);
        CHECK(s.expiresSize() == 0); // TTL 记录也要跟着没
    }

    // 4. 惰性过期：读的时候才删，且删得干净
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        s.set("k", str("v"));
        CHECK(s.setExpire("k", clk.now + 100));
        CHECK(s.ttlMs("k") == 100);
        CHECK(s.get("k") != nullptr);    // 还没到期

        clk.now += 101;                  // 时间推过去
        CHECK(s.get("k") == nullptr);    // 惰性删除发生
        CHECK(s.size() == 0);            // dict 里真的删了
        CHECK(s.expiresSize() == 0);     // expires_ 也清干净
    }

    // 5. ttl 三种取值
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        CHECK(s.ttlMs("nokey") == -2);
        s.set("k", str("v"));
        CHECK(s.ttlMs("k") == -1);       // 永不过期
        s.setExpire("k", clk.now + 5000);
        CHECK(s.ttlMs("k") == 5000);
        clk.now += 2000;
        CHECK(s.ttlMs("k") == 3000);     // 剩余时间在走
        clk.now += 5000;
        CHECK(s.ttlMs("k") == -2);       // 过期后视为不存在
    }

    // 6. SET 会清掉原有 TTL（Redis 语义，最容易漏的一条）
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        s.set("k", str("v"));
        s.setExpire("k", clk.now + 10000);
        CHECK(s.ttlMs("k") == 10000);
        s.set("k", str("v2"));           // 重新 SET
        CHECK(s.ttlMs("k") == -1);
        CHECK(s.expiresSize() == 0);
    }

    // 7. setExpire 对不存在的 key 返回 false
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        CHECK(!s.setExpire("nokey", clk.now + 100));
    }

    // 8. DEL 一个已经过期的 key → false（它本来就不存在了）
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        s.set("k", str("v"));
        s.setExpire("k", clk.now + 10);
        clk.now += 20;
        CHECK(!s.del("k"));
        CHECK(s.size() == 0);
    }

    // 9. 过期时间刚好等于当前时间 → 立即算过期（边界）
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        s.set("k", str("v"));
        s.setExpire("k", clk.now);
        CHECK(s.get("k") == nullptr);
    }

    // 10. activeExpireCycle：只删过期的，且不超过抽样上限
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        for (int i = 0; i < 100; ++i) {
            s.set("k" + std::to_string(i), str("v"));
            s.setExpire("k" + std::to_string(i),
                        i < 50 ? clk.now + 10 : clk.now + 100000);
        }
        CHECK(s.size() == 100);
        clk.now += 20;                   // 前 50 个全部过期

        size_t examined = 0;
        const size_t deleted = s.activeExpireCycle(20, &examined);
        CHECK(deleted <= 20);
        CHECK(examined <= 20);
        CHECK(examined >= deleted);

        // 反复抽，最终过期的一个不剩，未过期的一个不动
        for (int i = 0; i < 1000 && s.expiresSize() > 50; ++i) {
            s.activeExpireCycle(20, &examined);
        }
        CHECK(s.expiresSize() == 50);
        // 这个断言必须在 exists() 之前：
        // 否则 exists() 触发的惰性删除会替抽样把活干完，测试就白测了
        CHECK(s.size() == 50);
        for (int i = 0; i < 50; ++i) CHECK(!s.exists("k" + std::to_string(i)));
        for (int i = 50; i < 100; ++i) CHECK(s.exists("k" + std::to_string(i)));
    }

    // 11. 没有 TTL 时抽样是空操作
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; });
        s.set("k", str("v"));
        size_t examined = 123;
        CHECK(s.activeExpireCycle(20, &examined) == 0);
        CHECK(examined == 0);
    }

    // 12. 回归：100 个全过期的 key，必须在有限轮内主动清理干净。
    //     旧的"游标每轮 +1"实现要 ~199 轮才能轮到每个 key（≈20 秒），这里要求 100 轮内。
    {
        FakeClock clk;
        Store s([&clk] { return clk.now; }, 20261201);

        for (int i = 0; i < 100; ++i) {
            s.set("k" + std::to_string(i), str("v"));
            s.setExpire("k" + std::to_string(i), clk.now + 10);
        }
        clk.now += 20;   // 全部过期

        int rounds = 0;
        for (; rounds < 1000 && s.expiresSize() > 0; ++rounds) {
            s.activeExpireCycle(20, nullptr);
        }
        CHECK(s.expiresSize() == 0);   // 过期记录必须被主动清空
        CHECK(s.size() == 0);          // 数据也要真的删掉
        CHECK(rounds < 100);           // 而不是靠惰性删除兜底
    }

    std::printf("test_store: all passed\n");
    return 0;
}
