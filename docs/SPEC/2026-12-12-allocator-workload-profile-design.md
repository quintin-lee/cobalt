# Design Spec: 分配器工作负载画像（Allocator Workload Profile POC）

Status: DRAFT (P3, design-only — POC harness 不在本 spec 内实现)
Date: 2026-12-12
Applies to: `src/memory/`（slab / arena / pool / system + 3-epoch EBR）、`src/module/threadpool.c`
证据基线: Task 4 (`docs/superpowers/findings/2026-12-12-shm-scaling.md`)、Task 5
(`docs/superpowers/findings/2026-12-12-reclaim-compare.md`)

Key words MUST / MUST NOT / SHOULD / MAY are RFC 2119.

## 1. 概述 (TL;DR)

Cobalt 现有 4 类分配器（system / slab / arena / pool）与 1 类安全回收（3-epoch EBR）之间缺少
**场景化的选型依据**：哪些工作负载该用哪个分配器、该配哪种回收，目前无实测。本 spec 定义一个
可复现的画像实验（POC harness `tests/research/allocator_profile.c`，沿用 `COBALT_BUILD_RESEARCH`
门控与 `--selftest/--json` 约定）：在 threadpool 稳态与峰值两类场景下，对比 slab / arena / pool
（system 为基线）的分配-回收 ops/s、P99、饥饿事件与内存过配，并给出量化决策门。实验直接消费
Task 5 的已证病理——**EBR 长持有 reader 下 epoch 阻塞导致池枯竭**（long regime INVALID 单元，
pool_stalls 峰值 7 326）——把"分配器 × 回收器"作为联合被测对象而非孤立基准。

## 2. 证据基线（Task 4 / Task 5 实测摘录）

| 来源 | 实测数据 | 对本 spec 的约束 |
|---|---|---|
| Task 4 (G1) | MPMC P99(16T)/P99(2T) 比值：64 B = 1.38（达标）、**1 KiB = 7.59（TRIGGER）**、64 KiB = 0.54（达标） | 1 KiB 级对象是**尺寸敏感区**：拷贝主导，池化 1 KiB 块的收益/代价必须实测（S4） |
| Task 5 (G2) | long regime HP vs EBR ops/s：T2 2.27×、T4 2.09×（同侧有效值）；run-1 峰值 57×。EBR T4/T8/T16 long 单元 INVALID（pool_stalls 7 234/7 326/648） | EBR 在**长持有 reader** 下 epoch 无法推进 → 延迟节点堆积 → 池枯竭。任何"分配器+EBR"组合 MUST 在长持有 reader 场景下复测（S3） |
| Task 5 | RCU-lite 全局 reader 计数在 T≥4 出现 yield 风暴（1.4–3.8 k ops/s） | RCU-lite 出局，不进入本 POC 矩阵（记录为下界基线） |
| threadpool 现状 | 混合调度：全局无锁 MPMC 队列（默认 65 536 槽）+ 每 worker 本地 deque（1 024 槽）+ work-steal；`cobalt_threadpool_submit` 外部提交走全局队列 | 峰值场景（S2）的瓶颈是**任务节点**的分配/回收而非调度逻辑 |

## 3. 实验设计总览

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
    subgraph subjects["fa:fa-cubes 被测分配器（4）"]
        sys["fa:fa-database system（基线）"]
        slab["fa:fa-th slab：固定 class + O(1) freelist"]
        arena["fa:fa-file arena：线性 region + reset"]
        pool["fa:fa-layer-group pool：定长 block + grow/reclaim"]
    end
    subgraph reclaimers["fa:fa-recycle 回收器（2，Task 5 结论）"]
        ebr["fa:fa-shield-alt 3-epoch EBR（现状）"]
        hp["fa:fa-bolt hazard-pointer（Task 5 胜出）"]
    end
    subgraph scenarios["fa:fa-play-circle 场景（4）"]
        s1["fa:fa-tasks S1 稳态：8 worker × 1M 任务 × 64 B 对象"]
        s2["fa:fa-bolt S2 峰值：空闲 → 10 k 任务突发 + 全局队列 65 536 槽"]
        s3["fa:fa-hourglass S3 长持有：90/10 读写 + 每次 1 000 op 一次 ≤64 节点长 sweep（Task 5 long regime 复刻）"]
        s4["fa:fa-ruler S4 尺寸敏感：stream 对象 64 B / 1 KiB / 64 KiB（Task 4 G1 触发点）"]
    end
    matrix{"fa:fa-code-branch 矩阵 4 场景 × 4 分配器 × 2 回收器 = 32 单元"}
    metrics["fa:fa-chart-line 指标：ops/s、P99、stall 数、content_errors、过配比（RSS / 理想占用）"]
    gate{"fa:fa-traffic-light 决策门 G3（§5，量化）"}
    out["fa:fa-flag 产出：场景→分配器+回收器 映射表 + findings 文档"]
    subjects --> matrix
    reclaimers --> matrix
    scenarios --> matrix
    matrix --> metrics --> gate
    gate -->|"全部门限达成"| out
    gate -->|"任一门限未达成"| rework["fa:fa-undo 回到 §4 调整 class 划分 / 分片策略，重测"]
    rework --> matrix
```

### 拆解

- **被测对象**：4 分配器 × 2 回收器（system 基线不参与回收器维度，回收器维度仅 3 个非基线
  分配器参与）——共 32 个矩阵单元。slab / pool 非线程安全（头文件注释明示），POC MUST 采用
  **每 worker 一份实例（sharding）**，与 threadpool 的 per-worker 本地 deque 模型同构；
  跨 worker 归还走全局 MPMC 队列 + 惰性合并（SHOULD，作为独立开关 `--cross-shard` 测量其代价）。
- **场景**：S1 稳态、S2 峰值突发、S3 长持有 reader（EBR 病理复现）、S4 尺寸敏感区；全部可经
  `--scenario s1|s2|s3|s4` 单跑。
- **指标**：每单元输出 `ops_per_s / p50 / p99 / p999 / stall_events / content_errors / rss_over_ideal`
  到 `--json`（沿用 Task 4/5 的 `tests/research/results/` 约定）。
- **回收器维度**：EBR 用现有 `src/memory/ebr.c`（2 handle/thread 长持有模式，Task 5 已验证的
  保护模型）；HP 直接复用 Task 5 harness 的 hazard-slot 实现（32 slots/thread + 批溢退全局 reader
  回退），保证两回收器在本 POC 中是**同一实现口径**。

## 4. 被测对象与场景定义（量化）

### 4.1 分配器实例化参数

| 分配器 | class / 参数 | 稳态内存占用（理想值） |
|---|---|---|
| system | `cobalt_allocator_get_system()` | 随 malloc 碎片，RSS 为实测 |
| slab | classes = {64 B, 256 B, 1 KiB, 64 KiB}，每 class 预分配 4 096 块 | 4 × 4 096 × 对应尺寸（≈ 268 MiB @ 全开；POC 可 `--slab-fit` 仅开当前场景 class） |
| arena | initial 64 KiB，按 1 MiB region 步进；每 worker 每 `--arena-epoch`（默认 4 096 op）一次 reset | region 峰值 = epoch 内最大累计申请 |
| pool | block = 场景对象尺寸 × 1，count = worker 数 × 1 024（与本地 deque 容量对齐） | 固定 = Σ(count × block) |

### 4.2 场景负载（全部参数可 CLI 覆盖，默认值如下）

- **S1 稳态**：8 worker，`cobalt_threadpool_submit` 1 000 000 任务；每任务：分配 1 个 64 B 对象 →
  写 7 个字段（canary）→ 读回校验 → 归还。采样步长 1 024。
- **S2 峰值**：同池先跑 60 s 稳态（预热 + 基线稳态值），再单线程瞬间 `submit` 10 000 任务
  （全局队列 65 536 槽内），期间记录：队列水位峰值、submit→首执行 P99、分配侧 stall 事件数
  （`pool_alloc` 4096 次自旋上限内的 reclaim 触发次数，Task 5 有界等待口径）。
- **S3 长持有**：复刻 Task 5 负载——4 096 槽开放寻址表 + 8 192 key + 65 536 节点池 +
  262 144 总 op（90 % get / 5 % insert / 5 % remove），`LONG_EVERY = 1 000`（每次做 ≤ 64 节点
  strided 长 sweep 并**持有**到本轮结束），`RECLAIM_EVERY = 128`。判定复用 Task 5 的
  `content_errors / liveness / stall` 三指标，**直接验证 Task 5 病理是否在"分配器+回收器"组合层
  复现**：预期 EBR 组合在 8 worker 下复现 INVALID（stall > 0），HP 组合全有效。
- **S4 尺寸敏感**：以 stream 语义模拟 Task 4 的 3 档对象（64 B / 1 KiB / 64 KiB），每档 200 000
  次"分配→写入→消费→归还"，2 / 8 worker 两档线程数；1 KiB 档 MUST 覆盖 Task 4 G1 的 7.59× P99
  放大点，验证**池化/分区是否能消除该放大**（对比 system 基线的 P99 比值）。

## 5. 决策门 G3（量化，全部门限达成才产出映射表）

| 门限 | 阈值 | 适用单元 | 依据 |
|---|---|---|---|
| **T1 吞吐** | S1 ops/s ≥ 2 × system 基线 且 stall_events == 0 | 各分配器 S1 单元 | 稳态下池化/分块必须显著快于裸 malloc 且零饥饿 |
| **T2 长尾** | S1/S2 P99 分配+归还 ≤ 2 µs；S2 突发后 30 s 内 stall_events 回落至 0 | 全部 | 峰值可自愈（Task 5 有界等待设计） |
| **T3 病理免疫** | S3 8 worker 下 stall_events == 0 且 content_errors == 0 | 各回收器 S3 单元 | 直接判 EBR 组合是否复现 Task 5 病理；HP 组合 MUST 全绿 |
| **T4 内存** | RSS 过配比 ≤ 1.3 ×（理想占用，§4.1）；slab `--slab-fit` 模式下 ≤ 1.1 × | 各分配器 | 池化代价上限 |
| **T5 尺寸放大** | S4 1 KiB 档 P99(8T)/P99(2T) 比值 ≤ 1.5（system 基线预期复现 Task 4 的 ~7.6× 放大） | 各分配器 S4 | 验证分尺寸池化消除 1 KiB 放大 |

**产出形态**：`docs/superpowers/findings/2026-12-12-allocator-profile.md` 中的
**场景→组合映射表**（例：`threadpool 任务节点 → slab 64 B + HP`；`stream 1 KiB → arena
per-connection + reset@idle`；`SHM ring 槽位 → pool 定长 + 无回收器维度（进程内单写者）`），
每张映射 MUST 引用其 32 单元矩阵的具体行号。

## 6. POC harness 规格（v3 实现时遵循，本 spec 不实现）

- 文件：`tests/research/allocator_profile.c`，CMake 目标挂 `COBALT_BUILD_RESEARCH`（与 Task 4/5
  同款门控，不进 ctest / CI）。
- CLI：`--selftest`（3 分配器 × 单 worker × 10 k op 正确性：canary + 池排水 + 无泄漏）、
  `--scenario <s1|s2|s3|s4>`、`--json [dir]`（默认 `tests/research/results/allocator_profile.json`）。
- 回收器维度通过同一 vtable（Task 5 的 `rc_backend_t` 模式）注入，MUST 保证 EBR/HP 实现与
  Task 5 harness 逐函数一致，防止口径漂移。
- 线程模型：worker 线程 = `cobalt_threadpool` 真实线程（非裸 create），使 S1/S2 走
  `cobalt_threadpool_submit` 全路径（本地 deque → work-steal → 全局 MPMC）。

## 7. 风险与边界

| 项 | 说明 |
|---|---|
| 主机 CPU 数 | 与 Task 4/5 一致记录（本 host = 8 CPU；> 8 worker 单元标注过订阅） |
| slab/pool 非线程安全 | 分片是 POC 的**设计前提**而非缺陷；跨分片归并单独开关测量 |
| RCU-lite | 已出局（Task 5：T≥4 退化 1.4–3.8 k ops/s），不再进入矩阵；如 v3 引入 per-thread quiescent 的 RCU 变体再另开 spec |
| 与 `bench` CI 的关系 | 本 harness 是研究产物，不进 `bench_runner` 基线；若某场景结论被采纳进
  实现，其基准 THEN 转成 `bench_runner` 套件并纳入 ±5 % 红线 |
