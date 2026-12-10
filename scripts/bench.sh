#!/usr/bin/env bash
# mini-redis 压测：同一套 redis-benchmark 参数分别打 mini-redis 和参考实现（Valkey/Redis）。
#
# 用法（务必用 Release 构建）：
#   BIN=./build-rel/mini_redis bash scripts/bench.sh
#   N=200000 C=100 RUNS=5 BIN=./build-rel/mini_redis bash scripts/bench.sh
#
# 可调参数（环境变量）：
#   BIN        被测二进制（默认 ./build-rel/mini_redis）
#   N          每个场景的请求数（默认 100000）
#   C          并发连接数（默认 50）
#   PIPE       流水线层数（默认 16）
#   RUNS       每个测量重复几次取中位数（默认 3）
#   KEYSPACE   -r 的键空间（默认 100000；设 0 = 只用同一个 key，测纯协议开销）
#   MINI_AOF   mini-redis 的 AOF 路径（默认临时文件；/dev/null = 不计磁盘成本）
#   REF_AOF    参考实现的 appendonly（yes/no，默认 yes，两边都开才公平）
#   MINI_PORT / REF_PORT  端口（默认自动挑空闲端口）
set -uo pipefail

BIN="${BIN:-./build-rel/mini_redis}"
N="${N:-100000}"
C="${C:-50}"
PIPE="${PIPE:-16}"
RUNS="${RUNS:-3}"
KEYSPACE="${KEYSPACE:-100000}"
REF_AOF="${REF_AOF:-yes}"

[[ -x "$BIN" ]] || { echo "找不到可执行文件: $BIN（先 cmake -B build-rel -DCMAKE_BUILD_TYPE=Release）"; exit 1; }
command -v redis-benchmark >/dev/null || { echo "找不到 redis-benchmark"; exit 1; }

# 注意：BSD/macOS 的 mktemp 要求模板以 XXXXXX 结尾，所以后缀不能跟在 X 后面
AOF="$(mktemp -t mr-bench.XXXXXX)"
MINI_LOG="$(mktemp -t mr-bench-log.XXXXXX)"
VK_DIR="$(mktemp -d -t mr-bench-vk.XXXXXX)"
TMPD="$(mktemp -d -t mr-bench-out.XXXXXX)"
MINI_PID=""
REF_PID=""

cleanup() {
    [[ -n "$MINI_PID" ]] && kill -9 "$MINI_PID" 2>/dev/null
    [[ -n "$REF_PID" ]] && kill -9 "$REF_PID" 2>/dev/null
    rm -f "$AOF" "$MINI_LOG"
    rm -rf "$VK_DIR" "$TMPD"
}
trap cleanup EXIT

port_free() { ! (exec 3<>"/dev/tcp/127.0.0.1/$1") 2>/dev/null; }

pick_port() {
    local p
    for _ in $(seq 1 80); do
        p=$(( (RANDOM % 20000) + 20000 ))
        if port_free "$p"; then echo "$p"; return 0; fi
    done
    return 1
}

MINI_PORT="${MINI_PORT:-$(pick_port)}"
REF_PORT="${REF_PORT:-$(pick_port)}"
[[ -n "$MINI_PORT" && -n "$REF_PORT" && "$MINI_PORT" != "$REF_PORT" ]] || {
    echo "挑不到空闲端口，请手动指定 MINI_PORT / REF_PORT"; exit 1; }

# ---------------------------------------------------------------- 启动

echo "== 启动 mini-redis (port=$MINI_PORT) =="
MINI_AOF="${MINI_AOF:-$AOF}"
[[ "$MINI_AOF" == "$AOF" ]] || : > "$MINI_AOF"
"$BIN" "$MINI_PORT" "$MINI_AOF" >"$MINI_LOG" 2>&1 &
MINI_PID=$!

# 不只等端口：还要确认"是我们这个进程在监听"（端口被占时新进程会直接退出）
mini_ready=0
for _ in $(seq 1 80); do
    if ! kill -0 "$MINI_PID" 2>/dev/null; then
        echo "mini-redis 启动后立刻退出，日志："; cat "$MINI_LOG"; exit 1
    fi
    if grep -q "listening on 127.0.0.1:$MINI_PORT" "$MINI_LOG"; then mini_ready=1; break; fi
    sleep 0.1
done
if [[ "$mini_ready" -ne 1 ]]; then
    echo "mini-redis 没能在 $MINI_PORT 上监听，日志："; cat "$MINI_LOG"; exit 1
fi

REF_BIN=""
if command -v valkey-server >/dev/null 2>&1; then REF_BIN="valkey-server"
elif command -v redis-server >/dev/null 2>&1; then REF_BIN="redis-server"
else echo "找不到 valkey-server / redis-server"; exit 1; fi

echo "== 启动参考实现 $REF_BIN (port=$REF_PORT, appendonly=$REF_AOF) =="
"$REF_BIN" --port "$REF_PORT" --save '' --appendonly "$REF_AOF" --dir "$VK_DIR" \
    --logfile "$VK_DIR/ref.log" > /dev/null 2>&1 &
REF_PID=$!
ref_ready=0
for _ in $(seq 1 80); do
    if ! kill -0 "$REF_PID" 2>/dev/null; then
        echo "参考实现启动失败："; cat "$VK_DIR/ref.log" 2>/dev/null; exit 1
    fi
    if port_free "$REF_PORT"; then sleep 0.1; else ref_ready=1; break; fi
done
[[ "$ref_ready" -eq 1 ]] || { echo "参考实现没监听 $REF_PORT"; cat "$VK_DIR/ref.log" 2>/dev/null; exit 1; }

# ---------------------------------------------------------------- 解析

median() { sort -n | awk '{a[NR]=$1} END{if(NR==0) print "?"; else if(NR%2) print a[(NR+1)/2]; else printf "%.2f\n", (a[NR/2]+a[NR/2+1])/2}'; }

parse_rps() {
    local out=$1 v
    v=$(printf '%s\n' "$out" | grep 'throughput summary' | tail -1 | awk '{print $3}')
    if [[ -z "$v" ]]; then
        v=$(printf '%s\n' "$out" | grep -m1 'requests per second' | awk '{print $2}')
    fi
    printf '%s' "${v:-?}"
}

parse_p99() {
    # latency summary 的列顺序：avg min p50 p95 p99 p99.9 max  ->  p99 是第 5 个
    local out=$1 v
    v=$(printf '%s\n' "$out" | grep -A2 'latency summary' | tail -1 | awk '{print $5}')
    if [[ -z "$v" ]] || ! [[ "$v" =~ ^[0-9]+(\.[0-9]+)?$ ]]; then
        # 老版本没有 latency summary：退化成"第一个 >=99% 的累计分位点"（略保守）
        v=$(printf '%s\n' "$out" | grep -E '^ *99\.[0-9]+% <=' | head -1 | awk '{print $3}')
    fi
    printf '%s' "${v:-?}"
}

bench_one() {  # $1=port $2=cmd $3=n $4=conns $5=pipe -> "rps|p99"（RUNS 次中位数）
    local port=$1 cmd=$2 n=$3 conns=$4 pipe=$5
    local rpsf="$TMPD/rps.$$.$cmd.$port" p99f="$TMPD/p99.$$.$cmd.$port"
    : > "$rpsf"; : > "$p99f"

    local r out rps p99 rflag=()
    [[ "$KEYSPACE" != "0" ]] && rflag=(-r "$KEYSPACE")
    for r in $(seq 1 "$RUNS"); do
        out=$(redis-benchmark -h 127.0.0.1 -p "$port" -n "$n" -c "$conns" -P "$pipe" \
              "${rflag[@]}" -t "$cmd" 2>&1)
        rps=$(parse_rps "$out")
        p99=$(parse_p99 "$out")
        [[ "$rps" == "?" ]] || echo "$rps" >> "$rpsf"
        [[ "$p99" == "?" ]] || echo "$p99" >> "$p99f"
    done

    printf '%s|%s' "$(median < "$rpsf")" "$(median < "$p99f")"
}

run_scenario() {
    local title=$1 n=$2 conns=$3 pipe=$4
    printf '\n### %s（-n %s -c %s -P %s，每组 %s 次取中位数）\n' "$title" "$n" "$conns" "$pipe" "$RUNS"
    printf '%-12s %14s %10s %14s %10s %10s\n' "命令" "mini rps" "mini p99" "ref rps" "ref p99" "ref/mini"
    printf '%s\n' "----------------------------------------------------------------------------------"

    local cmd a b a_rps a_p99 b_rps b_p99 ratio
    for cmd in ping_mbulk set get; do
        a=$(bench_one "$MINI_PORT" "$cmd" "$n" "$conns" "$pipe"); a_rps=${a%%|*}; a_p99=${a##*|}
        b=$(bench_one "$REF_PORT" "$cmd" "$n" "$conns" "$pipe");  b_rps=${b%%|*}; b_p99=${b##*|}
        ratio=$(awk -v x="${b_rps:-0}" -v y="${a_rps:-0}" 'BEGIN{ if (y+0>0) printf "%.2fx", x/y; else print "-" }')
        printf '%-12s %14s %10s %14s %10s %10s\n' "$cmd" "$a_rps" "$a_p99" "$b_rps" "$b_p99" "$ratio"
    done
}

# 预热：每个命令先跑一小轮，吞掉冷启动
echo "== 预热 =="
for port in "$MINI_PORT" "$REF_PORT"; do
    for cmd in ping_mbulk set get; do
        redis-benchmark -h 127.0.0.1 -p "$port" -n 2000 -c 10 -r "$KEYSPACE" -t "$cmd" > /dev/null 2>&1
    done
done
echo "   完成"

echo
echo "== 配置 =="
echo "  mini-redis : $BIN"
echo "  AOF        : $MINI_AOF（everysec）"
echo "  参考实现   : $REF_BIN, appendonly=$REF_AOF"
echo "  -r 键空间  : $KEYSPACE（0 = 固定 key，只测协议开销）"

run_scenario "无流水线" "$N" "$C" 1
run_scenario "单连接" "$N" 1 1
run_scenario "流水线" "$((N * 2))" "$C" "$PIPE"

printf '\n说明: ref/mini = 参考实现 rps / mini rps；小于 1 表示 mini-redis 更快。\n'
printf '提示: mini-redis 没实现 CONFIG，redis-benchmark 会打 "Could not fetch server CONFIG"，忽略即可。\n'
