#include "persistence/aof_rewrite.h"

#include <unistd.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "persistence/aof.h"
#include "store/object.h"
#include "store/score_format.h"

namespace mini_redis {

namespace {

// 一条重写命令最多带多少个元素（Redis 的 AOF_REWRITE_ITEMS_PER_CMD 是 64）。
// 不分块的话，一个 10 万元素的 list 会变成一条巨大的命令，
// 重放时那条命令要一次性占满内存。
constexpr std::size_t kItemsPerCommand = 64;

void rewriteString(Aof& aof, const std::string& key, const StringObject& obj) {
    aof.append({"SET", key, obj.value()});
}

void rewriteHash(Aof& aof, const std::string& key, const HashObject& obj) {
    std::vector<std::string> flat;
    flat.reserve(obj.fields().size() * 2);
    for (const auto& field : obj.fields()) {
        flat.push_back(field.first);
        flat.push_back(field.second);
    }

    for (std::size_t i = 0; i < flat.size(); i += kItemsPerCommand * 2) {
        const std::size_t end = std::min(i + kItemsPerCommand * 2, flat.size());
        std::vector<std::string> args;
        args.reserve(2 + (end - i));
        args.push_back("HSET");
        args.push_back(key);
        args.insert(args.end(), flat.begin() + static_cast<long>(i),
                    flat.begin() + static_cast<long>(end));
        aof.append(args);
    }
}

void rewriteList(Aof& aof, const std::string& key, const ListObject& obj) {
    const auto& items = obj.items();
    for (std::size_t i = 0; i < items.size(); i += kItemsPerCommand) {
        const std::size_t end = std::min(i + kItemsPerCommand, items.size());
        std::vector<std::string> args;
        args.reserve(2 + (end - i));
        // 必须用 RPUSH：LPUSH 会把顺序倒过来，重放出来就反了
        args.push_back("RPUSH");
        args.push_back(key);
        args.insert(args.end(), items.begin() + static_cast<std::ptrdiff_t>(i),
                    items.begin() + static_cast<std::ptrdiff_t>(end));
        aof.append(args);
    }
}

void rewriteZSet(Aof& aof, const std::string& key, const ZSetObject& obj) {
    const auto items = obj.items();   // 升序
    for (std::size_t i = 0; i < items.size(); i += kItemsPerCommand) {
        const std::size_t end = std::min(i + kItemsPerCommand, items.size());
        std::vector<std::string> args;
        args.reserve(2 + (end - i) * 2);
        args.push_back("ZADD");
        args.push_back(key);
        for (std::size_t j = i; j < end; ++j) {
            args.push_back(formatScore(items[j].score));
            args.push_back(items[j].member);
        }
        aof.append(args);
    }
}

}  // namespace

AofRewriteResult rewriteAof(const std::string& path, Store& store) {
    AofRewriteResult result;
    const std::string tmpPath = path + ".rewrite.tmp";

    ::unlink(tmpPath.c_str());   // 上次崩溃留下的临时文件先清掉

    {
        Aof tmp(tmpPath, FsyncPolicy::kNo);
        if (!tmp.opened()) return result;

        store.forEachLive([&](const std::string& key, const Object& obj, int64_t expireAtMs) {
            switch (obj.type()) {
                case ObjType::kString:
                    rewriteString(tmp, key, static_cast<const StringObject&>(obj));
                    break;
                case ObjType::kHash:
                    rewriteHash(tmp, key, static_cast<const HashObject&>(obj));
                    break;
                case ObjType::kList:
                    rewriteList(tmp, key, static_cast<const ListObject&>(obj));
                    break;
                case ObjType::kZSet:
                    rewriteZSet(tmp, key, static_cast<const ZSetObject&>(obj));
                    break;
            }

            // TTL 必须补一条绝对时间的 PEXPIREAT，并且要在数据命令之后
            if (expireAtMs >= 0) {
                tmp.append({"PEXPIREAT", key, std::to_string(expireAtMs)});
            }
        });

        result.commands = tmp.commandsWritten();
        result.bytes = tmp.bytesWritten();
        tmp.syncNow();
    }

    // 原子替换：要么是旧 AOF，要么是完整的新 AOF，不会出现"写了一半"
    if (::rename(tmpPath.c_str(), path.c_str()) != 0) {
        ::unlink(tmpPath.c_str());
        return result;   // ok 仍是 false
    }

    result.ok = true;
    return result;
}

}  // namespace mini_redis
