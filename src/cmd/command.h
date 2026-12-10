#pragma once

#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <functional>
#include <string>

#include "resp/parser.h"
#include "resp/writer.h"
#include "store/store.h"

namespace mini_redis {

// 命令执行时需要的一切。
// 加个构造函数：不然 {store} 这种初始化在 -Wextra 下会报 missing-field-initializers，
// 而 -Werror 会把它变成编译错误。
struct CommandContext {
    explicit CommandContext(Store& s) : store(s) {}

    Store& store;

    // ---- AOF 相关 ----
    // 写命令执行完，handler 可以指定"AOF 里落成什么命令"。
    // 空 = 落原始命令；非空 = 落这个。
    // 典型例子：EXPIRE 必须落成 PEXPIREAT + 绝对时间，否则重放时 TTL 会从重放时刻重新算。
    std::vector<std::string> propagateAs;

    // true = 这次没有任何实际改动，不需要落盘（例如 DEL 一个不存在的 key）
    bool suppressPropagation = false;

    // 服务器级钩子：AOF 重写。由 main 注入（重写要用到 Aof 和文件路径，
    // 这两样命令层不该知道）；单元测试里留空，BGREWRITEAOF 会回错误。
    // 返回空串 = 成功，否则是错误消息。
    std::function<std::string()> rewriteAofHook;
};

// 所有 handler 的统一签名
using CommandHandler = void (*)(CommandContext& ctx, const Command& cmd, RespWriter& out);

inline std::string toLower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline bool equalsIgnoreCase(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

// Redis 风格：>0 表示参数个数必须精确等于它（含命令名），<0 表示至少 |arity| 个
inline bool arityOk(int arity, std::size_t argc) {
    if (arity >= 0) return argc == static_cast<std::size_t>(arity);
    return argc >= static_cast<std::size_t>(-arity);
}

inline void replyWrongArity(RespWriter& out, const std::string& name) {
    out.error("ERR wrong number of arguments for '" + name + "' command");
}

// 把参数解析成 int64。要求整个字符串都是数字（不接受 "10abc"），
// 溢出/空串/非数字都返回 false —— 调用方统一回 not an integer。
inline bool parseInt64(const std::string& s, int64_t* out) {
    if (s.empty()) return false;
    errno = 0;
    char* end = nullptr;
    const long long v = std::strtoll(s.c_str(), &end, 10);
    if (errno == ERANGE || end != s.c_str() + s.size()) return false;
    *out = static_cast<int64_t>(v);
    return true;
}

// 解析分数用的 double。接受 "1"、"1.5"、"-inf"、"inf"，
// 拒绝 "1.5abc"、"nan"、溢出。
inline bool parseDouble(const std::string& s, double* out) {
    if (s.empty()) return false;
    errno = 0;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (end != s.c_str() + s.size()) return false;
    if (errno == ERANGE || std::isnan(v)) return false;
    *out = v;
    return true;
}

// 回复是不是错误：RESP 错误回复一定以 '-' 开头。
// 出错的命令不能写进 AOF —— 重放时它还会再错一次，而且不该改变数据。
inline bool isErrorReply(const RespWriter& out) {
    return !out.str().empty() && out.str()[0] == '-';
}

// 类型不对的统一回复（Redis 原文）
constexpr char kWrongType[] =
    "WRONGTYPE Operation against a key holding the wrong kind of value";

// 读命令专用：取 key 的对象并校验类型。
// 不存在 -> 回 nil（GET/HGET 的语义）；类型不对 -> 回 WRONGTYPE。
// 两种情况都已经把回复写好了，调用方拿到 nullptr 直接 return 即可。
// 注意：写命令（HDEL/HSET）不能用它 —— 它们"key 不存在"时要回 :0 / 创建，不是 nil。
inline Object* lookupObject(Store& store, RespWriter& out,
                            const std::string& key, ObjType want) {
    Object* obj = store.get(key);
    if (obj == nullptr) {
        out.nullBulk();
        return nullptr;
    }
    if (obj->type() != want) {
        out.error(kWrongType);
        return nullptr;
    }
    return obj;
}

}  // namespace mini_redis
