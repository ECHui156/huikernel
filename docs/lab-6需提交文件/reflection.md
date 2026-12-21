# Lab6 反思：一次代码审查发现的中断状态保存问题

## 1. 原有设计决策

`前置Spec.md` 的 D1 规定了进程状态机与调度约束：调度器只能从 `RUNNABLE` 状态选择进程，`RUNNING → RUNNABLE` 由 `proc_yield` 触发，每个 PCB 使用独立且已映射的 `KSTACK(i)`。D2、D3 进一步规定：

- `fork` 要复制独立的用户页表、物理页、trapframe 和 mmap 链表；
- `exit` 先进入 `ZOMBIE`，由父进程 `wait` 回收；
- `wait`、`sleep`、睡眠锁通过条件锁与 `proc_sleep` 交接进入阻塞；
- 调度切出时只能持有当前进程锁，不能携带其他自旋锁。

接口约定同时要求 `proc_sched()` 在切出时保持正确的内核上下文和进程锁交接。教师仓库 `master` 分支的 `lab-ppt/Lab4-Lab6串讲.pdf` 第 16–18 页给出了 `proc_scheduler`、`myproc`、`proc_fork` 的参考实现，并特别说明 `proc_sched` 切出时“仅持进程锁、中断关闭且 `noff == 1`，保存 `origin`，恢复后写回当前 CPU”。

## 2. AI 初始实现及存在的问题

AI 在提交 `bdae08c` 中实现了调度与生命周期。`proc_sched()` 的初始代码为：

```c
void proc_sched()
{
    proc_t *p = myproc();
    assert(p != NULL, "proc_sched: no current proc");
    assert(p->state != RUNNING, "proc_sched: process is still RUNNING");
    assert(spinlock_holding(&p->lk), "proc_sched: proc lock not held");
    assert(mycpu()->noff == 1, "proc_sched: holding extra spinlocks");

    swtch(&p->ctx, &mycpu()->ctx);
}
```

这段实现正确保存了进程上下文并完成了锁交接，但没有保存和恢复当前执行流对应的 `cpu->origin`。同一轮实现中还存在三个相关问题：

1. `myproc()` 先读取 hartid 再读取 `cpus[hartid].proc`，中间若发生抢占迁移可能读错 PCB；
2. `proc_fork()` 只在持有子进程锁时建立父子关系，没有像 `proc_exit`/`proc_wait`/`proc_reparent` 一样持有 `wait_lk`；
3. `sleeplock_holding()` 未用内部自旋锁保护 `locked/pid` 读取。

其中 `origin` 问题优先级最高，因为进程控制流表面正常，却会在内核陷阱路径中留下错误的中断状态。

## 3. 问题发现过程

在完成全部官方测试和扩展测试后，代码审查以教师串讲第 16–18 页和 `前置Spec.md` 的锁/中断约束重新核对 `proc.c`、`cpu.c` 和 `sleeplock.c`，确认该问题在 `bdae08c` 仍然存在。

随后在独立临时副本中增加观测代码（不修改正式源码），进入内核后分别在 `sys_sleep`、`sys_wait` 的阻塞操作前后，以及时钟中断调用 `proc_yield()` 前后读取 `intr_get()`，比较修复前后的中断状态。这里的“前后”均指进程已陷入内核之后的 SIE 状态，而非用户态执行 `ecall` 之前的状态。得到：

| 检查位置 | 修复前（`bdae08c`） | 修复后（`8e7232a`） |
|---|---|---|
| 内核内 `sys_sleep` 阻塞前后 SIE | 0 → 1 | 0 → 0 |
| 内核内 `sys_wait` 阻塞前后 SIE | 0 → 1 | 0 → 0 |
| 内核内时钟 `proc_yield` 前后 SIE | 0 → 1 | 0 → 0 |
| `proc_sched` 切出时 | `noff=1 intr=0` | `noff=1 intr=0` |

这说明四组官方测试虽然输出正确，仍未覆盖内核中断状态被错误打开的问题。

## 4. 根本原因分析

### 4.1 `push_off`、`pop_off`、`noff` 与 `origin` 的关系

项目使用嵌套计数维护“关中断深度”：

- `push_off()`：读取当前 `SIE` 保存到 `old`，执行 `intr_off()`；若 `cpu->noff == 0`，把 `old` 记录到 `cpu->origin`；然后 `cpu->noff++`。
- `pop_off()`：要求当前中断关闭且 `noff >= 1`，执行 `cpu->noff--`；只有 `noff == 0 && origin == 1` 时才调用 `intr_on()`。

因此 `origin` 保存的是最外层关中断操作（`noff` 从 0 变为 1 时）之前的中断状态，即本执行流原本是否允许中断。`noff` 是每 CPU 的嵌套计数，`origin` 也必须跟随当前执行流，而不是被别的执行流覆盖。

### 4.2 为什么 `swtch` 前需要保存 `origin`

`push_off()` 只在第一次进入嵌套关中断区域（`noff` 从 0 增加到 1）时记录 `origin`：

```c
int old = intr_get();
intr_off();
cpu_t *cpu = mycpu();
if (cpu->noff == 0)
    cpu->origin = old;
cpu->noff++;
```

进程在陷阱路径中通常处于 `SIE = 0`，进入各阻塞/让出路径时的情况如下：

- `proc_yield` 在获取当前进程锁时由 `push_off()` 从 `noff == 0` 进入关中断区域并记录 `origin = 0`（此前的 `myproc()` 仅短暂成对执行 `push_off()/pop_off()`）；
- `proc_sleep` 进入时已经持有条件锁，再获取 `p->lk` 属于嵌套加锁，`noff` 从 1 增到 2，不会覆盖 `origin`；
- `proc_exit` 先获取 `wait_lk`，随后获取 `p->lk`，同样属于嵌套加锁，不会覆盖 `origin`。

三条路径在调用 `proc_sched()` 前都会释放多余锁，确保仅持有当前进程锁、`noff == 1` 且中断关闭。随后 `proc_sched()` 调用 `swtch()` 离开当前 CPU。

调度器重新选择已有进程时，调度器循环先执行 `intr_on()`，再通过 `spinlock_acquire(&p->lk)` 获取进程锁。此时 `push_off()` 看到 `SIE = 1` 且 `noff == 0`，把当前 CPU 的 `origin` 改写为 `1`。进程从 `proc_sched()` 内的 `swtch()` 恢复后仍持有进程锁，随后由 `proc_yield` 或 `proc_sleep` 执行 `spinlock_release(&p->lk)`，触发 `pop_off()`；由于 `noff` 回到 0 且 `origin == 1`，错误地执行 `intr_on()`，使原本在内核陷阱路径中应当保持关闭的 `SIE` 被打开。

`swtch` 只保存/恢复 `ra`、`sp`、`s0`–`s11`，不会保存 CPU 的 CSR 或 `cpu->origin`，因此必须在 `swtch` 前后手工保存和恢复 `origin`。

### 4.3 为什么返回后要重新调用 `mycpu()`

进程可能被调度到另一个 CPU 上继续执行。切换前缓存的 `cpu_t *` 指针指向旧 CPU 的静态结构，写回它会修改错误的 CPU。因此修复代码在 `swtch` 返回后重新调用 `mycpu()`，按当前 hartid 定位当前 CPU 再写回 `origin`：

```c
int saved_origin = mycpu()->origin;
swtch(&p->ctx, &mycpu()->ctx);
mycpu()->origin = saved_origin;
```

## 5. 修复方案

修复提交为 `8e7232a`（相对于 `bdae08c`），`proc_sched()` 修改如下：

- 保留原有 `p != NULL`、`p->state != RUNNING`、持有 `p->lk`、`noff == 1` 等断言；
- 增加 `assert(intr_get() == 0, "proc_sched: interrupts enabled")`，明确切出前中断必须关闭；
- 局部变量保存 `mycpu()->origin`；
- `swtch` 返回后重新调用 `mycpu()` 并恢复保存的 `origin`。

没有额外调用 `intr_on()` 或 `intr_off()` 进行掩盖，也没有修改调度器选择算法、进程锁或睡眠协议；其余三处同时修复：

- `myproc()` 用 `push_off()/pop_off()` 包住 `mycpu()->proc` 的读取；
- `proc_fork()` 在调用 `proc_alloc()` 前获取 `wait_lk`，失败时释放，成功时按 `wait_lk -> child->lk` 顺序完成，在持有子进程锁时将状态设为 `RUNNABLE` 并保存 PID，随后先释放子锁再释放 `wait_lk`；
- `sleeplock_holding()` 使用内部 `lk->lock` 保护对 `locked/pid` 的读取。

## 6. 修复前后的验证结果

### 6.1 中断状态对照

在临时副本中对基线 `bdae08c` 和修复后 `8e7232a` 使用相同观测代码，得到：

```text
基线 bdae08c：
proc_sched: noff=1 intr=0
SIE sys_sleep: before=0 after=1; sleep ticks=30
SIE sys_wait: before=0 after=1
SIE proc_yield: before=0 after=1

修复后 8e7232a：
proc_sched: noff=1 intr=0
SIE sys_sleep: before=0 after=0; sleep ticks=30
SIE sys_wait: before=0 after=0
SIE proc_yield: before=0 after=0
```

### 6.2 官方测试与专项验证

- 修复后在当前仓库执行 `make clean && make build`，退出码 0，无 warning/error；
- 四组官方测试全部通过：测试 1 输出 `proczero: hello world!`，测试 2 为 `level-1/2/3 = 1/2/4`，测试 3 输出三个区域、`num = 2`、`good boy!`，测试 4 输出 `Ready to sleep!`、`Ready to exit!`、`Child exit!`，睡眠前后 tick 差为 30；
- 额外验证 `proc_fork` 进程表占满时失败返回 `-1`、释放 `wait_lk` 后能继续 `wait` 和复用 PCB；100 轮 `fork/exit/wait` 连续通过；父进程退出时存活与 ZOMBIE 子进程均正确过继；双进程竞争同一睡眠锁时互斥且 `sleeplock_holding` 返回正确；内核态计时器抢占测试返回 `SIE_after=0`。

## 7. 对 Spec 设计与 AI 辅助编程的反思

1. **输出正确不等于内核不变量正确。** 四组官方测试主要观察用户输出和进程行为，没有直接检查 `SIE`、`noff`、`origin` 等内核控制状态。若只以测试输出作为验收依据，`proc_sched` 的 `origin` 覆盖问题会被隐藏。
2. **Spec 约束要落实为可检查的不变量。** “切出时只持当前进程锁”和“内核路径保持中断状态一致”应当转化为 `assert(spinlock_holding(...))`、`assert(mycpu()->noff == 1)`、`assert(intr_get() == 0)` 以及临时观测测试；这比事后根据偶发症状推断更可靠。
3. **AI 生成的控制流代码需要人工沿锁与中断路径复核。** AI 容易完成表面上的上下文切换和锁配对，但 `origin` 这种跨 `swtch` 的隐藏状态、跨核 `mycpu()` 指针有效性以及条件锁交接顺序，需要结合汇编、CSR 和调用链逐项审查。
4. **本次没有修改 Spec 去迁就实现。** 问题属于实现违反了既有的调度和锁约束，修复代码后重新验证即可；同时不应通过额外 `intr_on/intr_off` 或弱化断言来掩盖问题。
5. **后续改进方向。** 对涉及上下文切换、跨核调度和锁交接的模块，保留不变量断言与专项观测测试（如 SIE 前后值、tick 差、进程表占满与 100 轮回收），比只保留最终输出截图更能发现状态泄漏与并发边界错误。
