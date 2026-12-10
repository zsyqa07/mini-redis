#!/usr/bin/env bash
# mini-redis 冒烟测试
# 覆盖单元测试抓不到的部分：main.cpp 里的"接线"（定时器、AOF 落盘条件）。
# 用法：
#   bash scripts/smoke.sh
#   BIN=./build/mini_redis PORT=6399 bash scripts/smoke.sh
set -uo pipefail

BIN="${BIN:-./build/mini_redis}"
PORT="${PORT:-6399}"
# 模板必须以 XXXXXX 结尾（BSD/macOS 的 mktemp 要求），后缀不能跟在 X 后面
AOF="$(mktemp -t mr-smoke-aof.XXXXXX)"
LOG="$(mktemp -t mr-smoke-log.XXXXXX)"
SRV_PID=""
FAILED=0

cleanup() {
    stop_server
    rm -f "$AOF" "$LOG"
}
trap cleanup EXIT

green() { printf '\033[32m%s\033[0m\n' "$*"; }
red()   { printf '\033[31m%s\033[0m\n' "$*"; }
pass()  { green "  PASS  $1"; }
fail()  { red   "  FAIL  $1"; FAILED=$((FAILED + 1)); }

expect_eq() {
    local desc="$1" want="$2" got="$3"
    if [[ "$want" == "$got" ]]; then pass "$desc"
    else fail "$desc（期望 [$want]，实际 [$got]）"; fi
}

cli() { redis-cli -p "$PORT" --raw "$@"; }
aof_cmds() { grep -a -c '^\*' "$AOF" 2>/dev/null || echo 0; }

stop_server() {
    if [[ -n "$SRV_PID" ]] && kill -0 "$SRV_PID" 2>/dev/null; then
        kill -9 "$SRV_PID" 2>/dev/null
        wait "$SRV_PID" 2>/dev/null
    fi
    SRV_PID=""
}

start_server() {
    if [[ "${1:-fresh}" == "fresh" ]]; then
        rm -f "$AOF"
    fi
    "$BIN" "$PORT" "$AOF" >"$LOG" 2>&1 &
    SRV_PID=$!
    for _ in $(seq 1 50); do
        if (exec 3<>"/dev/tcp/127.0.0.1/$PORT") 2>/dev/null; then exec 3>&-; return 0; fi
        sleep 0.1
    done
    red "服务端启动失败，日志如下："
    cat "$LOG"
    exit 1
}

echo "== 启动 $BIN (port=$PORT) =="
start_server
head -1 "$LOG"

echo
echo "== 1. 基本连通 =="
expect_eq "PING -> PONG" "PONG" "$(cli ping)"
cli set k v >/dev/null
expect_eq "SET/GET" "v" "$(cli get k)"
expect_eq "写完 1 条，AOF 有 1 条" "1" "$(aof_cmds)"

echo
echo "== 2. AOF 落盘条件 =="
cli get k >/dev/null
expect_eq "读命令不进 AOF" "1" "$(aof_cmds)"

cli expire k 100 >/dev/null
expect_eq "EXPIRE 后 AOF 有 2 条" "2" "$(aof_cmds)"
expect_eq "AOF 里没有 EXPIRE 原文" "0" "$(grep -a -c '^EXPIRE' "$AOF" || true)"
expect_eq "AOF 里有 PEXPIREAT" "1" "$(grep -a -c '^PEXPIREAT' "$AOF" || true)"

cli del nokey >/dev/null
expect_eq "DEL 不存在的 key 不进 AOF" "2" "$(aof_cmds)"

expect_eq "WRONGTYPE 回错" \
    "WRONGTYPE Operation against a key holding the wrong kind of value" \
    "$(cli hget k f 2>&1)"
expect_eq "错误命令不进 AOF" "2" "$(aof_cmds)"

echo
echo "== 3. 定期删除（100 个 1 秒 TTL 的 key）=="
# 一次性用管道发完：100 次 redis-cli 进程启动要 1~4 秒，
# 比 1 秒的 TTL 还长，会导致"设置过程中前面几个 key 就已经过期"——
# 那就不是在测定期删除，而是在测进程启动速度。
{
    for i in $(seq -w 0 99); do
        echo "SET e$i v"
        echo "EXPIRE e$i 1"
    done
} | cli >/dev/null
expect_eq "设置后 DBSIZE（100 + k）" "101" "$(cli dbsize)"
sleep 2.5
expect_eq "2.5 秒后 DBSIZE（只剩 k）" "1" "$(cli dbsize)"

echo
echo "== 4. 重放：kill -9 之后数据还在 =="
cli set persist_me 42 >/dev/null
cli hset ph f v >/dev/null
cli zadd pz 7 成员 >/dev/null
stop_server                       # kill -9，模拟宕机
start_server keep                 # 同一个 AOF 文件重启

if grep -q '从 AOF 重放' "$LOG"; then pass "启动时报告了重放"; else fail "启动日志里没有重放信息"; fi
expect_eq "重启后 GET persist_me" "42" "$(cli get persist_me)"
expect_eq "重启后 HGET ph f" "v" "$(cli hget ph f)"
expect_eq "重启后 ZSCORE pz 成员" "7" "$(cli zscore pz 成员)"
expect_eq "已过期的 key 不会复活" "0" "$(cli exists e00)"

echo
echo "== 5. AOF 重写 =="
before=$(aof_cmds)
cli bgrewriteaof >/dev/null
after=$(aof_cmds)
if [[ "$after" -lt "$before" ]]; then
    pass "重写后命令数下降（$before -> $after）"
else
    fail "重写后命令数没下降（$before -> $after）"
fi

# 重写之后再写一条：验证 rename 之后 fd 真的重开了（否则这条会写进已删除的 inode）
cli set after_rewrite yes >/dev/null
stop_server
start_server keep
expect_eq "重写后新写入的命令也能重放" "yes" "$(cli get after_rewrite)"
expect_eq "重写后老数据还在" "42" "$(cli get persist_me)"
expect_eq "重写后 hash 还在" "v" "$(cli hget ph f)"


echo
if [[ "$FAILED" -eq 0 ]]; then
    green "全部通过"
    exit 0
else
    red "失败 $FAILED 项"
    exit 1
fi
