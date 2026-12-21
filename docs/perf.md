

# Time Wheel Scheduler Performance Report

## 1. 测试环境

| 项目 | 配置 |
|---|---|
| 操作系统环境 | WSL |
| 编译器 | GCC 13.3.0 |
| 语言标准 | C++17 |
| Release 构建 | `CMAKE_BUILD_TYPE=Release` |
| Sanitizer 构建 | Debug |
| 构建系统 | CMake |
| 线程库 | CMake Threads |
| 单元测试 | GoogleTest |
| Benchmark 任务数 | 100,000 |
| Benchmark Producer 数 | 8 |

原始测试记录未包含以下环境信息：

- WSL 发行版及版本
- Windows 主机型号
- CPU 型号及核心数量
- 内存容量
- Linux 内核版本
- 完整编译器参数
- 测试期间后台负载

## 2. 构建配置

### 2.1 Release

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

### 2.2 ASan + UBSan

```bash
cmake -S . -B build-asan \
  -DCMAKE_BUILD_TYPE=Debug \
  -DTIME_WHEEL_ENABLE_ASAN=ON \
  -DTIME_WHEEL_BUILD_TESTS=ON

cmake --build build-asan -j"$(nproc)"
ctest --test-dir build-asan --output-on-failure
```

Sanitizer 编译参数：

```text
-fsanitize=address,undefined
-fno-omit-frame-pointer
```

## 3. 测试命令

### 3.1 单元测试

Release：

```bash
ctest --test-dir build --output-on-failure
```

ASan + UBSan：

```bash
ctest --test-dir build-asan --output-on-failure
```

### 3.2 Benchmark

取消任务：

```bash
./bin/time_wheel_benchmark --cancel 100000 8
```

调度漂移：

```bash
./bin/time_wheel_benchmark --drift 100000 8
```

队列满策略：

```bash
./bin/time_wheel_benchmark --queue-full 100000 8
```

## 4. 单元测试结果

### 4.1 执行结果

| 构建类型 | 测试结果 | 耗时 |
|---|---:|---:|
| Release | 15/15 Passed | 1.08 sec |
| ASan + UBSan | 15/15 Passed | 1.70 sec |

ASan + UBSan 本轮测试输出未见 Sanitizer 报告。

### 4.2 测试用例

1. `DelayedTaskRuns`
2. `CancelPendingTask`
3. `ConcurrentAddAndCancel`
4. `RepeatingTaskCanBeCancelled`
5. `CallbackExceptionDoesNotStopScheduler`
6. `InvalidCallbackAndDelayRejected`
7. `StartAndStopAreIdempotent`
8. `TaskLimitIsEnforced`
9. `DropNewQueuePolicyCountsDroppedTasks`
10. `DropOldQueuePolicyCountsDroppedTasks`
11. `BlockQueuePolicyAppliesBackpressure`
12. `ConcurrentSubmitDuringStopIsRejectedAfterStop`
13. `DriftPercentilesAreAvailable`
14. `HierarchicalCascadeAndLongDelay`
15. `ImmediateStopDropsQueuedCallbacks`

## 5. Benchmark 原始输出

### 5.1 Cancel 模式

执行命令：

```bash
./bin/time_wheel_benchmark --cancel 100000 8
```

原始输出：

```text
mode=--cancel submitted=100000 producers=8 completed=0 elapsed_ms=1890 submit_ops_per_sec=52910
executed=0 pending=50000 cancelled=50000 drift_avg_ms=0 drift_max_ms=0 drift_p50_ms=0 drift_p90_ms=0 drift_p95_ms=0 drift_p99_ms=0 callback_avg_us=0 callback_max_us=0 queue_length=0 queue_full=0 dropped=0 blocked=0
```

测试配置及结果：

- 提交任务数：100,000。
- Producer 数量：8。
- 每个任务延迟：60,000 ms。
- 偶数索引任务执行取消操作。
- 统计时点 Pending：50,000。
- 统计时点 Cancelled：50,000。
- Executed：0。
- Queue Length：0。

### 5.2 Drift 模式

执行命令：

```bash
./bin/time_wheel_benchmark --drift 100000 8
```

原始输出：

```text
mode=--drift submitted=100000 producers=8 completed=100000 elapsed_ms=427 submit_ops_per_sec=234192
executed=100000 pending=0 cancelled=0 drift_avg_ms=4 drift_max_ms=8 drift_p50_ms=4 drift_p90_ms=6 drift_p95_ms=6 drift_p99_ms=6 callback_avg_us=0 callback_max_us=105 queue_length=0 queue_full=0 dropped=0 blocked=0
```

测试配置及结果：

- 提交任务数：100,000。
- Producer 数量：8。
- 任务延迟：20 ms。
- Tick：5 ms。
- Worker 数量：4。
- 队列上限：`task_count + 1`。
- `collect_drift_samples=true`。
- 回调内容：原子计数。
- Executed：100,000。
- Pending：0。
- Cancelled：0。
- 平均漂移：4 ms。
- 最大漂移：8 ms。
- P50：4 ms。
- P90：6 ms。
- P95：6 ms。
- P99：6 ms。
- 平均回调耗时：0 us。
- 最大回调耗时：105 us。

### 5.3 Queue Full 模式

执行命令：

```bash
./bin/time_wheel_benchmark --queue-full 100000 8
```

原始输出：

```text
mode=--queue-full submitted=100000 producers=8 completed=182 elapsed_ms=865 submit_ops_per_sec=115606
executed=182 pending=0 cancelled=99818 drift_avg_ms=36 drift_max_ms=40 drift_p50_ms=63 drift_p90_ms=63 drift_p95_ms=63 drift_p99_ms=63 callback_avg_us=2155 callback_max_us=2263 queue_length=0 queue_full=99818 dropped=99818 blocked=0
```

测试配置及结果：

- 提交任务数：100,000。
- Producer 数量：8。
- 任务延迟：20 ms。
- Worker 数量：1。
- 队列容量：16。
- 队列策略：`DROP_NEW`。
- 回调执行约 2 ms 的 sleep，再执行计数。
- Executed：182。
- Pending：0。
- Cancelled：99,818。
- 平均漂移：36 ms。
- 最大漂移：40 ms。
- P50：63 ms。
- P90：63 ms。
- P95：63 ms。
- P99：63 ms。
- 平均回调耗时：2,155 us。
- 最大回调耗时：2,263 us。
- Queue Length：0。
- Queue Full：99,818。
- Dropped：99,818。
- Blocked：0。

## 6. Benchmark 指标汇总

| 指标 | Cancel | Drift | Queue Full |
|---|---:|---:|---:|
| submitted | 100000 | 100000 | 100000 |
| producers | 8 | 8 | 8 |
| elapsed_ms | 1890 | 427 | 865 |
| submit_ops_per_sec | 52910 | 234192 | 115606 |
| completed | 0 | 100000 | 182 |
| executed | 0 | 100000 | 182 |
| pending | 50000 | 0 | 0 |
| cancelled | 50000 | 0 | 99818 |
| drift_avg_ms | 0 | 4 | 36 |
| drift_max_ms | 0 | 8 | 40 |
| drift_p50_ms | 0 | 4 | 63 |
| drift_p90_ms | 0 | 6 | 63 |
| drift_p95_ms | 0 | 6 | 63 |
| drift_p99_ms | 0 | 6 | 63 |
| callback_avg_us | 0 | 0 | 2155 |
| callback_max_us | 0 | 105 | 2263 |
| queue_length | 0 | 0 | 0 |
| queue_full | 0 | 0 | 99818 |
| dropped | 0 | 0 | 99818 |
| blocked | 0 | 0 | 0 |

## 7. 指标计算公式

### 7.1 提交速率

```text
submit_ops_per_sec = submitted / elapsed_seconds
```

输出值为整数。
该值为整个 benchmark 周期平均吞吐，不是稳态实时吞吐。

### 7.2 调度漂移

```text
drift_ms = max(actual_start_time - scheduled_exec_time, 0)
```

单位：毫秒。

### 7.3 平均调度漂移

```text
drift_avg_ms = drift_total_ms / drift_sample_count
```

### 7.4 最大调度漂移

```text
drift_max_ms = max(drift_samples)
```

### 7.5 回调平均耗时

```text
callback_avg_us = callback_duration_total_us / callback_count
```

### 7.6 回调最大耗时

```text
callback_max_us = max(callback_duration_us)
```

## 8. 统计口径

### 8.1 调度漂移分位数

`collect_drift_samples=true`：

- 保存原始漂移样本。
- 对样本排序。
- 根据排序结果计算 P50、P90、P95、P99。

`collect_drift_samples=false`：

- 使用 64 桶直方图。
- 根据桶统计估算分位数。

本轮测试模式：

| 模式 | 原始样本采集 | 分位数来源 |
|---|---|---|
| Cancel | 关闭 | 64 桶直方图估算 |
| Drift | 开启 | 原始样本排序 |
| Queue Full | 关闭 | 64 桶直方图估算 |

直方图分位数为桶估算值，样本稀疏、极端负载场景下可能高估分位数，属于统计实现特性，不是调度缺陷。Queue Full 模式中 P50/P90/P95/P99 均为 63 ms，drift_max_ms 为 40 ms，两者统计口径不同。

### 8.2 计数指标

- `submitted`：提交任务数。
- `completed`：Benchmark 输出的完成数。
- `executed`：已执行任务数。
- `pending`：统计时点 Pending 任务数。
- `cancelled`：已取消任务数。
- `queue_length`：统计时点回调队列长度。
- `queue_full`：队列满次数。
- `dropped`：丢弃任务数。
- `blocked`：阻塞入队计数。

### 8.3 单位

| 指标 | 单位 |
|---|---|
| elapsed | ms |
| submit rate | ops/s |
| drift | ms |
| callback duration | us |
| queue length | task |
| queue_full | count |
| dropped | task |
| blocked | count |

## 9. 测试范围限制

- 测试环境为 WSL。
- 未记录 WSL 发行版及版本。
- 未记录 Windows 主机型号、CPU 型号、核心数量及内存容量。
- 未记录 Linux 内核版本。
- 未记录完整编译参数。
- 未记录测试期间后台负载。
- Benchmark 每种模式提供一组记录。
- 未提供多轮测试统计、置信区间。
- 未记录 CPU 利用率。
- 未记录上下文切换次数。
- 未记录内存峰值。
- 未记录锁等待时间。
- 未提供性能 Profile。
- 未提供裸机 Linux 对照数据。
- 未提供生产集群数据。
- DROP_OLD 和 BLOCK 没有独立 Benchmark 数据。
- 本轮 Drift 模式使用轻量原子计数回调。
- 本轮 Queue Full 模式使用单 Worker、容量 16、DROP_NEW 配置。

