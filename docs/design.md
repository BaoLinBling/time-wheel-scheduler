

# Time Wheel Scheduler Design

## 1. 系统定位

`time-wheel-scheduler` 是基于 C++17 的分层时间轮调度器，提供延迟任务、周期任务、任务取消、回调线程池、队列容量控制、生命周期管理和运行指标。

核心模块：

- `HierarchicalTimeWheel`：分层时间轮。
- `Task`：任务对象及任务状态。
- `Scheduler`：任务调度、回调投递、线程管理和生命周期控制。
- `Logger`：日志输出。
- `TimeUtil`：系统时钟与单调时钟工具。

## 2. 设计约束

### 2.1 时间约束

- 调度核心使用 `std::chrono::steady_clock`。
- `system_clock` 用于系统时间获取。
- 时间轮以 `tick_ms` 作为基础刻度。
- 任务执行时间转换为相对于时间轮 epoch 的 tick。
- `deadline_tick` 向上取整。
- `deadline_tick` 至少为 `current_tick + 1`。

### 2.2 任务约束

- 任务由唯一任务 ID 标识。
- 任务状态包括 `pending`、`running`、`cancelled`。
- Pending 任务支持取消。
- Running 回调不支持强制终止。
- 周期任务按原计划执行时间推进。
- 调度器维护任务数量上限。
- 任务提交必须提供有效回调和合法延迟参数。

### 2.3 并发约束

- 调度线程与 Worker 线程池分离。
- Worker 数量可配置，受上限约束。
- 任务共享状态由互斥锁保护。
- 任务状态通过原子变量管理。
- 回调执行边界捕获异常。
- Stop 流程与任务提交、任务执行同步。

### 2.4 容量约束

- `max_tasks` 控制调度器跟踪的任务对象数量。
- `max_queue_size` 控制待执行回调队列容量。
- `callback_threads` 控制 Worker 线程数量。
- `max_callback_threads` 限制 Worker 线程数量上限。

上述配置不构成进程整体内存占用的绝对上限。

## 2.5 设计取舍
- 分层时间轮：目标 O(1) 任务插入与到期扫描，放弃最小堆的全局有序。
- 调度线程与 Worker 分离：调度线程仅推进时间、收集到期任务，业务回调交给 Worker，防止回调阻塞时间推进。
- 任务取消不保证从所有容器立即移除：延迟清理，降低高频取消场景锁竞争。
- 队列策略三选一：BLOCK / DROP_NEW / DROP_OLD，由业务按需选择。

## 3. 配置模型

### 3.1 TimeWheelConfig

| 配置项 | 默认值 | 含义 |
|---|---:|---|
| `tick_ms` | 1000 | 时间轮基础刻度，单位毫秒 |
| `wheel_sizes` | `{60, 60, 24}` | 各层时间轮槽位数量 |

构造校验：

- `tick_ms` 不为零。
- 时间轮层级非空。
- 每层容量至少为 2。
- 层级容量乘积不发生整数溢出。

### 3.2 SchedulerConfig

| 配置项 | 默认值 | 含义 |
|---|---:|---|
| `callback_threads` | 2 | Worker 线程数量 |
| `max_callback_threads` | 64 | Worker 线程数量上限 |
| `max_queue_size` | 4096 | 回调队列容量 |
| `queue_full_policy` | `DROP_NEW` | 队列满策略 |
| `max_tasks` | 1000000 | 任务数量上限 |
| `collect_drift_samples` | `false` | 是否采集原始漂移样本 |

配置校验：

- `callback_threads` 大于 0。
- `max_callback_threads` 大于 0。
- `callback_threads` 不超过 `max_callback_threads`。
- `max_queue_size` 为正数。
- 其他配置遵循对应类型及时间轮构造约束。

## 4. 模块设计

### 4.1 Task

文件：

```text
include/task/task.h
```

任务对象保存以下信息：

| 字段 | 含义 |
|---|---|
| `task_id` | 任务 ID |
| `exec_ms` | 计划执行时间 |
| `interval_ms` | 周期任务执行间隔 |
| `cb` | 任务回调 |
| `status` | 原子任务状态 |
| `deadline_tick` | 时间轮截止 tick |

任务状态：

```cpp
enum class TaskStatus {
    pending,
    running,
    cancelled
};
```

任务类型：

- `interval_ms == 0`：一次性任务。
- `interval_ms > 0`：周期任务。

### 4.2 HierarchicalTimeWheel

文件：

```text
include/time_wheel/time_wheel.h
src/time_wheel/time_wheel.cpp
```

核心成员：

- `wheels_`：多层时间轮槽位。
- `overflow_`：超出时间轮覆盖范围的任务映射。
- `expired_`：当前 tick 到期任务集合。
- `current_tick_`：当前时间轮 tick。
- `epoch_ms_`：时间轮起始时间。

时间轮提供：

- 任务放置。
- 到期任务收集。
- 层级级联。
- 超长延迟任务管理。
- 时间推进。

任务放置规则：

1. 根据任务执行时间计算相对 tick。
2. 计算任务与当前 tick 的距离。
3. 根据时间距离选择对应层级和槽位。
4. 超出时间轮最大覆盖范围的任务进入 `overflow_`。
5. 任务到期后进入 `expired_`。

当任务距离达到或超过 `max_range_ticks()` 时，任务进入 `overflow_`。
每一轮时间轮推进时扫描 overflow_，将落入可调度范围的任务放回正常槽位。

`cascade()` 执行高层槽位向低层槽位的级联放置。

`tick(now_ms)` 根据目标 tick 推进时间轮，使用循环逐 tick 追赶目标时间。

### 4.3 Scheduler

文件：

```text
include/scheduler/scheduler.h
src/scheduler/scheduler.cpp
```

核心职责：

- 任务提交。
- 任务取消。
- 任务状态查询。
- 时间轮驱动。
- 到期任务投递。
- 回调队列管理。
- Worker 生命周期管理。
- Stop 模式管理。
- 运行指标采集。

核心成员包括：

- `thread_`：调度线程。
- `workers_`：Worker 线程集合。
- `tasks_`：任务索引。
- `callback_queue_`：待执行回调队列。
- `outstanding_tasks_`：任务对象计数。
- `running_`：运行状态。
- `stopping_`：停止状态。
- `drain_workers_`：Worker 队列排空控制。
- 多组互斥锁与条件变量：保护任务索引、时间轮、回调队列和线程生命周期。

### 4.4 Logger

文件：

```text
include/logging/logger.h
src/logging/logger.cpp
```

Logger 特性：

- 单例实例。
- 自定义 Sink。
- 默认输出目标为 `std::clog`。
- 互斥锁保护日志输出。

### 4.5 TimeUtil

文件：

```text
include/common/time_util.h
```

提供：

- `GetCurrentMs()`：基于 `system_clock` 获取系统时间。
- `GetSteadyMs()`：基于 `steady_clock` 获取单调时钟时间。

调度核心使用 `GetSteadyMs()`。

## 5. 任务状态机

### 5.1 状态转换

```text
                  Worker CAS
             ┌──────────────────┐
             │                  ▼
         pending ───────────> running
             │                  │
             │                  │ 周期任务重新调度
             │                  ▼
             │               pending
             │
             │ cancel CAS
             ▼
         cancelled
```

状态含义：

| 状态 | 含义 |
|---|---|
| `pending` | 等待执行或等待重新调度 |
| `running` | 回调正在执行 |
| `cancelled` | 任务已取消 |

### 5.2 执行规则

- Worker 通过原子 CAS 将 `pending` 转换为 `running`。
- 取消操作通过原子 CAS 将 `pending` 转换为 `cancelled`。
- 周期任务执行完成后重新进入 `pending`。
- 一次性任务执行完成后从任务索引中移除。
- Running 任务不支持强制终止。
- 任务处于 running 状态时执行取消操作，取消无效。

### 5.3 周期任务

周期任务执行完成后：

```cpp
exec_ms_ += interval_ms_;
```

下一次执行时间基于原计划执行时间推进。

### 5.4 任务状态查询

`task_status()` 根据任务索引及任务状态返回结果。

任务 ID 不存在于索引时，返回 `cancelled`。该返回值同时覆盖已完成并从索引移除的任务，不等同于显式主动取消。

## 6. 任务取消语义

`cancel_task()` 的处理规则：

- 任务处于 Pending 状态时，执行取消状态转换。
- 任务处于 Running 状态时，不执行强制终止。
- 取消成功后，从任务索引中删除对应记录。
- 时间轮桶中已有的 `shared_ptr` 可保留至后续 tick 清理。
- 已进入回调队列的 Pending 任务通过状态检查控制执行。

取消操作不保证任务对象从所有容器立刻物理移除。

## 7. 同步模型

采用互斥锁 + 原子变量组合方案。

### 7.1 互斥锁

互斥锁用于保护：

- 任务索引。
- 时间轮共享状态。
- 回调队列。
- 调度器运行状态。
- Worker 生命周期相关状态。
- Logger 输出。

### 7.2 原子变量

任务状态使用原子变量。

关键状态转换通过 CAS 完成：

- `pending -> running`
- `pending -> cancelled`

### 7.3 条件变量

条件变量用于：

- 调度线程等待时间推进或停止通知。
- Worker 等待回调队列任务。
- BLOCK 队列策略等待队列空间。
- Stop 时通知调度线程及 Worker。

### 7.4 任务数量计数

`outstanding_tasks_` 使用共享原子计数状态。

任务对象通过自定义 `shared_ptr` deleter 管理计数递减。Task 最终释放时，执行计数递减。

## 8. 线程模型

### 8.1 调度线程

调度线程负责：

1. 周期性读取单调时钟。
2. 推进时间轮。
3. 收集到期任务。
4. 将到期任务投递至回调队列。
5. 处理停止通知。

调度循环使用 `steady_clock` 周期等待。

### 8.2 Worker 线程

Worker 线程负责：

1. 等待回调队列任务。
2. 从队列取出任务。
3. 检查并转换任务状态。
4. 执行任务回调。
5. 处理回调异常。
6. 更新任务及运行指标。

Worker 数量由 `callback_threads` 控制，并受 `max_callback_threads` 限制。

Linux 环境下使用 `pthread_setname_np` 设置 Worker 线程名称。

### 8.3 回调异常边界

回调执行边界捕获：

- `std::exception`
- 未知异常

异常处理结束后，Worker 继续处理后续队列任务。

### 8.4 线程创建异常

线程创建失败时：

- 恢复调度器相关状态。
- 回收已经创建的 Worker。
- 处理线程启动过程中的资源清理。

## 9. 回调队列策略

队列容量由 `max_queue_size` 控制。

### 9.1 BLOCK

- 队列满时等待队列空位。
- 队列出现空位后继续投递。
- 调度器停止时结束等待。
- 阻塞入队次数计入 `blocked`。

### 9.2 DROP_NEW

- 队列满时丢弃当前新到期任务。
- 被丢弃任务标记为取消。
- 更新队列满次数及丢弃任务数。

### 9.3 DROP_OLD

- 队列满时丢弃队首旧任务。
- 当前新到期任务进入队列。
- 更新队列满次数及丢弃任务数。

## 10. 生命周期管理

### 10.1 Start

- 启动调度线程。
- 创建固定数量 Worker。
- 建立调度线程与 Worker 的运行状态。
- 重复 Start 按幂等规则处理。

### 10.2 Graceful Stop

处理规则：

1. 设置停止状态。
2. 通知调度线程退出。
3. 等待调度线程结束。
4. 清理时间轮中的任务。
5. 设置 Worker 排空队列状态。
6. Worker 继续执行已进入回调队列的任务。
7. 等待 Worker 完成已排队回调并退出。
8. Join Worker。

时间轮中尚未进入回调队列的任务在停止清理过程中取消。

### 10.3 Immediate Stop

处理规则：

1. 设置停止状态。
2. 通知调度线程退出。
3. 等待调度线程结束。
4. 清理时间轮中的任务。
5. 清空回调队列。
6. 取消队列中尚未执行的 Pending 任务。
7. 正在执行的回调自然结束。
8. Join Worker。

### 10.4 幂等性

Start 和 Stop 提供幂等处理。

Stop 完成后提交任务抛出：

```cpp
std::runtime_error
```

## 11. Metrics 定义

Metrics 由调度器在进程内维护，并通过统计接口读取。

### 11.1 任务计数

| 指标 | 含义 |
|---|---|
| `pending` | Pending 任务数量 |
| `executed` | 已执行任务数量 |
| `cancelled` | 已取消任务数量 |

### 11.2 调度漂移

| 指标 | 含义 |
|---|---|
| `drift_total_ms` | 调度漂移累计值 |
| `drift_avg_ms` | 平均调度漂移 |
| `drift_max_ms` | 最大调度漂移 |
| `drift_p50_ms` | P50 调度漂移 |
| `drift_p90_ms` | P90 调度漂移 |
| `drift_p95_ms` | P95 调度漂移 |
| `drift_p99_ms` | P99 调度漂移 |

漂移计算公式、采样模式和分位数统计口径见 [perf.md](perf.md)。

### 11.3 回调耗时

| 指标 | 含义 |
|---|---|
| `callback_avg_us` | 平均回调耗时，单位微秒 |
| `callback_max_us` | 最大回调耗时，单位微秒 |

### 11.4 队列指标

| 指标 | 含义 |
|---|---|
| `queue_length` | 当前回调队列长度 |
| `queue_full` | 队列满次数 |
| `dropped` | 丢弃任务数 |
| `blocked` | 阻塞入队计数 |

当前 Metrics 为进程内统计，不包含 Prometheus Exporter 或外部监控上报。

## 12. 内存模型

- Task 由 `shared_ptr` 管理。
- 时间轮、任务索引和回调队列持有任务共享引用。
- 任务取消后，索引引用被移除。
- 时间轮桶中已有引用可在后续 tick 清理。
- Worker 处理回调时持有对应任务引用。
- `outstanding_tasks_` 通过共享原子计数状态和自定义 deleter 管理。
- Task 最终释放时递减 outstanding 计数。
- 任务状态使用原子变量。
- 其他共享容器由互斥锁保护。

## 13. TODO

- 毫秒级高精度调度
- 任务优先级
- 任务执行超时熔断
- 运行中回调强制中断
- 任务持久化
- 重启恢复
- Cron 调度
- 任务分片
- 多实例隔离
- 故障注入测试

## 14. Change Log
v1：基础分层时间轮实现。
v2：增加背压控制、任务上限、停止并发保护、流式漂移统计、多队列策略、扩展测试集。

