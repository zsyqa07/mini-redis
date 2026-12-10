#!/usr/bin/env python3
"""mini-redis 差分测试。

把同一串命令分别打到 mini-redis 和真 Redis/Valkey，逐字节比对 RESP 回复。

用法：
    # 先起两个服务：mini-redis 在 6380，真 Valkey 在 6379
    python3 scripts/diff_test.py
    python3 scripts/diff_test.py --a 127.0.0.1:6380 --b 127.0.0.1:6379 --verbose

退出码：0 = 没有非预期差异；1 = 有（就是回归）。

注意：脚本用 dt<pid>: 前缀的 key，但不会清理（mini-redis 还没实现 FLUSHDB）。
      建议对"干净的两个实例"跑：mini-redis 用临时 AOF 启动，valkey 用空目录。
"""

import argparse
import os
import socket
import sys


# ---------------------------------------------------------------- RESP 编解码

def encode_command(args):
    """把一条命令编码成 RESP 数组。args 里可以有 str 或 bytes。"""
    out = [b"*%d\r\n" % len(args)]
    for a in args:
        raw = a if isinstance(a, bytes) else str(a).encode()
        out.append(b"$%d\r\n" % len(raw))
        out.append(raw)
        out.append(b"\r\n")
    return b"".join(out)


def read_reply(rfile):
    """从 socket 文件对象读一条完整回复，返回原始字节（含类型前缀和 CRLF）。"""
    line = rfile.readline()
    if not line:
        raise EOFError("对端关闭连接")
    prefix = line[:1]
    body = line[1:-2]

    if prefix in (b"+", b"-", b":"):
        return line
    if prefix == b"$":
        n = int(body)
        if n == -1:
            return line
        return line + rfile.read(n + 2)
    if prefix == b"*":
        n = int(body)
        if n == -1:
            return line
        return line + b"".join(read_reply(rfile) for _ in range(n))
    raise ValueError("无法识别的回复类型: %r" % line)


class Conn:
    def __init__(self, hostport):
        host, _, port = hostport.partition(":")
        self.sock = socket.create_connection((host, int(port)), timeout=5)
        self.rfile = self.sock.makefile("rb")

    def cmd(self, *args):
        self.sock.sendall(encode_command(args))
        return read_reply(self.rfile)

    def close(self):
        try:
            self.rfile.close()
            self.sock.close()
        except OSError:
            pass


# ---------------------------------------------------------------- 用例

def build_strict_cases(p):
    """必须逐字节一致的一批命令。p 是本次运行的 key 前缀。"""
    def k(name):
        return p + name

    return [
        # ---- 连接/基础 ----
        ("PING",),
        ("PING", "hello"),
        ("ECHO", "hello"),
        ("ECHO", ""),
        ("ECHO", "带中文和\r\n换行"),
        ("ECHO", b"a\x00b"),

        # ---- string ----
        ("SET", k("s1"), "v"),
        ("GET", k("s1")),
        ("GET", k("nosuch")),
        ("SET", k("s1"), "v2"),
        ("GET", k("s1")),
        ("SET", k("s1"), ""),
        ("GET", k("s1")),
        ("SET", k("s2"), b"bin\x00ary"),
        ("GET", k("s2")),
        ("EXISTS", k("s1")),
        ("EXISTS", k("s1"), k("s2"), k("nosuch")),
        ("EXISTS", k("s1"), k("s1")),
        ("DEL", k("nosuch")),
        ("DEL", k("s1"), k("s2"), k("nosuch")),
        ("GET", k("s1")),

        # ---- 过期 ----
        ("SET", k("e1"), "v"),
        ("TTL", k("e1")),
        ("TTL", k("nosuch")),
        ("EXPIRE", k("e1"), "100"),
        ("TTL", k("e1")),
        ("PERSIST", k("e1")),
        ("TTL", k("e1")),
        ("PERSIST", k("e1")),
        ("EXPIRE", k("nosuch"), "100"),
        ("EXPIRE", k("e1"), "abc"),
        ("EXPIRE", k("e1"), "99999999999999999"),
        ("EXPIRE", k("e1"), "0"),
        ("EXISTS", k("e1")),

        # ---- hash ----
        ("HSET", k("h"), "f1", "v1"),
        ("HSET", k("h"), "f1", "v1b"),
        ("HSET", k("h"), "f2", "v2", "f3", "v3"),
        ("HGET", k("h"), "f1"),
        ("HGET", k("h"), "nosuch"),
        ("HGET", k("nosuch"), "f"),
        ("HSET", k("h"), "a", "1", "b"),
        ("HDEL", k("h"), "f3"),
        ("HDEL", k("h"), "nosuch"),
        ("HDEL", k("nosuch"), "f"),

        # ---- list ----
        ("LPUSH", k("l"), "a"),
        ("LPUSH", k("l"), "b", "c"),
        ("RPUSH", k("l"), "d", "e"),
        ("LRANGE", k("l"), "0", "-1"),
        ("LRANGE", k("l"), "0", "1"),
        ("LRANGE", k("l"), "-2", "-1"),
        ("LRANGE", k("l"), "0", "100"),
        ("LRANGE", k("l"), "5", "10"),
        ("LRANGE", k("l"), "2", "1"),
        ("LRANGE", k("nosuch"), "0", "-1"),
        ("LLEN", k("l")),
        ("LLEN", k("nosuch")),

        # ---- zset ----
        ("ZADD", k("z"), "1", "a", "2", "b", "3", "c"),
        ("ZADD", k("z"), "2", "a"),
        ("ZADD", k("z"), "5", "t1", "5", "t2", "5", "t3"),
        ("ZSCORE", k("z"), "a"),
        ("ZSCORE", k("z"), "nosuch"),
        ("ZSCORE", k("nosuch"), "a"),
        ("ZCARD", k("z")),
        ("ZCARD", k("nosuch")),
        ("ZRANGE", k("z"), "0", "-1"),
        ("ZRANGE", k("z"), "0", "-1", "WITHSCORES"),
        ("ZREVRANGE", k("z"), "0", "-1"),
        ("ZREVRANGE", k("z"), "0", "2", "WITHSCORES"),
        ("ZRANGE", k("z"), "-2", "-1"),
        ("ZRANGE", k("nosuch"), "0", "-1"),
        ("ZRANK", k("z"), "a"),
        ("ZRANK", k("z"), "nosuch"),
        ("ZRANK", k("nosuch"), "a"),
        ("ZREVRANK", k("z"), "a"),
        ("ZADD", k("z"), "abc", "m"),
        ("ZADD", k("z"), "1", "a", "2"),
        ("ZRANGE", k("z"), "0", "-1", "badopt"),

        # ---- 分数格式 ----
        ("ZADD", k("fmt"), "3.0", "a"),
        ("ZADD", k("fmt"), "0.1", "b"),
        ("ZADD", k("fmt"), "1e-5", "c"),
        ("ZADD", k("fmt"), "1e-7", "d"),
        ("ZADD", k("fmt"), "1e17", "e"),
        ("ZADD", k("fmt"), "inf", "f"),
        ("ZADD", k("fmt"), "-inf", "g"),
        ("ZADD", k("fmt"), "-0", "h"),
        ("ZRANGE", k("fmt"), "0", "-1", "WITHSCORES"),

        # ---- 类型冲突 ----
        ("SET", k("str"), "v"),
        ("GET", k("h")),
        ("HGET", k("str"), "f"),
        ("HSET", k("str"), "f", "v"),
        ("LPUSH", k("str"), "x"),
        ("LRANGE", k("str"), "0", "-1"),
        ("ZADD", k("str"), "1", "a"),
        ("ZSCORE", k("str"), "a"),
        ("ZRANGE", k("str"), "0", "-1"),

        # ---- 参数个数 ----
        ("GET",),
        ("SET", k("x")),
        ("HSET", k("h2")),
        ("LPUSH", k("l2")),
        ("LRANGE", k("l"), "0"),
        ("ZADD", k("z2"), "1"),
        ("ZRANGE", k("z"), "0"),
        ("EXPIRE", k("x")),
        ("TTL",),
        ("PERSIST",),
        ("DBSIZE",),
        ("DBSIZE", "x"),

        # ---- 命令名大小写 ----
        ("set", k("ci"), "v"),
        ("GeT", k("ci")),
        ("zAdD", k("cz"), "1", "m"),
        ("zScOrE", k("cz"), "m"),
    ]


def build_known_cases(p):
    """已知且接受的不一致。返回 [(命令, 原因)]，不会被判为失败。"""
    def k(name):
        return p + name

    return [
        (("SET", k("kd1"), "v", "EX", "10"), "SET 的 EX/PX/NX/XX 选项未实现（见 docs/known-differences.md）"),
        (("TTL", k("kd1")), "上一条的连带结果"),
        (("SET", k("kd2"), "v", "EX", "abc"), "同上：选项没解析，就没机会报参数错"),
        (("SET", k("kd3"), "v", "extra"), "多余参数：我们报 arity 错，真 Redis 报 syntax error"),
        (("NOSUCHCOMMAND",), "未知命令的错误文案简化了"),
    ]


# ---------------------------------------------------------------- 主流程

def show(raw, limit=140):
    s = repr(raw)
    return s if len(s) <= limit else s[: limit - 3] + "..."


def main():
    ap = argparse.ArgumentParser(description="mini-redis 差分测试")
    ap.add_argument("--a", default="127.0.0.1:6380", help="mini-redis 地址")
    ap.add_argument("--b", default="127.0.0.1:6379", help="真 Redis/Valkey 地址")
    ap.add_argument("--verbose", action="store_true", help="把通过的命令也打出来")
    args = ap.parse_args()

    prefix = "dt%d:" % os.getpid()

    a = Conn(args.a)
    b = Conn(args.b)

    strict = build_strict_cases(prefix)
    known = build_known_cases(prefix)

    passed = failed = 0
    failures = []

    print("== 严格比对：%d 条命令 ==" % len(strict))
    for case in strict:
        ra = a.cmd(*case)
        rb = b.cmd(*case)
        if ra == rb:
            passed += 1
            if args.verbose:
                print("  ok   %-46s %s" % (" ".join(map(str, case)), show(ra)))
        else:
            failed += 1
            failures.append((case, ra, rb))
            print("  DIFF %-46s" % " ".join(map(str, case)))
            print("        mini : %s" % show(ra))
            print("        redis: %s" % show(rb))

    print()
    print("== 已知差异：%d 条（不计失败，只确认它们还在预期之内）==" % len(known))
    known_same = 0
    for case, reason in known:
        ra = a.cmd(*case)
        rb = b.cmd(*case)
        if ra == rb:
            known_same += 1
            print("  !!  %-46s 现在一致了，可以从已知列表里删掉" % " ".join(map(str, case)))
        else:
            print("  已知 %-45s %s" % (" ".join(map(str, case)), reason))
            print("        mini : %s" % show(ra))
            print("        redis: %s" % show(rb))

    a.close()
    b.close()

    print()
    print("=" * 70)
    print("严格比对: %d 通过 / %d 不一致（共 %d 条）" % (passed, failed, len(strict)))
    print("已知差异: %d 条（其中 %d 条已经变得一致）" % (len(known), known_same))
    if failures:
        print("结果: 失败（有非预期差异）")
        return 1
    print("结果: 通过")
    return 0


if __name__ == "__main__":
    sys.exit(main())
