# Lab4 反思：一次 Spec 核对与代码审查发现

## 背景

在完成 D1、D2 对应的 `trap_user_handler` / `trap_user_return` 后，本组按 `前置Spec.md` 的 D1 与审查清单逐项检查代码，重点核对“保存的用户 PC 何时更新”以及“哪些 trap 不能使用 +4 规则”。

## 发现

实现中最容易图省事的做法，是在 `trap_user_handler` 中对所有 trap 的保存 PC 一律加 4。但对照 D1 和小组成员已填写的决策：

- 只有 U-mode `ecall` 是同步异常（`scause` 最高位 bit 63 为 0、完整原因码为 8，即 `scause == 8`），其 `sepc` 指向 4 字节的 `ecall` 指令，返回时需要越过它，因此只能在 ecall 分支加 4 一次；
- 本框架中用户态时钟中断由 M-mode `timer_vector` 转发为 S-mode 软件中断（`scause` 最高位为 1、完整原因码为 1），UART 为 S-mode 外部中断（最高位为 1、完整原因码为 9）；这两类中断都应恢复到被打断指令继续执行，不能加 4；
- 若在 `trap_user_return` 中再次修改 PC，或对所有 trap 盲目加 4，会跳过用户指令或造成重复触发/非法取指；
- 不能截取 `scause` 低 4 位判断异常编号：异常原因码字段可超过 4 位（例如编号 24 截断后也会得到 8）；应使用 `uint64 trap_id = scause & ~(1ULL << 63)` 获取完整原因码，并对 16 项 `interrupt_info`/`exception_info` 数组做下标范围检查。

审查还确认了 D3 首进程资源约定：`TRAPFRAME`、`TRAMPOLINE` 属于 supervisor 跳板用途，映射不加 `PTE_U`；用户代码页和用户栈需要 `PTE_U`；内核栈 `KSTACK(0)` 是页起点，初始 `sp` 为 `KSTACK(0) + PGSIZE`。同时清理了 D3 填写区一处重复拼接文字。

## 处理与验证

- 在 `trap_user_handler` 中先记录 `sepc`，仅对 U-mode ecall 分支加 4；中断与其他异常保持原 PC，并将 `stvec` 改为 `kernel_vector`。
- 将完整 `scause` 原因码用于判断（`scause == 8` 为 U-mode ecall），在打印 `interrupt_info`/`exception_info` 前检查 `trap_id < 16`，避免数组越界。
- 官方测试一：`make run` 在启动后输出恰好两行 `proczero: hello world`，之后保持用户循环、无重复输出。
- 用户态时钟/UART：临时在时钟分支加入首次触发调试输出后，看到 `proczero: timer interrupt` 且没有反复打印 hello world；输入 `a` 回车后再输入 `b`，可见 `a`、`b` 分行回显，程序继续运行。
- 自主测试：将用户程序临时改为连续调用 5 次 `SYS_helloworld`，得到恰好 5 行输出，验证了每次 `ecall` 只前进一次且连续 U→S→U 往返正常。

## 结论

Spec 决策与代码实现需要逐条对应检查，不能以“能打印一行”作为完成依据；测试中重点关注重复打印、PC 是否被错误前进以及中断后能否恢复用户循环。本次审查没有通过修改 Spec 迁就实现，而是按已写清的 D1/D2 决策实现并验证。
