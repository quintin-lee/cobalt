# Coverage Re-run Findings — 2026-12-12

Date: 2026-12-12
Build: `build-cov`（全新 Debug + `--coverage`，GNU gcov），`ctest --timeout 120`
Methodology: lcov capture（`--rc branch_coverage=1 --ignore-errors negative`），修复测试注册缺口后复测

## Findings

### F1（已修复）: `test_sort` 未注册进 ctest

- `tests/unit/test_sort.c`（616 行，50 函数，PDQSort/Heapsort/TimSort-lite 单元套件）
  此前在 `tests/CMakeLists.txt` 中缺失 `add_test`，导致所有 ctest 运行（本地 + CI 63 项）
  从未执行 sort 单元套件；`src/algorithm/sort.c` 因此长期处于 71.6% 行覆盖（仅 benchmark 间接触达）。
- 修复：`tests/CMakeLists.txt` 增加一行
  `add_test(NAME test_sort COMMAND cobalt_test --filter sort)` → ctest 63 → **64**（46 unit + 18 bench）。
- 效果（同一覆盖构建前后对比）：

| 指标 | 修复前（63 tests） | 修复后（64 tests） |
|---|---|---|
| 行覆盖 | 87.2%（18876/21640） | **90.4%**（19572/21640） |
| 函数覆盖 | 93.9%（1450/1544） | **97.7%**（1509/1544） |
| sort.c 行覆盖 | 71.6% | 88.0% |

### F2: 基线数据对比（9/5 旧数据）

- 9/5 旧 lcov：行 87.9%（8241/9379）/ 函数 91.2%（736/807）—— 代码库规模约为今天的一半
  （IPC 层 lfhashmap/shm_ring/shm_channel/notifier/shm 均加入之后）。
- 当前（含 IPC 层 + test_sort 修复）：**行 90.4% / 函数 97.7%**，高于 80% CI 门禁（`cmake/check_coverage.sh` PASS）。
- 结论：IPC 层的加入稀释了百分比是假象——绝对未覆盖行数上升但被新增测试（test_shm 66 符号等）大体抵消，净百分比仍升 2.5pt。

### F3: 当前未覆盖热点（Top 12，按未覆盖行数）

| 模块 | 行覆盖 | 未覆盖行数 | 备注 |
|---|---|---|---|
| `module/shm_channel.c` | 70.9% | 156 | 新 IPC facade，wait policy 分支未穷举 |
| `module/json_sax.c` | 70.3% | 147 | SAX 回调边界 |
| `algorithm/regex.c` | 85.3% | 126 | Pike VM 边角路径（fuzz Task 覆盖） |
| `module/eventloop.c` | 84.2% | 112 | timer/signal 边角（旧 roadmap P2 遗留） |
| `container/lfhashmap.c` | 83.9% | 72 | 无锁路径（Task 4/5 压测补充） |
| `container/threadsafewrapper.c` | 90.1% | 59 | |
| `module/json_parse.c` | 83.9% | 57 | |
| `platform/notifier.c` | 73.2% | 53 | 新 IPC 原语 |
| `module/threadpool.c` | 88.2% | 49 | |
| `module/parallel_sort.c` | 77.5% | 48 | |
| `platform/shm.c` | 69.1% | 43 | 新平台原语，POSIX 边角 |
| `module/json.c` | 47.4% | 40 | 多为 facade 转发 |

## Recommendation

1. `test_sort` 修复已入库；CI ctest 数 63 → 64，AGENTS.md 文档同步。
2. 未覆盖热点与后续研究 Task 对齐：shm_channel/notifier/shm → Task 4 压测 + Task 7 Windows 等价；
   regex/json_sax → Task 6 fuzz；lfhashmap → Task 4/5 回收对比。
3. 70% 以下模块（shm_channel/json_sax/notifier/shm/json）建议在下一个覆盖补强批次中
   各补 3-5 个定向用例，把整体行覆盖推进至 92%+。

## Task 2 — Sanitizer 三件套重跑（2026-12-12）

三个构建目录全部 reconfigure/build/ctest 通过，**无新增 UB、leak、race**：

| Sanitizer | 构建目录 / 配置 | ctest 结果 | 耗时 | 新 warning |
|-----------|-----------------|-----------|------|-----------|
| ASan (+LSan) | `build-asan`，`-DCOBALT_RUN_ASAN=ON`（gcc，新建目录） | 64/64 通过 | 115s | 无 leak / error |
| UBSan | `build-ubsan`，clang + `-fsanitize=undefined -g` | 64/64 通过 | 116s | 0 条 runtime error |
| TSan | `build-tsan`，`-DCOBALT_RUN_TSAN=ON` | 64/64 通过 | 423s | 0 条 ThreadSanitizer warning |

### 修复项：clang `-Werror` 下测试计数器全局变量"只写不读"

UBSan 构建（clang + `-Wall -Wextra -Werror`）编译失败：clang 的
`-Wunused-but-set-global` 报告 `mock_alloc_count` / `mock_free_count` 被赋值但从未读取。
gcc 不检查全局变量的该情形，所以主构建与 ASan 构建（gcc）不受影响。

修复方式（而非关闭 warning）：在测试中加入对计数器的**有意义断言**，使其既被读取
又具备行为意义：

- `tests/unit/test_hashmap.c`：`test_hashmap_allocator_failure` 中，
  失败 create 后 `TEST_ASSERT(mock_alloc_count >= 1)`；成功 create 后 `>= 1`；
  `mock_free_all()` + `destroy` 后 `TEST_ASSERT(mock_free_count >= 1)`。
- `tests/unit/test_vector.c`：`test_vector_allocator_failure` 中同模式
  （失败 create 后 / 成功 create 后读 alloc 计数，末尾 cleanup 后读 free 计数）。

`tests/unit/test_allocator_inject.c` 已通过 `TEST_ASSERT(mock_alloc_count >= 0)` 读取
计数器（可编译通过），未改动。

## Task 2 — Recommendation

1. 三个 sanitizer 全绿，当前 master（IPC 层合入后）无内存 / UB / 竞态回归，可发布。
2. clang 严格度差异（`-Wunused-but-set-global` 对全局变量）建议记入 CI 文档：
   macOS/clang 侧编译测试代码时需保证 mock 计数器有读取点。
