# LAB-1 实验报告：机器启动

## 1. 实验目标

1. 让内核在 QEMU 上以双核方式启动：`entry.S -> start.c -> main.c`
2. 实现 `printf`、`panic`、`assert`，通过 UART 向屏幕输出
3. 用自旋锁保证 `printf` 对 UART 资源的独占，避免多核输出交错

## 2. 实现内容

| 文件 | 新增实现 |
| --- | --- |
| `src/kernel/boot/start.c` | 设置 `mepc = main`，`mret` 从 M-mode 切换到 S-mode |
| `src/kernel/lock/spinlock.c` | `spinlock_init/holding/acquire/release` |
| `src/kernel/lib/print.c` | `printf` 及其锁、`assert` |
| `src/kernel/main.c` | 双核启动握手，各自输出启动信息 |

### 2.1 启动流程

- `entry.S`：以 `mhartid` 计算每个 CPU 的内核栈顶（`CPU_stack + (hartid+1)*4096`），跳转 `start`。此时处于 M-mode。
- `start.c`：
  - `w_satp(0)` 关闭分页，使用物理地址；
  - 把 `mhartid` 存入 `tp`，供 S-mode 下的 `mycpuid()` 使用；
  - 将 `mstatus.MPP` 置为 S，令 `mret` 后进入 S-mode；
  - 设置 `mepc = main`，执行 `mret` 完成特权级迁移。
- `main.c`：CPU0 完成 `print_init()` 后打印并置 `started = 1`，CPU1 自旋等待 `started`，保证 UART 初始化完成后两核才输出，同时让输出顺序确定。

### 2.2 自旋锁

`spinlock_acquire` 的顺序为：

1. `push_off()`：关中断，防止本 CPU 在持锁期间被中断处理程序抢走锁导致死锁，并支持中断开关的嵌套计数；
2. `__sync_lock_test_and_set(&lk->locked, 1)` 原子地测试并置位，失败则忙等；
3. `__sync_synchronize()` 获取屏障，保证临界区代码不会先于上锁执行；
4. 记录 `lk->cpuid`，供 `spinlock_holding` 判断。

`spinlock_release` 的顺序相反：校验持有者、清空 `cpuid`、释放屏障、`__sync_lock_release` 原子清零、`pop_off()` 恢复中断。

- 关中断解决了**单核**上执行流切换破坏上锁原子性的问题；
- 原子操作（`amoswap`）解决了**多核**并行时同时上锁成功的问题；
- 内存屏障保证临界区内的访存不会溢出到锁外。

### 2.3 printf

`printf` 用 `va_list` 扫描格式串，支持 `%d`（32 位有符号十进制）、`%p`（32 位无符号十六进制）、`%x`（64 位无符号、带 `0x` 前缀）、`%c`、`%s`、`%%`。整个扫描输出过程持有 `print_lk`，因此若干次 `uart_putc_sync` 被视为一个不可分割的整体；`uart_putc_sync` 内部的 `push_off/pop_off` 只负责本核中断安全，不能替代锁。

## 3. 运行结果

`make build` 无警告通过，QEMU 输出与 `pictures/01.png` 一致：

```
cpu 0 is booting!
cpu 1 is booting!
```

多次运行顺序稳定；临时在副本中测试 `%d/%p/%x/%c/%s/%%` 的输出为：

```
d=-42 c=A s=ok p=deadbeef x=0x123456789abcdef0 %
```

## 4. 课后实验

> 以下测试代码仅用于实验观察，未提交进正式代码。

### 4.1 并行加法

两核各执行 100 万次 `sum++`。

**（1）不加锁**

```c
for (int i = 0; i < 1000000; i++)
    sum++;
```

实测结果：

```
cpu 0 report: sum = 1022975
cpu 1 report: sum = 1031691
```

```
cpu 0 report: sum = 940306
cpu 1 report: sum = 1105194
```

```
cpu 0 report: sum = 1008669
cpu 1 report: sum = 1021353
```

`sum++` 是「读-改-写」三步，两核的读写互相覆盖，产生丢失更新，最终值远小于 2000000 且每次运行不同。

**（2）细粒度锁：每次自增都加锁**

```c
for (int i = 0; i < 1000000; i++) {
    spinlock_acquire(&sum_lk);
    sum++;
    spinlock_release(&sum_lk);
}
printf("cpu %d report: sum = %d\n", cpuid, sum);
```

实测结果：

```
cpu 1 report: sum = 1977525
cpu 0 report: sum = 2000000
```

```text
cpu 1 report: sum = 1976352
cpu 0 report: sum = 2000000
```

结果正确：后一个报告的 CPU 看到 `sum = 2000000`。先报告的 CPU 的值偏小，是因为 `printf` 读 `sum` 时另一个 CPU 还在累加，属于正常现象。

**（3）粗粒度锁：整个循环加锁**

```c
spinlock_acquire(&sum_lk);
for (int i = 0; i < 1000000; i++)
    sum++;
spinlock_release(&sum_lk);
```

实测结果：

```
cpu 0 report: sum = 1000000
cpu 1 report: sum = 2000000
```

结果同样正确，但两核完全串行：一个 CPU 报告 1000000 时另一个才刚开始累加，完全丧失了并行加速。

**结论**：两种加锁位置都能保证结果正确。细粒度锁临界区短、并发度高，但加解锁次数多达 200 万次，开销大；粗粒度锁几乎没有加解锁开销，却把整个循环串行化。锁的粒度需要在「正确性、并发度、锁操作开销」之间权衡，且报告的读取若不在锁内，就可能读到中间值。

### 4.2 并行输出

去掉 `printf` 中的 `spinlock_acquire/release`，两核各循环 10 次打印 `hello,world!` / `hello,os!`。

**去掉锁后**，输出出现字符级交错：

```text
cpu 0 is booting!
hello,world!
cpu 1 is booting!
hello,world!
hello,world!
hello,world!
hello,wohello,os!
rld!
hello,world!
hello,world!
hello,world!
hello,world!
hello,world!
hello,os!
hello,os!
...
```

```text
cpu 0 is booting!
hello,world!
hello,world!
hello,worlcpu 1 is bd!
hello,world!
...
hello,world!
ooting!
hello,os!
...
```

两次运行分别出现 `hello,wohello,os!` 和 `hello,worlcpu 1 is bd!`、`ooting!`，说明一条 `printf` 的多次 `uart_putc_sync` 之间可以被另一核插入。

**恢复锁后**，在相同负载下每次运行都是完整行，无任何交错：

```text
cpu 0 is booting!
hello,world!
cpu 1 is booting!
hello,world!
hello,os!
hello,world!
hello,os!
...
hello,os!
```

可见锁使 `printf` 对 UART 的「一段时间内的连续占用」变成原子操作，消除了资源竞争。

## 5. 实验总结

本次实验建立了内核对硬件（CPU 特权级、UART）的最基本控制，并引入了后续所有实验都会依赖的自旋锁；`printf` 既是本实验的验证手段，也是之后调试内核的主要工具。启动流程、锁和输出三者构成了后续实验（中断、页表、进程）的共同地基。
