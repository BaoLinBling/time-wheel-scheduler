

# time-wheel-scheduler

基于 C++17 的分层时间轮调度器，面向游戏服务器及通用后端服务中的延迟任务、周期任务和定时回调场景。
轻量、无第三方依赖的分层时间轮，面向游戏服务器心跳、超时、延时回调场景。

## 核心能力

- 分层时间轮：多层时间轮、层级级联、超长延迟任务管理。
- 时钟管理：调度使用 `std::chrono::steady_clock`。
- 任务类型：延迟任务、周期任务。
- 任务管理：任务 ID、任务状态查询、Pending 任务取消、任务数量上限。
- 回调执行：独立调度线程、固定数量 Worker 线程池。
- 队列控制：`BLOCK`、`DROP_NEW`、`DROP_OLD` 三种队列满策略。
- 生命周期管理：`graceful`、`immediate` 两种停止模式。
- 异常处理：回调异常捕获、Worker 循环异常隔离。
- 容量控制：任务数量上限、回调队列容量上限、Worker 线程数量上限。
- 运行指标：任务计数、调度漂移、回调耗时、队列长度、队列满次数、丢弃任务数、阻塞入队次数。
- 日志：单例 Logger、自定义 Sink、默认 `std::clog` 输出。
- 线程管理：Linux Worker 线程命名。

## 环境依赖

- C++17 编译器
- CMake 3.16+
- CMake Threads
- GoogleTest（可选，用于单元测试）
- Linux：Worker 线程命名使用 pthread_setname_np，为可选能力，不影响核心调度编译运行

## 构建

### Release

```bash
chmod +x build.sh
./build.sh
```

等价构建命令：

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

构建产物：

```text
build/libtime_wheel.a
bin/time_wheel_demo
bin/time_wheel_benchmark
```

启用 GoogleTest 时构建测试目标：

```text
bin/time_wheel_tests
```
测试目标同时依赖 BUILD_TESTING 与 TIME_WHEEL_BUILD_TESTS，并且要求系统找到 GoogleTest。

### ASan + UBSan

```bash
cmake -S . -B build-asan \
  -DCMAKE_BUILD_TYPE=Debug \
  -DTIME_WHEEL_ENABLE_ASAN=ON \
  -DTIME_WHEEL_BUILD_TESTS=ON

cmake --build build-asan -j"$(nproc)"
ctest --test-dir build-asan --output-on-failure
```

## 测试

执行全部测试：

```bash
ctest --test-dir build --output-on-failure
```

执行 ASan + UBSan 测试：

```bash
ctest --test-dir build-asan --output-on-failure
```

测试覆盖：

- 延迟任务执行
- Pending 任务取消
- 并发添加与取消
- 周期任务取消
- 回调异常处理
- 非法回调与延迟参数校验
- Start/Stop 幂等性
- 任务数量上限
- DROP_NEW 队列策略
- DROP_OLD 队列策略
- BLOCK 队列策略
- Stop 期间并发提交
- 调度漂移分位数
- 时间轮级联与长延迟任务
- Immediate Stop 队列清理

## Benchmark

命令格式：

```bash
./bin/time_wheel_benchmark [--cancel|--drift|--queue-full] [tasks] [producers]
```

示例：

```bash
./bin/time_wheel_benchmark --cancel 100000 8
./bin/time_wheel_benchmark --drift 100000 8
./bin/time_wheel_benchmark --queue-full 100000 8
```

测试数据及统计口径见 [docs/perf.md](docs/perf.md)。

## 目录结构

```text
.
├── CMakeLists.txt
├── README.md
├── benchmark/
│   └── time_wheel_benchmark.cpp
├── build.sh
├── docs/
│   ├── design.md
│   └── perf.md
├── include/
│   ├── common/
│   │   └── time_util.h
│   ├── logging/
│   │   └── logger.h
│   ├── scheduler/
│   │   └── scheduler.h
│   ├── task/
│   │   └── task.h
│   └── time_wheel/
│       └── time_wheel.h
├── src/
│   ├── logging/
│   │   └── logger.cpp
│   ├── main.cpp
│   ├── scheduler/
│   │   └── scheduler.cpp
│   └── time_wheel/
│       └── time_wheel.cpp
└── tests/
    └── scheduler_test.cpp
```

## 使用场景

- 游戏会话超时
- 心跳超时检测
- 临时状态清理
- 周期性状态维护
- 延迟业务执行
- 周期轮询
- 定时触发与业务回调解耦

## 约束清单

- 调度时钟使用 `steady_clock`。
- 回调由固定数量的 Worker 线程执行。
- Pending 任务支持取消。
- Running 回调不支持强制终止。
- 周期任务按原计划执行时间推进。
- 队列容量由 `max_queue_size` 控制。
- 任务对象数量由 `max_tasks` 控制。
- `BLOCK` 策略会阻塞调度线程。
- `DROP_NEW` 和 `DROP_OLD` 会丢弃待执行任务。
- Stop 后提交任务抛出 `std::runtime_error`。
- 时间轮任务不提供持久化及跨进程恢复。
- 不提供硬实时调度保证。
- 不提供回调执行超时强制中断。

## 文档

- [docs/design.md](docs/design.md)：架构规约、模块职责、状态规则、线程与内存模型。
- [docs/perf.md](docs/perf.md)：测试环境、测试结果、Benchmark 原始输出和统计口径。

