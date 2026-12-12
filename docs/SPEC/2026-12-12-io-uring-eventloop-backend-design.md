# Design Spec: io_uring Backend for the Cobalt Event Loop

Status: DRAFT (P3, design-only — no implementation in this revision)
Date: 2026-12-12
Scope: `src/module/eventloop.c`, `include/cobalt/module/eventloop.h`, CMake platform detection
Applies to: Cobalt v2.8.0+

Key words MUST / MUST NOT / SHOULD / SHOULD NOT / MAY are to be interpreted as described in RFC 2119.

## 1. 概述 (TL;DR)

The current event loop is single-threaded and drives all fd I/O through an epoll backend:
`epoll_ctl` on registration/modification/deregistration and a blocking `epoll_wait` as the loop's
park point. This spec proposes an optional **io_uring backend** selected at create-time on
Linux kernels ≥ 5.15, with a **mandatory epoll fallback** when io_uring is unavailable, so that
the same `cobalt_eventloop_t` API (and the `cobalt_stream_t` abstraction built on it) is served by
either kernel mechanism. Target: **event-dispatch throughput ≥ 2× the epoll backend at ≥ 100 k
simultaneously-registered fds, with timer-firing P99 ≤ 2 ms preserved** (the 4-level timing wheel
is untouched and remains the sole timer authority in both backends).

## 2. 总体架构图

```mermaid
%%{init: {
  'theme': 'base',
  'themeVariables': {
    'background': '#2E3440',
    'primaryColor': '#81A1C1',
    'primaryBorderColor': '#4C566A',
    'primaryTextColor': '#ECEFF4',
    'secondaryColor': '#3B4252',
    'secondaryBorderColor': '#434C5E',
    'secondaryTextColor': '#D8DEE9',
    'lineColor': '#81A1C1',
    'textColor': '#ECEFF4',
    'mainBkg': '#3B4252',
    'nodeBorder': '#4C566A',
    'clusterBkg': '#2E3440',
    'clusterBorder': '#4C566A',
    'titleColor': '#ECEFF4',
    'edgeLabelBackground': '#3B4252',
    'nodeTextColor': '#ECEFF4'
  },
  'flowchart': {'htmlLabels': true, 'curve': 'basis'}
}}%%
graph TB
    subgraph api["fa:fa-globe 公共 API（不变）"]
        loop_api["fa:fa-cogs cobalt_eventloop_t API<br/>add_fd / mod_fd / del_fd / add_timer / post"]
        stream_api["fa:fa-stream cobalt_stream_t<br/>send / get_input_buffer / callbacks"]
    end
    subgraph backend["fa:fa-server 后端选择层（新增）"]
        selector{"fa:fa-code-branch backend_selector<br/>COBALT_HAVE_IO_URING probe"}
        uring_backend["fa:fa-bolt io_uring_backend<br/>POLL_ADD multishot + CQ peek"]
        epoll_backend["fa:fa-rocket epoll_backend（现有，保留）"]
    end
    subgraph timer["fa:fa-clock 时间轮（不变）"]
        wheel["fa:fa-layer-group 4-level hierarchical timing wheel<br/>slots_l0 + slots_ln[3], CLOCK_MONOTONIC"]
    end
    subgraph kernel["fa:fa-database 内核"]
        uring_k["io_uring syscalls<br/>io_uring_setup / enter (≥5.15)"]
        epoll_k["epoll syscalls (≥2.6.28)"]
    end
    stream_api --> loop_api
    loop_api --> selector
    selector -->|"probe OK"| uring_backend
    selector -->|"probe fail / <5.15 / ENOSYS"| epoll_backend
    uring_backend --> uring_k
    epoll_backend --> epoll_k
    wheel -->|"timeout_ms"| uring_backend
    wheel -->|"timeout_ms"| epoll_backend
    wheel -->|"dispatch due timers"| loop_api
```

### 分层拆解

- **公共 API 层（不变）**: `cobalt_eventloop_add_fd/mod_fd/del_fd`, `add_timer/del_timer`,
  `post`, `create_unix_server`, `accept`, and the entire `cobalt_stream_t` surface MUST keep their
  current signatures and semantics; this spec adds **zero** public symbol changes
  (the `abi-check` gate forbids removals; no additions are required in v1). `cobalt_eventloop_t`
  is opaque, so the internal layout MAY grow a backend union.
- **后端选择层（新增）**: at `cobalt_eventloop_create[_with_allocator]`, a `backend_selector` runs
  a three-stage probe and returns a vtable pointer (`wait_fn`, `register_fn`, `modify_fn`,
  `unregister_fn`, `destroy_fn`) stored in the loop. The selection is a per-loop one-time decision;
  the two backends MUST NOT be mixed per-fd within one loop (a per-fd demotion path MAY be added in
  a later revision — see §6 risks).
- **时间轮（不变）**: the 4-level hierarchical timing wheel (`cobalt_timing_wheel_t`,
  `slots_l0` + 3 higher levels, `wheel_time_ms` driven by `clock_gettime(CLOCK_MONOTONIC)`)
  remains the **single source of truth** for timer expiry in both backends. The io_uring backend
  consumes only the wheel's computed `timeout_ms` for its block point; it MUST NOT introduce a
  second timer mechanism or a kernel-side timer (e.g. `IORING_OP_ASYNC_CANCEL` is out of scope).
- **内核层**: io_uring ring (kernel ≥ 5.15, `IORING_FEAT` set verified at probe time) or the
  existing epoll fd.

## 3. 探测与回退（RFC 2119 强制条款）

1. **Compile-time gate**: CMake option `COBALT_ENABLE_IO_URING` (default `AUTO`) runs a
   `check_include_files("liburing.h" ...)` + `check_c_source_compiles` probe for
   `io_uring_setup`/`io_uring_enter`. Result sets `COBALT_HAVE_IO_URING` in
   `cobalt/config.h`-style generated header; when OFF the entire io_uring backend file is excluded
   from the build (zero cost, zero risk on macOS/Windows/older-Linux CI jobs).
2. **Runtime floor**: at probe, the kernel version MUST be ≥ 5.15 (`uname -s` release compare,
   cached in one static per process). Rationale: 5.13+ multishot `POLL_ADD` with
   `IOSQE_IO_LINK`-free re-arm plus registered-event semantics available; 5.15 is the first
   stable floor where both are shipped together in mainline.
3. **Feature probe**: call `io_uring_probe` and require `nr_ops > 0` with
   `ops[IORING_OP_POLL_ADD].flags & IO_URING_OP_SUPPORTED`; otherwise fall back.
4. **Mandatory fallback**: any probe failure (no header, kernel < 5.15, `io_uring_setup`
   returning `EPERM` — e.g. `kernel.io_uring_disabled`, `io_uring0` not mounted) MUST degrade to
   the existing epoll backend with a structured warning through the L7b logger; the loop MUST NOT
   fail creation and MUST NOT change the return-value contract of `cobalt_eventloop_create`.
5. **Per-fd error contract**: if `POLL_ADD` for a specific fd returns `EOPNOTSUPP` (e.g. pipes in
   < 6.x without multishot support, some `eventfd` edge cases), that registration MUST be logged
   and the loop MUST complete creation with the remaining fds; the affected fd SHOULD be served by
   the epoll sidecar in a later revision. In v1 the loop MUST simply retry the fd with a plain
   `IORING_OP_POLL_ADD` (non-multishot) re-arm after every CQE, capping at 3 consecutive
   `EOPNOTSUPP`/`ENXIO` results, after which the loop MUST fall back wholesale to epoll for that
   loop instance and MUST report the fallback once via the logger.

## 4. 与现有组件的集成点（按 eventloop.c 现有行号锚点）

| 集成点 | 现状（epoll） | io_uring 后端替换方案 |
|---|---|---|
| 注册 `epoll_ctl(ADD)` @ `eventloop.c:755` | `EPOLLIN/EPOLLOUT` 事件位 | `io_uring_prep_poll_add(sqe, fd, mask, IORING_CQE_F_MORE)` — multishot; CQE `user_data` = index into the existing fd→handler dispatch table (reused, not duplicated) |
| 修改 `epoll_ctl(MOD)` @ `eventloop.c:1280` | 重设事件位 | 先 `IO_URING_OP_POLL_REMOVE`（对 multishot 的取消方式）再重新 `POLL_ADD`；MUST 在同一个 loop 迭代内完成，避免事件窗口 |
| 注销 `epoll_ctl(DEL)` @ `eventloop.c:805` | 移除监听 | `io_uring_prep_poll_remove`；CQE 到达后从 dispatch 表摘除条目 |
| 等待 `epoll_wait(epoll_fd, evs, cap, timeout_ms)` @ `eventloop.c:839` | 阻塞 park 点 | `io_uring_peek_batch_cqe(ring, cqes, cap)` 非阻塞消费；CQ 空时 `io_uring_enter(ring_fd, to_submit, 1, IORING_ENTER_MULTISHOT)`，`min_wait` 取时间轮 `timeout_ms` |
| 跨线程唤醒 eventfd/pipe @ `eventloop.c:1005` | `cobalt_eventloop_post` | **不变**：eventfd 本身也走 `POLL_ADD`；post 路径零改动 |
| 信号 / 定时器 / close 回调 | 时间轮 + signalfd ring | **不变**：时间轮继续按 `wheel_time_ms` 分发；io_uring 只承担 fd I/O 半边 |
| 销毁 `epoll_ctl(DEL, wakeup_fd)` @ `eventloop.c:1130` | 清理 | `io_uring_unregister_eventfd`（若使用）+ `io_uring_queue_exit` |

`cobalt_stream_t` 集成：stream 层只依赖 "fd 就绪时调用 `on_read`/`on_write_complete`/`on_error`"
这一契约；io_uring CQE 的 `res` 字段 MUST 被翻译为 stream 错误语义（`0` = 对端 EOF 等价于
现有 `on_error(err_code=0)`；`-ECONNRESET`/`-EPERM` → `on_error(errno)`），保证 stream 行为
在后端切换下逐字节一致（回归测试 §7）。

## 5. 四维对比表（epoll 现状 vs io_uring 提案）

| 维度 | epoll 后端（现状） | io_uring 后端（提案） | 说明 |
|:--|:--:|:--:|:--|
| **系统复杂度** | ⭐ 2/5 | ⭐⭐⭐⭐ 4/5 | 新增 ~600 LOC 后端 vtable + 探测；时间轮/stream/公开 API 零改动 |
| **运维成本** | ⭐ 1/5 | ⭐⭐⭐ 3/5 | 无新依赖（内核自带）；需关注 `io_uring_disabled`/Seccomp 容器策略，回退自动生效并打一条结构化日志（可被日志告警） |
| **吞吐量** | 每 fd 每轮次 ≥ 1 次 `epoll_ctl`/`epoll_wait` 系统调用族；100 k fd 轮询周期 ≈ 1–3 ms | multishot `POLL_ADD`：注册一次，内核侧持续上报；CQ 批量消费，单迭代 1 次 `io_uring_enter`；目标 ≥ 2× 事件分派 ops/s @ 100 k fds（基准 §7） | 收益集中在高 fd 数、高事件率场景；低 fd 数（< 100）两者差距 < 10%，不构成迁移理由 |
| **数据一致性** | 内核 epoll 就绪队列，事件序 = fd 注册序 | CQ 完成序 = 内核完成序（每 fd 内保序）；跨 fd 无序不变；stream 语义等价 | 无跨 fd 顺序承诺的语义变化；P99 定时器偏差 ≤ 2 ms（时间轮不变，仅 block 点换源） |

**量化验收指标（bench job 可复现）**：

| 指标 | 目标 | 测量方法 |
|---|---|---|
| 事件分派吞吐（100 k 并发 fd，持续事件） | ≥ 2× epoll 后端同条件 ops/s | `bench_runner` 新增 `io_uring` 套件，双后端各跑 3 次取中位 |
| 单迭代延迟 P99（100 k fds） | ≤ 500 µs | 上述基准 |
| 定时器触发偏差 P99 | ≤ 2 ms，与 epoll 后端偏差差值 ≤ 0.5 ms | 10 k 个 1 ms 间隔定时器，记录 `clock_gettime` 偏差直方图 |
| 回退路径正确性 | probe 失败 100% 落到 epoll，0 crash，1 条 WARN 日志 | 容器内 `io_uring_disabled=2` 下跑全 ctest |

## 6. 风险与降级矩阵

| 风险 | 概率 | 影响 | 缓解（RFC 2119） |
|---|---|---|---|
| 容器/Seccomp 封禁 `io_uring_setup`（`EPERM`） | 高 | 功能缺失 | 强制回退 epoll（§3.4），日志带 `errno`；SHOULD 提供 `COBALT_EVENTLOOP_FORCE_EPOLL` 环境变量（MAY，非 ABI）供运维锁死 |
| 老内核（5.13/5.14）只有 multishot 一半特性 | 中 | 行为退化 | 版本地板取 5.15；5.10–5.14 一律走 epoll |
| 特定 fd 类型 `POLL_ADD` `EOPNOTSUPP` | 中 | 个别 fd 失聪 | §3.5 重试上限 + 整体回退；后续版本加 epoll sidecar |
| busy-poll 误配（`IORING_SETUP_IOPOLL`）破坏延迟 | 低 | P99 劣化 | MUST NOT 启用 IOPOLL；本 spec 只允许标准轮询环 |
| ABI：`cobalt_eventloop_t` 内部布局膨胀 | — | 无公开影响 | 结构不透明，`abi-check` 只约束公开符号；MUST 保持 0 公开符号增删 |

## 7. 验证策略（实现阶段，不在本 spec 交付）

1. 单元测试：`tests/unit/test_eventloop.c` 增加后端感知用例 —— 探测到 io_uring 时跑 5 个核心
   场景（fd add/mod/del、multishot 连续 10 k 事件、`mod` 窗口无丢失、超时 park 精度、回退路径）；
   未探测到时打印 `SKIP (io_uring unavailable)` 并保持 ctest 绿。
2. 回归：`test_stream` / `test_shm`（eventloop 集成场景）双后端各跑一遍，stream 行为逐事件比对。
3. 基准：`tests/benchmark` 增 `bench_eventloop_backend`，纳入 `bench` CI 基线（±5% 红线适用）。
4. TSan/ASan：io_uring 后端实现 MUST 过 `tsan`（完成线程 vs 回调线程的 CQE 所有权文档化）。

## 8. 明确不做（Out of scope, v1）

- 无 `IORING_SETUP_SQPOLL`、无 IOPOLL、无 `registered files/direct descriptors`。
- 无多环聚合（one ring per loop）。
- 无 macOS/Windows 等价物（`kqueue`/IOCP 后端是独立 spec）。
- 无公开新 API；`cobalt_eventloop_backend_name()` MAY 在 v2 加入（新增符号需过 `abi-check` 评审）。

## 9. 决策记录

- **采用条件**：§5 验收指标全部达成 + 全 ctest 双后端通过。
- **不采用/暂缓条件**：任一验收指标未达成，或回退路径出现非日志化的静默失败。
- 决策产出物：实现 PR 的 benchmark 报告 + 本 spec 的 §5 表回填实测值。
