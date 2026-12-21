# 自主测试：进程表占满后的 fork 失败处理及资源回收复用

## 测试名称

进程表占满后的 `fork` 失败处理、ZOMBIE 回收与 PCB 复用测试。

## 测试目的

验证 D1 的进程状态转换约束和 D2 的 fork/exit/wait、资源回收逻辑，重点检查：

1. 不存在子进程时 `wait(0)` 返回 `-1`；
2. `N_PROC = 32` 时，根进程已占用一个 PCB，最多能成功创建 31 个子进程；
3. 子进程 `exit` 后未被父进程回收时保持 `ZOMBIE` 状态并继续占用 PCB；
4. 进程表已满时再次 `fork` 返回 `-1`，且失败路径不泄漏 `wait_lk`；
5. 父进程逐个 `wait` 能保存并返回正确的子进程 PID 与退出状态；
6. 全部回收后再次 `wait(0)` 返回 `-1`；
7. 回收后的 PCB 可以重新 `fork` 使用，并可连续完成 100 轮 `fork/exit/wait`。

## 对应 Spec 决策

- **D1 最小状态机**：`UNUSED → RUNNABLE → RUNNING → ZOMBIE → UNUSED`；调度器不能选择 ZOMBIE，ZOMBIE 必须由父进程通过 `proc_wait` 回收为 UNUSED。
- **D2 fork/exit/wait**：
  - `fork` 成功时父进程返回子 PID、子进程返回 0，子进程拥有独立资源；
  - `wait` 遇到 ZOMBIE 子进程时保存 PID 和退出码、回收资源并返回 PID；无子进程返回 `-1`；有子进程但未退出时阻塞并重查；
  - `wait(0)` 忽略退出码，不向零地址写回；
  - 父进程退出时子进程需正确过继，本次测试主要覆盖正常父进程回收路径。
- 锁约束：`proc_fork` 与 `proc_wait`/`proc_exit` 统一使用 `wait_lk` 保护父子关系；`proc_alloc` 失败返回 `NULL` 时，`proc_fork` 必须释放 `wait_lk` 再返回 `-1`。

## 测试原理

### ZOMBIE 进程为什么仍然占用 PCB

`proc_exit` 不能由已经退出的进程直接释放自己的内核栈、地址空间和上下文，也不能在父进程读取退出码前销毁 PCB；它只把 `exit_code` 写入 PCB、将状态改为 `ZOMBIE`，然后切出 CPU。PCB 仍保留在 `proc_list` 中，直到父进程 `proc_wait` 找到它并调用 `proc_free` 才变为 `UNUSED`。因此子进程即使已经执行完 `exit`，在未被 `wait` 回收前仍然占据槽位。

### 为什么最多同时存在 31 个子进程

`N_PROC` 定义为 32，`proc_list[0]` 对应的槽位由根进程 `proczero`（PID 1）占用。其余 31 个槽位可被 `proc_alloc` 分配给子进程，所以根进程最多能同时成功创建 31 个子进程；第 32 个子进程请求找不到 `UNUSED` 槽位，`proc_alloc` 返回 `NULL`，`sys_fork` 返回 `-1`。

### 为什么 fork 失败路径必须释放 `wait_lk`

修复后的 `proc_fork` 在调用 `proc_alloc()` 之前先获取 `wait_lk`，以与 `proc_exit`/`proc_wait`/`proc_reparent` 保持统一锁序。如果 `proc_alloc()` 失败后直接返回而忘记释放 `wait_lk`，同一 CPU 后续再次获取 `wait_lk` 时 `spinlock_holding` 会判定已持有并触发 `panic("acquire")`；若执行流运行在其他 CPU，则该 CPU 会在 `spinlock_acquire` 的 `__sync_lock_test_and_set` 循环中持续自旋等待。两种情形都会使 fork 失败后的回收无法正常继续。本测试在进程表占满后立即调用 `wait`，可以直接暴露该锁泄漏。

### 为什么 wait 回收后可以重新使用 PCB

父进程调用 `proc_wait` 找到 ZOMBIE 子进程后，在持有 `wait_lk` 和子进程锁的情况下保存 `pid` 与 `exit_code`，再调用 `proc_free` 销毁用户页表、释放 mmap 节点、清理字段并将状态置为 `UNUSED`。`proc_alloc` 之后扫描 PCB 数组时可以重新选中该槽位，因此回收后的 PCB 可以被下一次 `fork` 正常复用。

### 本测试能够发现的潜在错误

- `proc_alloc`/`proc_free` 漏释放 PCB 资源或未把状态恢复为 `UNUSED`；
- `exit` 后错误地立即释放 PCB，或 `wait` 未检查 ZOMBIE/未返回退出状态；
- `proc_fork` 在 `proc_alloc` 失败时泄漏 `wait_lk`，造成后续 `wait` 触发 `panic("acquire")` 或持续自旋等待；
- `proc_wait` 未保存 PID/退出码就调用 `proc_free`，导致返回 PID 错误或退出状态丢失；
- 回收路径未清理页表等进程私有资源，或在重复创建/回收中出现足以耗尽 PCB 槽位或内存资源的泄漏。

本测试覆盖无子进程时 `wait` 的返回值、进程表容量限制、`fork` 分配失败路径、ZOMBIE 进程回收、PID 与退出码传递、PCB 复用，以及连续 100 轮 `fork/exit/wait` 的稳定性，能够发现重复创建和回收过程中足以导致资源耗尽的部分资源泄漏问题。测试未主动申请 mmap 区域，无法直接验证 mmap 链表节点的复制与回收；100 轮通过也不能证明系统完全不存在任何形式的内存泄漏。

## 测试代码及说明

在独立临时构建副本中，将 `src/user/initcode.c` 临时替换为以下测试程序；正式仓库中的源码和默认测试入口未修改。程序中的每条 `PASS/FAIL` 均由系统调用实际返回值计算得到：

```c
#include "sys.h"

#define MAX_CHILDREN 31
#define CHILD_EXIT 42

int main()
{
	long r;
	int ok = 1;
	int pids[MAX_CHILDREN];
	int reaped[MAX_CHILDREN];
	int created = 0;

	r = syscall(SYS_wait, 0);
	if (r != -1)
		ok = 0;
	syscall(SYS_print_str, r == -1 ? "wait_no_child: PASS\n" : "wait_no_child: FAIL\n");

	for (int i = 0; i < MAX_CHILDREN; i++) {
		long pid = syscall(SYS_fork);
		if (pid == 0) {
			syscall(SYS_exit, CHILD_EXIT);
			while (1);
		}
		if (pid < 0) {
			ok = 0;
			break;
		}
		pids[created++] = (int)pid;
		reaped[i] = 0;
	}

	syscall(SYS_print_str, created == MAX_CHILDREN ? "create_31_children: PASS\n" : "create_31_children: FAIL\n");
	syscall(SYS_print_int, created);

	// 让子进程自行 exit 成为 ZOMBIE，但父进程暂不 wait
	syscall(SYS_sleep, 10);

	long extra = syscall(SYS_fork);
	if (extra == 0) {
		syscall(SYS_exit, 0);
		while (1);
	}
	if (extra == -1)
		syscall(SYS_print_str, "fork_when_full: PASS\n");
	else {
		ok = 0;
		syscall(SYS_print_str, "fork_when_full: FAIL\n");
	}

	int reaped_count = 0;
	for (int i = 0; i < MAX_CHILDREN; i++) {
		int st = 0;
		long w = syscall(SYS_wait, &st);
		int matched = 0;
		if (w > 0 && st == CHILD_EXIT) {
			for (int j = 0; j < created; j++) {
				if (!reaped[j] && pids[j] == (int)w) {
					reaped[j] = 1;
					matched = 1;
					break;
				}
			}
		}
		if (matched)
			reaped_count++;
		else
			ok = 0;
	}

	syscall(SYS_print_str, reaped_count == MAX_CHILDREN ? "wait_reap_children: PASS\n" : "wait_reap_children: FAIL\n");
	syscall(SYS_print_int, reaped_count);

	r = syscall(SYS_wait, 0);
	if (r != -1)
		ok = 0;
	syscall(SYS_print_str, r == -1 ? "wait_after_reap: PASS\n" : "wait_after_reap: FAIL\n");

	long reuse_pid = syscall(SYS_fork);
	if (reuse_pid == 0) {
		syscall(SYS_exit, 7);
		while (1);
	}
	int reuse_ok = 0;
	if (reuse_pid > 0) {
		int st = 0;
		long w = syscall(SYS_wait, &st);
		if (w == reuse_pid && st == 7)
			reuse_ok = 1;
	}
	if (!reuse_ok)
		ok = 0;
	syscall(SYS_print_str, reuse_ok ? "fork_after_reap: PASS\n" : "fork_after_reap: FAIL\n");

	int cycles_ok = 1;
	for (int i = 0; i < 100; i++) {
		long pid = syscall(SYS_fork);
		if (pid == 0) {
			syscall(SYS_exit, 0);
			while (1);
		}
		if (pid <= 0) {
			cycles_ok = 0;
			break;
		}
		if (syscall(SYS_wait, 0) != pid) {
			cycles_ok = 0;
			break;
		}
	}
	if (!cycles_ok)
		ok = 0;
	syscall(SYS_print_str, cycles_ok ? "repeat_100_cycles: PASS\n" : "repeat_100_cycles: FAIL\n");

	syscall(SYS_print_str, ok ? "self-test: ALL PASS\n" : "self-test: FAIL\n");
	while (1);
	return 0;
}
```

说明：

- `pids[]` 保存创建时返回的子 PID，`reaped[]` 标记是否已匹配回收；每次 `wait` 必须返回一个唯一匹配的已创建 PID 且退出状态为 `42`，否则判为失败；
- 创建 31 个子进程后父进程调用 `sys_sleep(10)`，为子进程提供执行 `exit` 的机会，同时父进程不执行 `wait`。需要说明的是，固定等待 10 ticks 只是测试设计上的退出机会，本身不能严格保证所有子进程在该时刻均已进入 `ZOMBIE`；额外 `fork` 返回 `-1` 可以验证此时进程表已满（根进程和 31 个子进程均占用 PCB 槽位）；
- 之后尝试额外 `fork`，预期返回 `-1`；
- 回收全部 31 个子进程后再次 `wait(0)` 预期返回 `-1`；
- 再创建一个退出码为 `7` 的子进程并回收，验证 PCB 复用；最后执行 100 轮 `fork/exit/wait`。

## 测试方法

在独立临时副本中替换 `src/user/initcode.c` 后执行：

```bash
make -s build
timeout 20s make -s run
```

实际运行输出保存在临时运行日志中，截图由真实 QEMU 输出生成，见 `tests/self-test.png`。

## 预期结果

- 第一次 `wait(0)` 输出 `wait_no_child: PASS`；
- 成功创建 31 个子进程，`num = 31`；
- 进程表占满时额外 `fork` 返回 `-1`，输出 `fork_when_full: PASS`；
- 回收 31 个子进程，PID 和退出状态均匹配，`wait_reap_children: PASS` 且 `num = 31`；
- 回收后无子进程 `wait` 返回 `-1`，输出 `wait_after_reap: PASS`；
- 复用 PCB 创建并回收子进程，输出 `fork_after_reap: PASS`；
- 100 轮 `fork/exit/wait` 成功，输出 `repeat_100_cycles: PASS`；
- 最终输出 `self-test: ALL PASS`。

## 实际运行结果

在最新修复提交 `8e7232a` 的临时副本中执行 `make -s run`，实际输出为：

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

结果：全部检查 `PASS`，无 panic、无卡死。截图见 `tests/self-test.png`。

## 结果分析

- 首次 `wait` 在无子进程时立即返回 `-1`，符合 D2 的无子进程分支。
- 成功创建 31 个子进程并打印 `num = 31`；父进程休眠 10 ticks 为子进程提供退出机会且暂不调用 `wait`，随后额外 `fork` 返回 `-1`，说明此时 32 个 PCB 槽位均已占用、进程表已满。固定等待 10 ticks 本身不严格保证所有子进程在该时刻均已进入 `ZOMBIE`；确认这一点需要额外的 PCB 状态观测。独立外部复审曾通过临时内核插桩观测到 `full: 31 ZOMBIE children`，该结果属于独立复审时的补充观测，不是本自主测试程序自身产生的输出，也未添加到原有截图中。
- 进程表占满导致 `fork` 失败后，父进程仍能正常执行 31 次 `wait`，说明 `proc_fork` 的失败路径正确释放了 `wait_lk`，没有造成后续回收死锁。
- 31 次 `wait` 返回的 PID 全部与创建时保存的 PID 一一匹配，退出状态均等于 `42`，说明退出码保存、PID 保存、ZOMBIE 扫描和 `proc_free` 顺序正确。
- 回收完成后再次 `wait` 返回 `-1`，随后新的 `fork` 返回有效 PID 且回收退出状态 `7` 正确，说明 PCB 已从 `UNUSED` 槽位重新分配并正常复用。
- 100 轮连续 `fork/exit/wait` 全部成功，未出现槽位耗尽、PID/退出状态错乱或足以阻塞后续操作的锁泄漏；在该测试规模下未观察到足以耗尽 PCB 槽位的资源泄漏，但这不能证明系统完全不存在任何形式的内存泄漏。本测试未主动申请 mmap 区域，mmap 链表节点回收需要额外测试验证。

## 结论

本测试通过，验证了 D1/D2 中的进程表容量边界、`fork` 失败处理、`wait_lk` 失败释放、PID/退出状态传递、PCB 回收复用以及连续生命周期的稳定性；独立复审的临时内核插桩补充观测到该阶段 31 个子进程均为 `ZOMBIE`，进一步印证了 ZOMBIE 占用 PCB 的设计预期（该观测不属于本测试程序的输出）。它能够发现重复创建和回收过程中足以导致资源耗尽的部分资源泄漏问题；100 轮通过不能证明系统完全不存在任何形式的内存泄漏，本测试未主动申请 mmap 区域，mmap 节点回收需要额外测试验证。测试代码位于临时副本中，未改变正式仓库源码和默认测试入口。
