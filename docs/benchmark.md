# 压测结果

[fr07@fr mini-redis]$ BIN=./build-rel/mini_redis bash scripts/bench.sh
== 启动 mini-redis (port=30446) ==
== 启动参考实现 valkey-server (port=30162, appendonly=yes) ==
== 预热 ==
   完成

== 配置 ==
  mini-redis : ./build-rel/mini_redis
  AOF        : /tmp/mr-bench.TZC2px（everysec）
  参考实现   : valkey-server, appendonly=yes
  -r 键空间  : 100000（0 = 固定 key，只测协议开销）

### 无流水线（-n 100000 -c 50 -P 1，每组 3 次取中位数）
命令             mini rps   mini p99        ref rps    ref p99   ref/mini
----------------------------------------------------------------------------------
ping_mbulk         67249.50      0.455       70224.72      0.559      1.04x
set                70372.98      0.431       71787.51      0.479      1.02x
get                67340.07      0.447       72098.05      0.423      1.07x

### 单连接（-n 100000 -c 1 -P 1，每组 3 次取中位数）
命令             mini rps   mini p99        ref rps    ref p99   ref/mini
----------------------------------------------------------------------------------
ping_mbulk         36737.70      0.031       32020.49      0.039      0.87x
set                31887.76      0.039       28409.09      0.047      0.89x
get                35236.08      0.039       30450.67      0.039      0.86x

### 流水线（-n 200000 -c 50 -P 16，每组 3 次取中位数）
命令             mini rps   mini p99        ref rps    ref p99   ref/mini
----------------------------------------------------------------------------------
ping_mbulk        146092.05     10.639     1098901.12      0.847      7.52x
set                95556.62     16.191      660066.00      1.479      6.91x
get               136425.66     11.375      938967.12      1.047      6.88x

说明: ref/mini = 参考实现 rps / mini rps；小于 1 表示 mini-redis 更快。
提示: mini-redis 没实现 CONFIG，redis-benchmark 会打 "Could not fetch server CONFIG"，忽略即可。



## 环境

| 项 | 值 |
|---|---|
| CPU | AMD Ryzen 7 7735H（8C/16T） |
| 内核 | 7.3.7-zen1-1-zen |
| 架构 | x86_64 |
| 编译器 | g++ 16.2.1 |
| mini-redis | Release (`-O2`)，单线程 epoll，AOF everysec（写临时文件） |
| 参考实现 | Valkey 9.2.1，`--appendonly yes`（与 mini-redis 对等） |
| 工具 | valkey-benchmark 9.2.1 |
| 日期 | 2026-12-08 |



## 方法

```bash
cmake -B build-rel -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build-rel -j
BIN=./build-rel/mini_redis bash scripts/bench.sh




每个测量跑 3 次取中位数（单次抖动能到 10%）
先预热（每个命令 2000 次），避免第一个场景吃冷启动
两边都开 AOF，都用 -r 100000 随机键（不触发字典增长的话等于没测存储）
端口自动挑空闲端口，并校验"是本次启动的进程在监听"（防止测到残留实例）
