# LAB-4 实验报告：第一个用户进程的诞生

## 1. 实验目标

1. 在 lab3 内核的基础上创建并运行第一个用户态进程 `proczero`，完成从 S-mode 到 U-mode 的首次进入
2. 建立用户地址空间：用户代码/数据、用户栈、trapframe、trampoline 与进程内核栈的映射
3. 实现用户态 trap 的完整 U→S→U 往返：`user_vector` 保存现场、`trap_user_handler` 分发、`trap_user_return` 准备返回、`user_return` 恢复现场并执行 `sret`
4. 实现 `SYS_helloworld` 系统调用，正确处理 `ecall` 的返回 PC 更新，使返回后继续执行 `ecall` 的下一条指令
5. 支持用户态下的时钟中断与 UART 中断：中断处理后恢复原 PC 和用户现场，回到用户循环

## 2. 实现内容

| 文件 | 新增实现 |
| --- | --- |
| `src/kernel/proc/proc.c` | `proc_pgtbl_init` 创建用户页表并映射 `TRAPFRAME`/`TRAMPOLINE`；`proc_make_first` 准备首进程资源、初始 trapframe、内核栈与首次 `swtch` |
| `src/kernel/mem/kvm.c` | `kvm_init` 在内核页表中增加 `TRAMPOLINE` 与 `KSTACK(0)` 映射 |
| `src/kernel/trap/trap_user.c` | 实现 `trap_user_handler` 与 `trap_user_return`，处理用户态 `ecall`、时钟/UART 中断与返回用户态 |
| `src/kernel/trap/trap_kernel.c` | 修复内核 trap 处理中的原因码截断：使用完整 `scause` 原因码，并在访问 16 项错误信息数组前检查下标 |
| `src/kernel/lib/print.c` | 统一 `%p` 为 64 位带 `0x` 十六进制输出、`%x` 为 32 位十六进制，保证地址与 `trap_id` 打印宽度正确 |
| `src/user/initcode.c` | 用户测试程序：连续发出两次 `SYS_helloworld` 后进入 `while (1)` 用户循环 |

### 2.1 首进程与用户地址空间

`proc_pgtbl_init(trapframe)` 从内核区申请一页作为用户页表根，清零后建立两个固定映射：

- `TRAPFRAME` → trapframe 物理页，权限 `PTE_R | PTE_W`，**不加 `PTE_U`**；
- `TRAMPOLINE` → `trampoline` 代码页，权限 `PTE_R | PTE_X`，**不加 `PTE_U`**。

这两页用于 S-mode 跳板在用户页表和内核页表之间切换，不能让 U-mode 直接访问或修改；用户代码页和用户栈才需要 `PTE_U`。

`proc_make_first()` 依次准备 `proczero` 的运行条件：

- 设置 `pid = 0`，分配 trapframe 物理页并调用 `proc_pgtbl_init` 建立用户页表；
- 在 `TRAPFRAME - PGSIZE` 处映射一页用户栈（`PTE_R | PTE_W | PTE_U`），设置 `ustack_npage = 1`；
- 检查 `initcode_len <= PGSIZE`，把 `initcode` 裸二进制镜像复制到新申请的一页，并映射到 `USER_BASE`（`0x1000`，权限 `PTE_R | PTE_W | PTE_X | PTE_U`），设置 `heap_top = USER_BASE + PGSIZE`；
- 设置初始用户现场：`tf->user_to_kern_epc = USER_BASE`、`tf->sp = TRAPFRAME`；
- 设置内核栈和首次切换入口：`kstack = KSTACK(0)`、`ctx.sp = kstack + PGSIZE`、`ctx.ra = trap_user_return`；
- 设置 `mycpu()->proc = &proczero` 后调用 `swtch(&mycpu()->ctx, &proczero.ctx)`。

用户地址空间最低页 `[0, USER_BASE)` 不映射；布局从高地址到低地址依次为 trampoline、trapframe、用户栈，低地址从 `USER_BASE` 开始放代码和数据。`kvm_init()` 同时在内核页表中映射同一跳板物理页到 `TRAMPOLINE`，并申请一页映射到 `KSTACK(0)`（`PTE_R | PTE_W`），保证 `user_vector` 切换内核页表后仍能继续取指、进入 C handler 时使用进程内核栈。

### 2.2 首次进入用户态

首次进入不经过 `ecall` 和 `user_vector`：

```text
proc_make_first → swtch → trap_user_return → user_return → sret → 用户 main
```

`swtch` 只保存/恢复 `context_t` 中的被调用者保存寄存器；`ctx.ra` 被设置为 `trap_user_return`，因此 `swtch` 返回后进入 `trap_user_return`。该函数完成返回用户态前的准备：

1. 关闭中断，避免切换过程中被打断；
2. 填写 trapframe 中下一次进入内核所需的信息：`user_to_kern_satp = r_satp()`、`user_to_kern_sp = p->kstack + PGSIZE`、`user_to_kern_trapvector = trap_user_handler`、`user_to_kern_hartid = r_tp()`；
3. 将 `tf->user_to_kern_epc` 写入 `sepc`，将返回 U-mode 所需的 `sstatus` 设置为 `SPP=0`、`SPIE=1`；
4. 将 `stvec` 设置为 `TRAMPOLINE + (user_vector - trampoline)`；
5. 以 `TRAPFRAME` 和 `MAKE_SATP(p->pgtbl)` 作为参数，通过高地址 `TRAMPOLINE + (user_return - trampoline)` 调用 `user_return`。

`user_return` 先切换到用户页表，再从 `TRAPFRAME` 恢复用户通用寄存器；最后一条 `csrrw a0, sscratch, a0` 恢复用户 `a0` 并让 `sscratch` 重新保存 `TRAPFRAME`，最后由 `sret` 进入 U-mode。

### 2.3 用户态 trap 处理与系统调用

用户程序执行 `ecall` 后，硬件保存 `sepc/scause/sstatus` 并跳转到高地址 `user_vector`。`user_vector`：

- 首先用 `csrrw a0, sscratch, a0` 取得 `TRAPFRAME` 基址并暂存原用户 `a0`；
- 将全部用户通用寄存器保存进 trapframe，再把原用户 `a0` 写到偏移 112；
- 从 trapframe 取出内核栈顶、hartid、C handler 入口和内核 `satp`，先完成 `ld` 再切 `satp`，刷新 TLB 后跳转到 `trap_user_handler`。

`trap_user_handler` 的核心逻辑如下：

- 读取 `sepc/scause/stval`，确认 trap 来自 U-mode 且当前中断关闭；
- 先把 `sepc` 记入 `tf->user_to_kern_epc`，再把 `stvec` 改为 `kernel_vector`；
- 使用完整原因码 `uint64 trap_id = scause & ~(1ULL << 63)`，以 `scause & (1ULL << 63)` 区分中断和异常；
- 中断分支：原因码 `1`（S-mode 软件中断，时钟转发）调用 `timer_interrupt_handler()`，原因码 `9`（S-mode 外部中断，UART）调用 `external_interrupt_handler()`；两者都**不修改保存的 PC**；
- U-mode `ecall` 分支：判断 `scause == 8`，仅在此分支将 `tf->user_to_kern_epc += 4` 一次，再按 `tf->a7` 分派系统调用；
- `SYS_helloworld` 输出 `proczero: hello world\n` 并设置 `tf->a0 = 0`；
- 其他未知中断/异常打印信息后 `panic`；访问 `interrupt_info`/`exception_info` 前检查 `trap_id < 16`，避免 16 项数组越界；
- 最后调用 `trap_user_return()` 返回用户态。

`ecall` 的返回 PC 只前进一次是关键：若不前进，`sret` 会回到同一条 `ecall`，不断重复系统调用；若对所有 trap 都加 4，时钟/UART 中断会跳过用户循环中的指令。原因码也不能只取低 4 位，否则编号 24 等异常会被误判为编号 8 的 `ecall`。

### 2.4 用户态时钟与 UART 中断

时钟中断的路径沿用 lab3 但入口改为用户跳板：

```text
CLINT 到期 → M-mode timer_vector → 设置 sip.SSIP
→ S-mode 软件中断 (cause=1) → user_vector → trap_user_handler
→ timer_interrupt_handler → 清除 SSIP → 返回用户循环
```

UART 中断通过 PLIC 进入，`external_interrupt_handler()` 负责 `plic_claim()`、`uart_intr()` 回显、`plic_complete()`：

```text
UART 输入 → PLIC 外部中断 (cause=9) → user_vector → trap_user_handler
→ external_interrupt_handler → 返回原用户 PC
```

由于 `trap_user_handler` 对中断不修改保存的 PC，用户程序在两次 `ecall` 后的 `while (1)` 循环中被打断后仍能回到循环继续执行；`timer_interrupt_handler` 与 `external_interrupt_handler` 沿用 lab3 的硬件约定，不重复实现设备逻辑。

### 2.5 trapframe 与 context 的分工

- `context_t` 只保存 `ra/sp/s0~s11` 等被调用者保存寄存器，由 `swtch` 在启动路径与 `proczero` 的内核执行流之间切换，不负责特权级切换；
- `trapframe_t` 保存全部用户通用寄存器、用户 PC 和进入内核所需的 `satp/sp/trapvector/hartid`，用于同一进程在 U-mode 与 S-mode 之间往返；
- 进入内核不意味着切换进程，`proczero` 处理系统调用时仍运行在 S-mode，只是临时使用其内核栈和内核页表。

## 3. 运行结果

`make build` 无警告、无错误通过。QEMU 使用 `-m 128M -smp 2 -nographic`。

**官方测试一：系统调用**

用户程序执行两次 `SYS_helloworld` 后进入用户循环，实际输出：

```text
cpu 0 is booting!
proczero: hello world
proczero: hello world
```

等待数秒后无重复输出，说明两次 `ecall` 的返回 PC 都只前进一次，且两次 U→S→U 往返正常。由于 `proc_make_first()` 中的 `swtch` 不返回，CPU0 不会执行到 `main()` 中的 `started = 1`，因此副核不会打印 `cpu 1 is booting!`；按本实验辅助资料说明，这不属于失败。

**官方测试二：用户态时钟与 UART**

在临时构建副本的 `trap_user_handler` 时钟分支加入一次调试输出：

```c
printf("proczero: timer interrupt\n");
```

运行后在两行 `proczero: hello world` 之后出现一次时钟标记；随后在 QEMU 终端输入 `a` 并回车，再输入 `b`，实际输出：

```text
cpu 0 is booting!
proczero: hello world
proczero: hello world
proczero: timer interrupt
a
b
```

`a`、`b` 分行显示，说明回车字符被 UART 处理并回显；期间没有卡死或反复打印 `hello world`。测试后已移除临时调试输出，原工作树保持 `TIMER_TEST=0`。

## 4. 补充测试

### 4.1 自主测试：连续 5 次 `SYS_helloworld`

在临时副本中将 `src/user/initcode.c` 临时改为连续调用 5 次 `SYS_helloworld` 后进入循环，实际输出：

```text
cpu 0 is booting!
proczero: hello world
proczero: hello world
proczero: hello world
proczero: hello world
proczero: hello world
```

恰好 5 行，无重复输出，验证了 D1“每次 `ecall` 只前进一次”和 D2“连续多次 U→S→U 往返仍能正确保存/恢复用户现场”。测试后恢复官方两调用版本。

### 4.2 内核 trap 原因码修复后的回归

代码审查发现 `trap_user_handler` 与 `trap_kernel_handler` 原先使用 `scause & 0xf` 截取原因码，存在不同异常编号被混淆以及错误信息数组越界的风险。修复为：

```c
uint64 trap_id = scause & ~(1ULL << 63);
if (scause & (1ULL << 63)) {
    /* 中断 */
} else if (scause == 8) {
    /* U-mode ecall */
}
```

并在访问 `interrupt_info[trap_id]` / `exception_info[trap_id]` 前检查 `trap_id < 16`。修复后 `make build` 通过，`make -s run` 输出两行 `proczero: hello world`，行为与修复前一致。

### 4.3 时钟中断周期检查

在临时副本中将 `TIMER_TEST` 改为 1 运行，观察到两行 `proczero: hello world` 后持续输出：

```text
cpu 0:di da
cpu 0:di da
...
```

程序未卡死、未重复系统调用，说明时钟中断可以周期性进入用户 trap 处理并安全返回用户循环。原工作树保持 `TIMER_TEST=0`。

## 5. 实验总结

本次实验把内核从“响应中断”推进到“运行第一个用户进程”：

- 首次进入用户态依赖页表、trapframe、内核栈和跳板联合准备：`proc_make_first` 建立用户地址空间和初始现场，`swtch` 将执行流切换到 `trap_user_return`，再由高地址跳板 `user_return` 和 `sret` 进入 U-mode；
- U→S→U 往返通过两条不同的上下文机制完成：`context` 只处理内核执行流切换，`trapframe` 保存用户寄存器与 trap 往返连接信息；跳板先保存现场、再换栈换页表，返回时反向恢复；
- 系统调用与中断的返回规则不同：只有 U-mode `ecall` 需要将保存的 PC 加 4，时钟/UART 中断和其他异常必须保留原 PC；原因码也要使用完整的 `scause` 字段而不是截取低 4 位；
- 页权限按用途区分：`TRAPFRAME`/`TRAMPOLINE` 只供 S-mode 跳板访问，不加 `PTE_U`；用户代码页和用户栈才允许 U-mode 访问；
- 实验也验证了两个容易忽略的细节：内核栈 `KSTACK(0)` 是页起点，初始栈顶应为 `KSTACK(0) + PGSIZE`；`main.c` 中 `proc_make_first` 不返回导致副核停留在等待 `started` 的循环，属于当前骨架行为而非测试失败。

至此，lab1 的启动/输出/锁、lab2 的物理内存/页表、lab3 的中断/异常和 lab4 的用户进程/系统调用已串联起来，为后续多进程、内存管理和文件系统实验提供基础。
