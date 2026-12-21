# LAB-6 实验报告：单进程走向多进程——进程调度与生命周期

## 1. 实验目标

1. 将单用户进程内核扩展为多进程内核：引入 PCB 数组、进程锁、进程状态机与进程资源管理。
2. 为 `N_PROC` 个 PCB 槽位建立彼此独立的内核栈映射 `KSTACK(i)`，使进程切换时内核执行现场互不覆盖。
3. 实现基于循环扫描的调度器与时钟抢占：`proc_scheduler`、`proc_sched`、`proc_yield`、`proc_return`，并保持进程锁与中断状态在跨 `swtch` 时的正确交接。
4. 实现进程生命周期：`fork`、`exit`、`wait`、`reparent`、ZOMBIE 管理、资源回收与 PCB 复用。
5. 实现条件等待与唤醒：`proc_sleep`、`proc_wakeup`、时钟等待 `timer_wait`/`timer_update`、`sys_sleep` 以及睡眠锁 `sleeplock`。
6. 封装并验证 Lab6 新增系统调用：`print_str`、`print_int`、`getpid`、`fork`、`wait`、`exit`、`sleep`，保留 Lab5 的 `brk`/`mmap`/`munmap` 能力。

## 2. 实验内容

| 文件 | 新增或调整内容 |
| --- | --- |
| `src/kernel/proc/proc.c` | 实现 `proc_init`、`proc_alloc`、`proc_free`、`proc_return`、`proc_make_first`、`proc_fork`、`proc_yield`、`proc_reparent`、`proc_try_wakeup`、`proc_exit`、`proc_wait`、`proc_sleep`、`proc_wakeup`、`proc_sched`、`proc_scheduler` |
| `src/kernel/mem/kvm.c` | `kvm_init` 为 `N_PROC` 个 PCB 槽位预映射独立内核栈 `KSTACK(i)` |
| `src/kernel/trap/trap_kernel.c` | 时钟中断清除 SSIP 后调用 `proc_yield`；内核 trap 跨调度返回前恢复 `sepc/sstatus` |
| `src/kernel/trap/timer.c` | `timer_update` 每 tick 唤醒 `sys_timer` 通道；实现 `timer_wait` 按相对 tick 数等待 |
| `src/kernel/syscall/sysfunc.c` | 实现 `sys_print_str`、`sys_print_int`、`sys_getpid`、`sys_fork`、`sys_wait`、`sys_exit`、`sys_sleep`；保留 Lab5 堆/mmap 校验并移除临时调试输出 |
| `src/kernel/lib/cpu.c` | `myproc` 使用 `push_off/pop_off` 保护读取当前 CPU 的进程指针 |
| `src/kernel/lock/sleeplock.c` | 实现 `sleeplock_init`、`sleeplock_holding`、`sleeplock_acquire`、`sleeplock_release` |
| `src/kernel/main.c` | CPU0 按 `mmap_init → proc_init → proc_make_first → trap_kernel_init → trap_kernel_inithart` 顺序初始化，各核进入 `proc_scheduler` |

## 3. 实验原理

### 3.1 三种现场：trapframe、context 与内核栈

- **trapframe（`p->tf`）**：保存用户态进入内核时的通用寄存器、用户 PC（`user_to_kern_epc`）以及返回用户所需的内核页表、内核栈顶、trap 入口和 hartid。`user_vector` 把用户寄存器保存到 trapframe 后切换到内核页表，再进入 `trap_user_handler`。
- **context（`p->ctx`）**：保存内核执行流之间的续接现场，只有 `ra`、`sp` 与 callee-saved 寄存器 `s0`–`s11`。`swtch` 只负责这些寄存器之间的切换，不保存用户寄存器、不切换页表、也不执行 `sret`。
- **内核栈（`p->kstack`）**：保存进程在内核中执行时的局部变量和调用链。用户进程从用户态陷入内核时，`user_vector` 载入 `tf->user_to_kern_sp`（即 `p->kstack + PGSIZE`），使用该进程的独立内核栈；内核态发生中断时，`kernel_vector` 直接在当前 `sp` 上压栈，沿用被打断执行流的当前栈。若中断发生在调度器 `proc_scheduler` 执行期间，当前 CPU 的 `sp` 指向 `boot/entry.S` 启动时为其设置的 `CPU_stack`，此时使用该 CPU 的调度器栈，而不是某个进程的内核栈。

`swtch` 将控制流从调度器的 `cpu->ctx` 切到进程 `p->ctx`（或反向），而 `trap_user_return` 通过 trampoline 恢复用户 trapframe 并执行 `sret`。`proc_return` 是新进程第一次被调度时的内核入口：调度器持有 `p->lk` 切入 `proc_return`，由它释放进程锁后调用 `trap_user_return`。

### 3.2 调度与进程状态机

进程状态定义在 `enum proc_state` 中：`UNUSED`、`RUNNABLE`、`RUNNING`、`SLEEPING`、`ZOMBIE`。规则状态转换如下：

```mermaid
stateDiagram-v2
    [*] --> UNUSED
    UNUSED --> RUNNABLE: proc_make_first / proc_fork 初始化完成
    RUNNABLE --> RUNNING: proc_scheduler 选中
    RUNNING --> RUNNABLE: proc_yield
    RUNNING --> SLEEPING: proc_sleep
    SLEEPING --> RUNNABLE: proc_wakeup / proc_try_wakeup
    RUNNING --> ZOMBIE: proc_exit
    ZOMBIE --> UNUSED: proc_wait → proc_free
```

调度器只从 `RUNNABLE` 状态选择进程，不能调度 `ZOMBIE`、`UNUSED`、`SLEEPING` 或已经被其他 CPU 选为 `RUNNING` 的进程。`proc_scheduler` 使用每 CPU 的 `sched_next[cpuid]` 作为轮转扫描起点，避免低槽位进程在多次时间片后持续垄断 CPU。

### 3.3 时钟抢占与定时睡眠

M-mode 的 `timer_vector` 递增 `mtimecmp` 后触发 S-mode 软件中断；`trap_user_handler` 与 `trap_kernel_handler` 在 `IRQ_S_SOFTWARE` 分支调用 `timer_interrupt_handler`：

1. 仅 CPU0 在 `sys_timer.lk` 保护下更新全局 `ticks`，并调用 `proc_wakeup(&sys_timer)` 唤醒时钟等待者；
2. 每个 CPU 都执行 `w_sip(r_sip() & ~2)` 清除自身 SSIP；
3. 调用 `proc_yield()`：只有 `myproc() != NULL` 且 `p->state == RUNNING` 时才将当前进程置为 `RUNNABLE` 并切回调度器。

内核态 trap 若在 `trap_kernel_handler` 中被抢占并发生调度，返回前必须恢复本次进入时保存的 `sepc` 与 `sstatus`，否则其他进程运行后的 CSR 现场会覆盖当前 trap 的返回位置与中断状态。

`timer_wait(ntick)` 的参数是相对 tick 数。它在 `sys_timer.lk` 条件锁下记录起始 `ticks`，以 `&sys_timer` 为等待对象调用 `proc_sleep`；每次被唤醒后重新检查 `sys_timer.ticks - start >= ntick`，未达到则继续睡眠。

### 3.4 进程生命周期与锁协议

- **fork**：子进程拥有独立页表、用户物理页、trapframe、内核栈和 mmap 链表。子进程的 trapframe 从父进程复制后把 `a0` 改为 0，从而让父进程得到子 PID、子进程得到 0。
- **exit**：当前进程不能自行释放仍在使用的内核栈和上下文，因此先保存 `exit_code` 并进入 `ZOMBIE`，将子进程过继给 `proczero`，唤醒父进程，再切出 CPU。
- **wait**：在 `wait_lk` 条件下扫描子进程。有 ZOMBIE 时先保存 PID 和退出码、按需写回用户地址、调用 `proc_free` 回收；没有子进程返回 `-1`；有子进程但未退出则通过 `proc_sleep` 阻塞并在唤醒后重新扫描。
- **统一锁序**：父子关系、退出发布和等待扫描统一使用 `wait_lk`；锁顺序为 `wait_lk → 进程锁`，`proc_fork` 在调用 `proc_alloc` 前先获取 `wait_lk`，避免 `子进程锁 → wait_lk` 的反向锁序。
- **sleep/wakeup**：`proc_sleep(space, lock)` 在仍持有条件锁时获取当前进程锁，登记 `sleep_space` 与 `SLEEPING`，释放条件锁后仅持进程锁调用 `proc_sched`；恢复后清理 `sleep_space`、释放进程锁并重新获取条件锁，由调用者循环检查条件。等待者与唤醒者使用同一 `space` 匹配，避免检查条件与入睡之间的丢失唤醒。

### 3.5 睡眠锁与自旋锁的区别

自旋锁通过关中断与原子指令忙等，适合短临界区；睡眠锁在竞争失败时调用 `proc_sleep` 阻塞，让其他进程使用 CPU，适合可能持有较久的资源。`sleeplock_t` 含内部自旋锁 `lock`、外层占用标志 `locked`、名称与持有者 `pid`：

- 获取：持有内部自旋锁检查 `locked`；被占用时通过 `proc_sleep(lk, &lk->lock)` 交接内部锁并睡眠，醒来循环重查，成功时记录 `locked = 1` 与当前 PID；
- 释放：内部锁下检查持有者、清除状态，释放内部锁后调用 `proc_wakeup(lk)`；
- 持有判断：`sleeplock_holding` 使用内部自旋锁保护 `locked/pid` 的一致性读取。

## 4. 关键数据结构及进程状态转换

### 4.1 PCB（`proc_t`）

`proc_t` 的主要字段：

| 字段 | 作用 |
| --- | --- |
| `pid`、`name` | 进程标识与调试名称 |
| `lk` | 保护共享字段的 PCB 自旋锁 |
| `state`、`parent`、`exit_code`、`sleep_space` | 进程状态、父子关系、退出码、等待对象 |
| `pgtbl`、`tf` | 用户页表与用户现场 trapframe |
| `heap_top`、`heap_base`、`ustack_npage`、`mmap` | 用户堆/栈边界与 mmap 区域链 |
| `kstack`、`ctx` | 内核栈虚拟地址与内核上下文 |

### 4.2 独立内核栈布局

`mem/type.h` 中定义：

```c
#define KSTACK(procid) (TRAPFRAME - ((procid) + 1) * 2 * PGSIZE)
```

`kvm_init` 为每个 `proc_list[i]` 申请一个内核物理页并映射到 `KSTACK(i)`，相邻槽位之间间隔两个页面（实际仅映射一个页面，留出一个未映射间隔）。`proc_alloc` 为槽位 `i` 设置 `p->kstack = KSTACK(i)`、`ctx.sp = p->kstack + PGSIZE`。由于每个 PCB 使用不同内核栈，进程被抢占时留在内核栈上的局部变量、返回地址和 trap 现场不会被另一个进程覆盖。

### 4.3 `swtch` 与跨进程锁交接

`swtch(context_t *old, context_t *new)` 只保存/恢复 `ra`、`sp`、`s0`–`s11`。调度器选择进程时持有 `p->lk` 调用 `swtch(&mycpu()->ctx, &p->ctx)` 切入进程；两个方向的锁交接如下：

1. **调度器切入进程**：
   - 新进程第一次运行从 `proc_return` 进入，由 `proc_return` 释放调度器持有的 `p->lk`，再转向 `trap_user_return`；
   - 已有进程恢复执行时从 `proc_sched()` 内的 `swtch()` 返回，仍持有 `p->lk`；`proc_sched()` 返回到 `proc_yield` 或 `proc_sleep` 后由它们释放进程锁。
2. **进程切回调度器**：进程将状态改为 `RUNNABLE`/`SLEEPING`/`ZOMBIE` 后，`proc_sched()` 在持有 `p->lk`、仅持该锁且中断关闭时调用 `swtch(&p->ctx, &mycpu()->ctx)`，保存进程内核续接点并回到调度器保存的 `cpu->ctx`；调度器的 `swtch` 返回后清空 `mycpu()->proc`，调用 `spinlock_release(&p->lk)` 释放进程锁。
3. **`proc_exit` 的特殊性**：进程把状态改为 `ZOMBIE` 后调用 `proc_sched()` 切出，进入 `ZOMBIE` 后不会再次恢复执行，因此不会从 `proc_sched()` 返回；其 `p->lk` 在切回调度器后由调度器释放。

## 5. 实验设计与实现

### 5.1 进程池初始化与分配（`proc.c`）

- **`proc_init`**：初始化 `pid_lk`、`wait_lk`、`sched_next[NCPU]`，将 `global_pid` 设为 1，初始化所有 PCB 的自旋锁与字段为 `UNUSED`。
- **`alloc_pid`**：在 `pid_lk` 保护下从 `global_pid` 递增分配 PID，避免双核并发分配重复。
- **`proc_alloc`**：扫描 `proc_list`，逐个获取 PCB 锁并检查 `UNUSED`；命中后分配 PID、申请并清零一个用户区 trapframe 物理页、设置 `kstack = KSTACK(i)`、`ctx.ra = proc_return`、`ctx.sp = kstack + PGSIZE`，返回时仍持有该 PCB 锁。调用者在完成全部初始化后才将状态发布为 `RUNNABLE`。
- **`proc_free`**：要求调用者持有目标 PCB 锁且目标为 `ZOMBIE`；通过 `uvm_destroy_pgtbl` 释放私有 trapframe、用户物理页和各级页表页，逐个归还 mmap 节点，清空 PCB 字段，最后将状态置为 `UNUSED`。固定映射的内核栈属于 `kvm_init` 的资源，不在 `proc_free` 中释放。
- **`proc_return`**：首次调度入口。获取当前进程，检查 `p->lk` 已持有，释放 `p->lk` 后调用 `trap_user_return`。

### 5.2 首进程

`proc_make_first` 通过 `proc_alloc()` 创建根进程 `proczero`，因此其 PID 为 1。它建立 trapframe/trampoline 映射，映射 `TRAPFRAME - PGSIZE` 处的初始用户栈页，复制 `initcode` 到 `USER_BASE` 并设置可读写执行用户权限；初始化 `heap_top = heap_base = USER_BASE + PGSIZE`、`mmap = NULL`，设置用户入口 `USER_BASE` 和初始 `sp = TRAPFRAME`，最后发布 `RUNNABLE` 并释放 PCB 锁。`main` 完成 trap 初始化后由 `proc_scheduler` 首次切入 `proczero`。

### 5.3 调度器和抢占

- **`proc_scheduler`**：每个 CPU 的常驻循环，循环开始调用 `intr_on()`；从 `sched_next[cpuid]` 开始轮转扫描 PCB，获取 PCB 锁并确认 `state == RUNNABLE`，将其改为 `RUNNING`、更新轮转游标、设置 `mycpu()->proc = p`，在持有 PCB 锁的情况下调用 `swtch(&mycpu()->ctx, &p->ctx)` 切入进程。进程切回后清空 `mycpu()->proc` 并释放 PCB 锁。
- **`proc_sched`**：要求当前进程非空、状态不是 `RUNNING`、持有 `p->lk`、`noff == 1` 且中断关闭；保存切出前的 `mycpu()->origin`，`swtch` 返回后重新调用 `mycpu()` 写回 `origin`。
- **`proc_yield`**：在 PCB 锁内仅当当前状态为 `RUNNING` 时改为 `RUNNABLE` 并调用 `proc_sched`，返回后释放 PCB 锁。
- **`myproc`**：使用 `push_off()`/`pop_off()` 包住 `mycpu()->proc` 的读取，避免跨核迁移时读到错误 PCB；`cpu->proc` 在调度器阶段为 `NULL` 时仍安全返回 `NULL`。

### 5.4 fork 与用户地址空间复制

`proc_fork` 的执行顺序：

1. 获取当前父进程，先获取 `wait_lk`，再调用 `proc_alloc()`（统一锁序 `wait_lk → 子进程锁`）；`proc_alloc()` 返回 `NULL` 时释放 `wait_lk` 并返回 `-1`。
2. 设置子进程名称与 `parent`，通过 `proc_pgtbl_init` 建立独立用户页表。
3. 调用 `uvm_copy_pgtbl` 复制 `[USER_BASE, heap_top)` 的代码/数据/堆、已分配用户栈与各 mmap 区域的物理页并保持权限；通过 `proc_copy_mmap` 为子进程重新申请并深拷贝每个 mmap 链表节点。
4. 继承 `heap_top`、`heap_base`、`ustack_npage`，复制 trapframe 后将 `child->tf->a0 = 0`。
5. 所有资源与父子关系就绪后，在仍持有子进程锁时将状态设为 `RUNNABLE`，随后读取并保存 `child->pid`；再先释放子进程锁、后释放 `wait_lk`，返回子 PID。其他 CPU 的调度器必须取得子进程锁后才能调度该进程，因此不会看到尚未完成初始化或未保存 PID 的子进程。

### 5.5 exit、wait 与过继

- **`proc_exit(exit_code)`**：不允许 `proczero` 退出。按 `wait_lk → p->lk` 持锁，写入 `exit_code` 并把状态设为 `ZOMBIE`；调用 `proc_reparent(p)` 把自己所有子进程（包括已经是 `ZOMBIE` 的）的 `parent` 改为 `proczero`，若有被过继的 ZOMBIE 子进程则唤醒 `proczero`；随后在持有父进程锁的情况下调用 `proc_try_wakeup(parent)`，释放 `wait_lk` 后仅持当前 PCB 锁调用 `proc_sched`，不会返回用户代码。
- **`proc_wait(user_addr)`**：持有 `wait_lk` 扫描子进程。找到 ZOMBIE 子进程时先保存其 PID 和 `exit_code`；若 `user_addr != 0` 则用 `uvm_copyout` 写回退出码，`wait(0)` 跳过写回；调用 `proc_free` 回收并返回子 PID。没有子进程时返回 `-1`；有子进程但都不是 ZOMBIE 时调用 `proc_sleep(p, &wait_lk)` 阻塞并重新扫描。
- **`proc_try_wakeup(p)`**：调用者持有目标 `p->lk`；若 `p->state == SLEEPING` 且 `p->sleep_space == p`（父进程等待子进程退出），将 `p` 改为 `RUNNABLE` 并清空 `sleep_space`。

### 5.6 sleep/wakeup 与时钟等待

- **`proc_sleep(sleep_space, lock)`**：条件锁 `lock` 由调用者持有。先获取当前进程锁 `p->lk`，设置 `sleep_space` 和 `SLEEPING`，释放条件锁后调用 `proc_sched`；被唤醒恢复后持有进程锁，清空 `sleep_space`、释放进程锁并重新获取条件锁，返回调用者继续检查条件。
- **`proc_wakeup(sleep_space)`**：遍历所有 PCB，在各自 `p->lk` 下将所有 `SLEEPING` 且等待同一 `sleep_space` 的进程改为 `RUNNABLE` 并清空等待对象。
- **`timer_update` / `timer_wait`**：`timer_update` 持有 `sys_timer.lk` 递增 ticks 后调用 `proc_wakeup(&sys_timer)`；`timer_wait(ntick)` 在同一条件锁下记录起点并通过 `proc_sleep(&sys_timer, &sys_timer.lk)` 等待，每次醒来重查经过的 tick 数，直到不少于请求值。
- **`sys_sleep`**：从 trapframe 的 `a0` 使用 `arg_uint64` 提取 `uint64 ntick`，调用 `timer_wait(ntick)` 并返回 0。

### 5.7 睡眠锁

`sleeplock_init` 初始化内部锁与状态；`sleeplock_acquire` 在内部锁保护下检查 `locked`，若忙则调用 `proc_sleep(lk, &lk->lock)` 阻塞，醒来后循环重查，成功时置 `locked = 1`、记录持有者 PID 并释放内部锁；`sleeplock_release` 在内部锁下验证持有者、清除状态，释放内部锁后调用 `proc_wakeup(lk)`；`sleeplock_holding` 用内部锁保护读取并返回当前进程是否持有。

### 5.8 系统调用实现

`syscall()` 从 `p->tf->a7` 取系统调用号并通过跳转表调用服务函数，结果写入 `p->tf->a0`：

- `sys_print_str` 使用 `STR_MAXLEN + 1` 缓冲区复制用户字符串并保证终止；
- `sys_print_int` 输出 `num = %d`；
- `sys_getpid` 返回 `myproc()->pid`；
- `sys_fork`、`sys_wait`、`sys_exit`、`sys_sleep` 分别转发到 `proc_fork`、`proc_wait`、`proc_exit`、`timer_wait`；
- Lab5 的 `sys_brk`、`sys_mmap`、`sys_munmap` 保留原有边界与映射逻辑；Lab6 测试 3 的预期输出不包含调试日志，因此移除了临时调试打印。

## 6. 关键代码分析

### 6.1 `proc_sched` 的中断状态保护

```c
void proc_sched()
{
    proc_t *p = myproc();
    assert(p != NULL, "proc_sched: no current proc");
    assert(p->state != RUNNING, "proc_sched: process is still RUNNING");
    assert(spinlock_holding(&p->lk), "proc_sched: proc lock not held");
    assert(mycpu()->noff == 1, "proc_sched: holding extra spinlocks");
    assert(intr_get() == 0, "proc_sched: interrupts enabled");

    int saved_origin = mycpu()->origin;
    swtch(&p->ctx, &mycpu()->ctx);
    mycpu()->origin = saved_origin;
}
```

`origin` 与 `noff` 共同决定 `pop_off()` 是否恢复 `SIE`。`origin` 只在 `push_off()` 使 `noff` 从 0 变为 1 时记录；调度器循环先执行 `intr_on()`，随后获取进程锁时会把当前 CPU 的 `origin` 改写为 1。若不在 `swtch` 前保存 `origin`，已有进程恢复后由 `proc_yield` 或 `proc_sleep` 释放进程锁时，`pop_off()` 会依据被覆盖的 `origin` 错误开启中断。`swtch` 返回后重新调用 `mycpu()` 是为了在跨核迁移后写回当前 CPU 的 `cpu_t`。

### 6.2 调度器锁交接与轮转

```c
spinlock_acquire(&p->lk);
if (p->state == RUNNABLE)
{
    p->state = RUNNING;
    sched_next[cpuid] = (i + 1) % N_PROC;
    mycpu()->proc = p;
    swtch(&mycpu()->ctx, &p->ctx);
    mycpu()->proc = NULL;
    spinlock_release(&p->lk);
    break;
}
spinlock_release(&p->lk);
```

调度器持有 `p->lk` 切入进程：首次运行由 `proc_return` 释放进程锁；已有进程再次被调度时从 `proc_sched()` 内的 `swtch()` 返回，仍持有进程锁，随后由 `proc_yield` 或 `proc_sleep` 释放。`proc_exit` 将状态置为 `ZOMBIE` 后切出，不会再次恢复执行。反过来，进程持锁切回调度器后，调度器自身的 `swtch` 调用返回，清空 `mycpu()->proc` 并释放进程锁。轮转游标使下一次扫描从后续槽位开始，避免低槽位进程长期占用 CPU，也避免新 `fork` 子进程长期得不到运行机会。

### 6.3 `proc_sleep` 的条件锁交接

```c
spinlock_acquire(&p->lk);
assert(p->state == RUNNING, "proc_sleep: process is not RUNNING");
p->sleep_space = sleep_space;
p->state = SLEEPING;
spinlock_release(lock);
proc_sched();
p->sleep_space = NULL;
spinlock_release(&p->lk);
spinlock_acquire(lock);
```

调用者先持有保护条件的 `lock`；`proc_sleep` 在释放 `lock` 前已经取得进程锁并登记等待状态，切出时仅持当前进程锁。恢复后先清理等待对象、释放进程锁，再重新获得原条件锁，调用者通过循环重新判断真实条件，防止丢失唤醒与多进程竞争。

### 6.4 `proc_fork` 的锁序与发布

```c
spinlock_acquire(&wait_lk);
proc_t *child = proc_alloc();
if (child == NULL)
{
    spinlock_release(&wait_lk);
    return -1;
}
/* 复制页表、mmap、trapframe 与边界字段 */
child->state = RUNNABLE;
int pid = child->pid;
spinlock_release(&child->lk);
spinlock_release(&wait_lk);
return pid;
```

`wait_lk` 在 `proc_alloc` 之前获取，`proc_exit`、`proc_wait`、`proc_reparent` 也遵循 `wait_lk → 进程锁` 顺序，避免父子关系路径形成锁环；所有资源初始化完成后才将状态设为 `RUNNABLE`，随后在仍持有子进程锁时读取并保存 `child->pid`，先释放子进程锁、再释放 `wait_lk`。由于其他 CPU 的调度器必须先取得 `child->lk` 才能调度子进程，这一顺序不会暴露半初始化进程。

## 7. 官方测试及结果分析

全部测试均使用最新提交 `8e7232a` 的代码，在独立临时副本中替换 `src/user/initcode.c` 后实际执行 `make -s build`/`make -s run`（QEMU 双核）获得；正式仓库默认测试入口未改动。

### 7.1 测试 1：proczero 启动与 hello world

测试程序调用 `SYS_getpid`，当 PID 为 1 时打印 `\nproczero: hello ` 与 `world!\n`。

实际输出：

```text
===== make success! =====
cpu 0 is booting!
cpu 1 is booting!

proczero: hello world!
```

结果：`proczero` 获得 PID 1，`getpid`、`print_str` 与首次调度返回路径正常。

![官方测试 1](lab-6需提交文件/tests/official-test-1.png)

### 7.2 测试 2：fork tree

测试程序打印 `level-1!` 后执行两次 `SYS_fork`，各层分别在 fork 前后输出。

实际输出：

```text
===== make success! =====
cpu 0 is booting!
cpu 1 is booting!
level-1!
level-2!
level-2!
level-3!
level-3!
level-3!
level-3!
```

计数：`level-1 = 1`、`level-2 = 2`、`level-3 = 4`。两个 CPU 输出的先后顺序允许交错，本测试的层次计数符合预期。

![官方测试 2](lab-6需提交文件/tests/official-test-2.png)

### 7.3 测试 3：fork/exit/wait/mmap

测试程序在 fork 前建立 mmap 区域和堆区域，并准备 `STACK_REGION` 字符串字面量；子进程打印 mmap 内容、堆内容与字符串后以退出码 1234 退出，父进程 `wait` 获取退出码后打印子 PID 与 `good boy!`。

实际输出：

```text
===== make success! =====
cpu 0 is booting!
cpu 1 is booting!

--------test begin--------
child proc: hello!
MMAP_REGION
HEAP_REGION
STACK_REGION

parent proc: hello!
num = 2
good boy!
--------test end----------
```

结果：子进程能够正确读取父进程已有的 mmap 区域、堆区域及字符串数据，父进程成功取得子进程 PID（输出 `num = 2`）和退出状态 1234，输出 `good boy!`，测试开始与结束标记完整。其中 `STACK_REGION` 为字符串字面量，仅凭该输出不能断言用户栈数据已完成深拷贝；读取父进程数据也不能单独证明父子进程之间的写入隔离，用户栈数据复制与写入隔离需通过额外测试验证。此前补充测试验证过子进程改写用户变量不影响父进程（见 `docs/ai-usage.md` 的 `AI-20261221-03`），但该结果不属于官方测试 3，也不能替代用户栈数据的专项验证。

![官方测试 3](lab-6需提交文件/tests/official-test-3.png)

### 7.4 测试 4：sleep/wakeup

测试程序子进程调用 `SYS_sleep(30)` 后退出，父进程使用 `SYS_wait(0)` 等待回收。按 README 要求，在临时副本的 `sys_sleep` 中临时增加 `timer_get_ticks()` 前后差值输出；正式提交源码中不保留该调试输出。

实际输出：

```text
===== make success! =====
cpu 0 is booting!
cpu 1 is booting!
Ready to sleep!
sleep tick diff = 30
Ready to exit!
Child exit!
```

结果：输出顺序正确，睡眠前后实际 tick 差为 30，不少于请求的 30 ticks；`wait(0)` 成功回收子进程。

![官方测试 4](lab-6需提交文件/tests/official-test-4.png)

## 8. 自主测试及结果分析

自主测试选择“进程表占满后的 fork 失败处理及资源回收复用”，程序依次验证：

1. 无子进程时 `wait(0)` 返回 `-1`；
2. 根进程占用一个 PCB 槽位后成功创建 31 个子进程；
3. 子进程执行 `exit(42)` 后父进程暂不回收，测试设计希望子进程以 `ZOMBIE` 状态占用 PCB；
4. 进程表占满时再次 `fork` 返回 `-1`，且不泄漏 `wait_lk`；
5. 父进程逐个 `wait`，31 个返回 PID 均与创建时记录匹配且退出状态均为 42；
6. 全部回收后再次 `wait(0)` 返回 `-1`；
7. 再次 `fork` 并回收退出码 7 的子进程，确认 PCB 可复用；
8. 连续完成 100 轮 `fork/exit/wait`。

实际输出：

```text
===== make success! =====
cpu 0 is booting!
cpu 1 is booting!
wait_no_child: PASS
create_31_children: PASS
num = 31
fork_when_full: PASS
wait_reap_children: PASS
num = 31
wait_after_reap: PASS
fork_after_reap: PASS
repeat_100_cycles: PASS
self-test: ALL PASS
```

结果：全部检查 PASS，无 panic、无卡死。测试通过 `SYS_sleep(10)` 为子进程提供退出机会，但固定等待 10 ticks 本身不严格保证所有子进程在该时刻均已进入 `ZOMBIE`；额外 `fork` 返回 `-1` 可以验证此时进程表已满。独立复审曾通过临时内核插桩观测到 `full: 31 ZOMBIE children`，该结果属于补充观测，不是本测试程序自身输出，也未加入截图。测试源码、原理说明与结果分析见 `lab-6需提交文件/tests/self-test.md`，截图如下：

![自主测试](lab-6需提交文件/tests/self-test.png)

## 9. 遇到的问题与解决方法

### 9.1 调度器固定起点导致新子进程饿死

初版 `proc_scheduler` 每次从 `proc_list[0]` 扫描。测试 2 中双核分别反复选中低槽位进程，导致新 fork 的 `level-3` 子进程只输出 2 次。根因是没有任何轮转状态，刚让出的低槽位进程又立即成为下一次扫描的第一个 `RUNNABLE`。修复为每 CPU 保存 `sched_next[cpuid]` 并在选中后将游标移动到下一个槽位，测试 2 随后稳定得到 `1/2/4`。

### 9.2 初始化顺序与中断开启时机

合并教师 Lab6 骨架初期保留了本地 `main.c` 中 trap 初始化在进程初始化之前的顺序。`trap_kernel_inithart()` 会调用 `intr_on()`，在 `proc_init`/`proc_make_first` 尚未完成时打开中断可能使时钟路径遇到空 PCB。调整为 `mmap_init → proc_init → proc_make_first → trap_kernel_init → trap_kernel_inithart`，与教师 Lab6 骨架一致。

### 9.3 代码审查发现的中断状态与锁问题

后续代码审查基于教师串讲第 16–18 页和前置 Spec 发现并修复了四处问题：

| 问题 | 根因 | 修复 |
| --- | --- | --- |
| `proc_sched` 未保存/恢复 `origin` | 调度器重新获取进程锁覆盖 `cpu->origin`，进程恢复后 `pop_off` 错误开启 SIE | `swtch` 前保存 `mycpu()->origin`，返回后重新调用 `mycpu()` 写回，并增加中断关闭断言 |
| `myproc` 未关闭中断 | 读 hartid 与读 `cpus[hartid].proc` 之间可能被抢占/迁移 | 用 `push_off/pop_off` 包住 `mycpu()->proc` 的读取 |
| `proc_fork` 未统一使用 `wait_lk` | 与 `proc_exit/proc_wait/proc_reparent` 的父子关系锁保护不一致 | 在 `proc_alloc` 前获取 `wait_lk`，失败释放；成功按 `wait_lk → child->lk` 顺序完成，先设置 `RUNNABLE` 并在持有子锁时保存 PID，再先释放子锁、后释放 `wait_lk` |
| `sleeplock_holding` 缺少内部锁 | 直接读 `locked/pid` 存在并发读写风险 | 使用 `lk->lock` 内部自旋锁保护一致性读取 |

其中 `origin` 问题的修复前后观测结果（临时副本在进入内核后插入观测代码）：

```text
修复前（bdae08c）：
SIE sys_sleep: before=0 after=1; sleep ticks=30
SIE sys_wait: before=0 after=1
SIE proc_yield: before=0 after=1

修复后（8e7232a）：
SIE sys_sleep: before=0 after=0; sleep ticks=30
SIE sys_wait: before=0 after=0
SIE proc_yield: before=0 after=0
```

四组官方测试未暴露该问题，因为用户输出仍可能正确；增加 `assert(intr_get() == 0)`、`noff == 1` 检查与 SIE 对照观测后才能够稳定复现与验证。详细分析见 `lab-6需提交文件/reflection.md`。

### 9.4 fork 失败路径的锁释放

进程表占满时 `proc_alloc()` 返回 `NULL`。若此时遗漏 `spinlock_release(&wait_lk)`，同一 CPU 后续再次获取 `wait_lk` 时 `spinlock_holding` 为真，会触发 `panic("acquire")`；若执行流运行在其他 CPU，则该 CPU 会在 `spinlock_acquire` 的 `__sync_lock_test_and_set` 循环中持续自旋等待。通过自主测试中的 31 个子进程占满进程表后额外 `fork` 返回 `-1`，再执行 31 次 `wait` 与 PCB 复用，验证了失败路径未泄漏锁。

## 10. 实验总结与心得

本次实验完成了从单进程到多进程的核心基础设施：

- **现场与栈**：trapframe、context 与内核栈分别服务于用户/内核往返、内核调度切换与内核调用链；独立 `KSTACK(i)` 是多进程稳定运行的前提。
- **调度与抢占**：`proc_scheduler`、`proc_sched`、`proc_yield` 与 `proc_return` 构成完整的调度闭环；跨 `swtch` 的进程锁交接和 `origin/noff` 中断状态管理必须精确配合，不能只关注可见输出。
- **生命周期**：`fork` 需要语义复制而非简单 `memcpy`，页表、物理页、trapframe、mmap 链表和边界字段都要独立；`exit` 保留 ZOMBIE 供父进程读取退出信息，`wait` 回收并复用 PCB，父进程退出时存活与 ZOMBIE 子进程都必须过继给 `proczero`。
- **同步与等待**：条件锁协议下 `proc_sleep` 的锁交接、等待对象登记和醒来后循环重查是防止丢失唤醒的关键；睡眠锁建立在自旋锁与进程睡眠之上，适合保护较长时间持有的资源。
- **验证方法**：除官方测试外，针对边界和内核不变量增加了进程表容量、100 轮生命周期、过继、睡眠锁竞争以及 SIE 状态对照测试，这类专项验证能够发现仅凭用户输出无法暴露的内核状态错误。
