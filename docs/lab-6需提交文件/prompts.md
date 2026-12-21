# Lab6 AI 协作摘要（prompts.md）

- 使用工具：Claude Code（实际模型：DeepSeek-V4.1-Flash）
- 完整使用台账：`docs/ai-usage.md`

## 1. 实现首进程、独立内核栈、调度与生命周期（第一、二阶段，2026-12-21）

- **任务目标**：完成 Lab6 第一阶段的首进程、独立内核栈、进程分配与首次返回、调度与时钟抢占，以及第二阶段的 `fork`、`exit`、`wait`、`reparent`、资源回收和 `sleep/wakeup`。
- **对应 Spec 决策**：D1 进程状态机与独立 `KSTACK(i)`；D2 fork/exit/wait、ZOMBIE 保留和父进程退出时的过继；D3 睡眠等待通道与防止丢失唤醒。
- **提示词摘要**：“根据README、前置 Spec 等等相关文件，实现第一阶段的首进程、独立内核栈、调度器及抢占逻辑，实现第二阶段的 fork、exit、wait、sleep/wakeup 和资源回收。”
- **AI 实现方案**：
  - `src/kernel/proc/proc.c`：实现 `proc_init`、`proc_alloc`、`proc_free`、`proc_return`、`proc_make_first`、`proc_fork`、`proc_exit`、`proc_wait`、`proc_reparent`、`proc_try_wakeup`、`proc_sleep`、`proc_wakeup`、`proc_yield`、`proc_sched`、`proc_scheduler`。
  - `proc_alloc` 查找 `UNUSED` 槽位并返回带锁 PCB，设置 `kstack = KSTACK(i)`、`ctx.sp = kstack + PGSIZE`、`ctx.ra = proc_return`；新进程首次被调度时由 `proc_return` 释放进程锁并转入 `trap_user_return`。
  - `src/kernel/mem/kvm.c`：`kvm_init` 为 `N_PROC` 个 PCB 槽位分别申请并映射独立 `KSTACK(i)`。
  - `src/kernel/trap/trap_kernel.c`：时钟中断清除 SSIP 后调用 `proc_yield`；内核 trap 跨调度返回前恢复进入时的 `sepc/sstatus`。
  - `src/kernel/syscall/sysfunc.c`：实现 `sys_print_str`、`sys_print_int`（`num = %d`）、`sys_getpid`、`sys_fork`、`sys_wait`、`sys_exit`，保留 Lab5 的堆/mmap 校验。
  - **与后续修复的边界**：以上为提交 `bdae08c` 的初始实现；该版本的 `proc_sched` 尚未在 `swtch` 前后保存/恢复 `origin`，`myproc` 未用 `push_off/pop_off` 保护读取，`proc_fork` 也未统一持有 `wait_lk`。这些同步与中断保护问题由后续代码审查发现，并在第 3 节 `8e7232a` 中修复。
- **人工审查与判断依据**：按已填写的 `前置Spec.md` D1–D3、`README.md` 的调度/生命周期约束和新手辅助资料核对实现；重点确认只从 `RUNNABLE` 选择进程、ZOMBIE 不能调度、`wait(0)` 不写零地址、无子进程返回 `-1`，以及父子关系锁序避免互等。
- **采纳与修改过程**：初版 `proc_scheduler` 每次从槽位 0 扫描，测试 2 只得到 2 个 `level-3`，定位为低槽位让出后重复选中导致新子进程饿死；改为每 CPU 的 `sched_next[cpuid]` 轮转游标后通过。调度、wait/sleep 与进程锁的基本锁序按 Spec 约束实现，未通过降低断言或修改测试来规避失败；但 `proc_fork` 遗漏统一持有 `wait_lk`、`proc_sched` 未保存/恢复 `origin` 等问题仍然存在，后在代码审查中修复（见第 3 节）。
- **验证方法与结果**：在独立临时副本执行 `make build` 通过；官方测试 1 输出 `proczero: hello world!`，测试 2 得到 `level-1=1 / level-2=2 / level-3=4`，测试 3 输出 MMAP/HEAP/STACK、`num = 2`、`good boy!` 与结束标记；补充验证了 `wait(0)` 回收子进程、子进程改写用户变量不影响父进程、无子进程返回 `-1` 与 reparent 回收。记录见 `docs/ai-usage.md` 的 `AI-20261221-03`（后续提交 `bdae08c`）。

## 2. 实现时钟等待、睡眠锁与 `sys_sleep`（第三阶段，2026-12-21）

- **任务目标**：接通时钟等待、相对 tick 睡眠与睡眠锁，使 `sys_sleep` 可被用户程序调用并通过官方测试 4。
- **对应 Spec 决策**：D3 的 `sleep_space` 等待通道、持条件锁进入 `proc_sleep`、醒来重查条件以及不能丢失唤醒。
- **提示词摘要**：“根据README、前置 Spec 等等相关文件，实现第三阶段的时钟等待、睡眠锁及相关系统调用。”
- **AI 实现方案**：
  - `src/kernel/trap/timer.c`：`timer_update` 在 `sys_timer.lk` 下递增 ticks 后调用 `proc_wakeup(&sys_timer)`；`timer_wait(ntick)` 在条件锁下记录 `start = sys_timer.ticks`，以 `&sys_timer` 为等待通道循环 `proc_sleep`，被唤醒后重查 `sys_timer.ticks - start >= ntick`。
  - `src/kernel/syscall/sysfunc.c`：`sys_sleep` 用 `arg_uint64` 提取参数并调用 `timer_wait`；按 README 与函数声明统一使用 `uint64`。
  - `src/kernel/lock/sleeplock.c`：实现 `sleeplock_init`、`sleeplock_holding`、`sleeplock_acquire`、`sleeplock_release`；获取路径以内部自旋锁保护 `locked/pid` 的检查与更新，竞争失败经 `proc_sleep(lk, &lk->lock)` 阻塞，醒来循环重查，释放后 `proc_wakeup(lk)`。
  - **与后续修复的边界**：初始实现的 `sleeplock_holding` 直接读取 `locked/pid`，尚未使用内部自旋锁保护；该问题在第 3 节 `8e7232a` 中修复。
- **人工审查与判断依据**：对照 D3 关于等待对象（父进程 PCB、`sys_timer`、睡眠锁对象）与条件锁交接的要求，确认 `timer_wait` 使用相对 tick 差而非绝对截止值，`sleeplock` 不把内部自旋锁持有到睡眠阶段，所有等待都在醒来后重查条件。
- **采纳与修改过程**：采纳上述实现；旧注释中的 `uint32 ntick` 与 README/声明不一致，按实际接口采用 `uint64`。未改动测试与预期输出。
- **验证方法与结果**：临时副本构建通过；官方测试 4 输出 `Ready to sleep!`、`Ready to exit!`、`Child exit!`，临时在 `sys_sleep` 前后用 `timer_get_ticks()` 记录差值得到 `sleep tick diff = 30`（请求 30 ticks）；回归测试 2、3 保持通过；临时双进程 `sleeplock` 竞争测试观察到持有区间不交叉且 `sleeplock_holding` 返回值正确。记录见 `docs/ai-usage.md` 的 `AI-20261221-04`（后续提交 `bdae08c`）。

## 3. 代码审查后的四处修复与回归验证（2026-12-21）

- **任务目标**：修复代码审查发现的 `proc_sched` 中断状态、`myproc` 读取、`proc_fork` 锁序和 `sleeplock_holding` 同步问题，并验证修复前后的中断状态差异。
- **对应 Spec 决策**：D1 的调度约束与独立内核栈；D2/D3 的父子关系保护与睡眠条件锁交接；接口约束要求 `proc_sched` 切出时仅持当前进程锁。
- **提示词摘要**：“请阅读当前仓库的 CLAUDE.md、相关工作流文件、Lab6 的 README.md、前置Spec.md 及相关源码，在充分理解现有实现后，修复以下四处代码审查发现的问题。”并给出四项具体审查意见。
- **AI 分析与修改**：
  - `proc_sched`：在 `swtch` 前保存 `mycpu()->origin`，返回后重新调用 `mycpu()` 写回，支持跨核迁移；增加切出前 `intr_get() == 0` 断言，保留原有全部断言且不通过 `intr_on/intr_off` 掩盖问题。
  - `myproc`：改为 `push_off(); proc_t *p = mycpu()->proc; pop_off(); return p;`，避免读 hartid 与读 `proc` 之间被抢占迁移。
  - `proc_fork`：在 `proc_alloc` 前获取 `wait_lk`，失败时释放后返回 `-1`；成功路径在 `wait_lk -> child->lk` 锁序下完成资源复制和父子关系建立，完成资源初始化后将子进程状态设为 `RUNNABLE`，在仍持有子进程锁时保存 PID（`int pid = child->pid;`），随后先释放子进程锁，再释放 `wait_lk`。虽然先设置 `RUNNABLE` 后读取 PID，但此时仍持有子进程锁，其他 CPU 的调度器无法提前取得该锁并调度该进程，因此现有源码正确。
  - `sleeplock_holding`：用 `lk->lock` 内部自旋锁保护 `locked/pid` 读取，保留当前进程为空时返回 `false`。
- **人工审查与判断依据**：结合教师仓库 `master` 分支 `lab-ppt/Lab4-Lab6串讲.pdf` 第 16–18 页示例、`CLAUDE.md` 的锁和中断约束及源码调用链确认问题成立；修复只涉及允许修改的三个源码文件，不修改 Spec 决策、测试、Makefile 或编译参数。
- **采纳与修改过程**：四处问题均确认在基线 `bdae08c` 存在并已修复；对“在 `proc_alloc` 返回后再获取 `wait_lk`”的反向锁序方案明确拒绝，改为在调用前获取 `wait_lk`。
- **验证方法与结果**：临时副本对基线和修复版使用相同观测代码，进入内核后 `sys_sleep`、`sys_wait` 阻塞操作前后及内核时钟 `proc_yield` 前后的 SIE 均由修复前的 `0 → 1` 变为修复后的 `0 → 0`，`sleep ticks=30`；`make clean && make build` 无警告，官方测试 1–4 全部通过，另验证 31 个子进程占满进程表后的 fork 失败与回收复用、100 轮 fork/exit/wait、存活与 ZOMBIE 子进程过继、双进程睡眠锁互斥及内核态时钟抢占。记录见 `docs/ai-usage.md` 的 `AI-20261221-05`（提交 `8e7232a`）。
