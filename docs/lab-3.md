# LAB-3 实验报告：中断异常初步

## 1. 实验目标

1. 在 M-mode 的 `start` 中把异常和 S/U-mode 中断委托给 S-mode（`medeleg/mideleg`），M-mode 只保留时钟中断的处理
2. 打通 UART 中断：用 PLIC 识别外设中断号，用 UART 的 IIR 区分接收/发送中断，实现字符回显、换行和 Backspace
3. 打通时钟中断：CLINT 的 `MTIMECMP` 到期后进入 M-mode `timer_vector`，再通过 S-mode 软件中断转入 `kernel_vector`，维护全局 `ticks`
4. 补全 trap 入口与分发：设置 `stvec`、使能 `sie`，在 `trap_kernel_handler` 中按 `scause` 分发中断，未知中断/异常打印信息后 panic
5. 测试：时钟滴答、ticks 快慢、UART 输入回显，并补充双核一致性、并发输入、异常委托等用例

## 2. 实现内容

| 文件 | 新增实现 |
| --- | --- |
| `src/kernel/boot/start.c` | `w_medeleg/w_mideleg` 委托 trap；设置 `mstatus.MPIE`；每个 hart 调用 `timer_init` |
| `src/kernel/arch/type.h` | 增加 `MSTATUS_MPIE` 宏 |
| `src/kernel/trap/timer.c` | `timer_create / timer_update / timer_get_ticks`，用自旋锁保护全局 `ticks` |
| `src/kernel/trap/trap_kernel.c` | 使能 `sie.SSIE/SEIE`；中断分发 case 1/9；`external_interrupt_handler`；时钟测试输出与 ticks 自检 |
| `src/kernel/lib/uart.c` | 用 IIR 识别中断来源；关闭 TX 中断；回显普通字符、换行和 Backspace；回显与 `printf` 共用 `print_lk` |
| `src/kernel/lib/print.c` | 导出 `print_lock/print_unlock`，供 UART 中断回显等输出路径与 `printf` 串行化 |
| `src/kernel/lib/type.h` | 修正 16550 IER 位定义（bit0=接收、bit1=发送） |
| `src/kernel/main.c` | 双核初始化握手，CPU-0 完成共享初始化，两个 hart 各自开启 MMU 和中断 |

### 2.1 M-mode 初始化与 trap 委托

`entry.S` 为每个 CPU 设置好内核栈后跳转 `start`，此时仍处于 M-mode。`start` 在进入 `main` 之前完成三件事：

- `w_medeleg(0xffff)`：把所有异常委托给 S-mode，包括后面的 `ecall from S-mode`；
- `w_mideleg(0xffff)`：把 S/U-mode 中断委托给 S-mode；
- 调用 `timer_init()`：这是唯一必须在 M-mode 处理的中断，因为 CLINT 的 `MTIME/MTIMECMP` 和 `mie/mtvec/mscratch` 只能在 M-mode 访问。

M-mode 时钟中断（`MIE_MTIE`）本身不能委托，仍由 `timer_vector` 处理；`timer_vector` 只是把时钟事件转发成 S-mode 软件中断，真正的计时逻辑在 S-mode 完成。

`mret` 会把 `MIE` 设置为 `MPIE`，因此只设置 `mstatus.MPP=S` 还不够，必须同时把 `MPIE` 置 1，否则进入 S-mode 后 M-mode 时钟中断会被关闭：

```c
status &= ~MSTATUS_MPP_MASK;
status |= MSTATUS_MPP_S;
status |= MSTATUS_MPIE;
w_mstatus(status);
```

另外，`timer_init()` 会打开 `mstatus.MIE`，所以它被放在 `w_mepc((uint64)main)` 之后。这样即使初始化过程中时钟中断立刻到来，`mret` 也能返回到正确的 `main`，而不是未初始化的 `mepc`。

### 2.2 时钟中断

CLINT 模型如下：`MTIME` 是当前 cycle 数，`MTIMECMP` 是目标 cycle 数，两者相等时产生 M-mode 时钟中断。`timer_init` 为每个 hart 设置：

- `MTIMECMP(hartid) = MTIME + INTERVAL`；
- `mscratch` 指向该 hart 的 5 个 `uint64` 临时空间，供 `timer_vector` 保存 `a0~a3` 以及 `MTIMECMP` 地址、`INTERVAL`；
- `mtvec = timer_vector`，并打开 `mie.MTIE` 和 `mstatus.MIE`。

`INTERVAL` 默认为 1000000 cycle。QEMU virt 的 timebase 为 10MHz，因此一个 tick 约为 0.1 秒。M-mode 的处理流程是：

1. `timer_vector` 把 `a0~a3` 暂存到 `mscratch`；
2. 把 `MTIMECMP` 增加一个 `INTERVAL`，为下一次中断做准备；
3. 向 `sip.SSIP` 写 1，制造一个 S-mode 软件中断；
4. `mret` 回到 S-mode，挂起的软件中断随即跳转到 `kernel_vector`。

S-mode 的 `trap_kernel_handler` 收到 `scause` 低 4 位为 1（S-mode software interrupt）后调用 `timer_interrupt_handler`。全局系统时钟由一个 `timer_t` 表示：

```c
typedef struct timer {
    uint64 ticks;  /* 每发生一次时钟中断ticks++ */
    spinlock_t lk; /* 保证ticks的更新是原子的 */
} timer_t;
```

`timer_create` 完成 ticks 清零和锁初始化；`timer_update` 在锁内自增；`timer_get_ticks` 在锁内读取后返回。由于两个 CPU 都会收到时钟中断，但 `sys_timer` 是共享资源，所以只让 CPU-0 执行 `timer_update`：

```c
if (mycpuid() == 0) {
    uint64 before = timer_get_ticks();
    timer_update();
    assert(timer_get_ticks() == before + 1, "timer_interrupt_handler: ticks update failed");
}
```

最后通过 `w_sip(r_sip() & ~2)` 清除 SSIP，表示这次 S-mode 软件中断已经处理完成，否则中断会一直挂起。

### 2.3 串口中断

UART0 在 QEMU virt 上的 PLIC 中断号是 10（`UART_IRQ`）。初始化分为两部分：

- `plic_init`：设置 UART 中断优先级为 1；
- `plic_inithart`：为每个 hart 的 S-mode context 使能 IRQ 10，并把响应阈值设为 0。

S-mode 侧还需要在 `trap_kernel_inithart` 中打开 `sie.SEIE`（外设中断）和 `sie.SSIE`（时钟转发的软件中断），然后打开 `sstatus.SIE`。

识别 UART 中断源分两层：

1. PLIC 的 `plic_claim()` 返回中断号，只有 `UART_IRQ` 才调用 `uart_intr()`，处理完再 `plic_complete(irq)`；
2. UART 内部的 IIR（读 `ISR` 寄存器）告诉我们是哪种 UART 事件：`bit0=0` 表示有中断，`bits[3:1]=001` 是 THR empty，`010` 是接收数据可用，`110` 是 FIFO 字符超时。

需要注意的是，骨架中 `lib/type.h` 的 IER 位定义与 16550 标准相反：标准是 **bit0=接收数据可用、bit1=THR empty**。lab-1 的 `uart_init` 只是把两位同时置 1，所以之前没有暴露问题；但 lab-3 需要单独关闭发送中断，如果沿用旧定义会把接收中断关掉。修正后：

```c
#define IER_TX_ENABLE (1 << 1) // bit1: THR empty interrupt
#define IER_RX_ENABLE (1 << 0) // bit0: received data available interrupt
```

`uart_putc_sync` 使用轮询方式输出，不需要 THR empty 中断；如果保持发送中断打开，PLIC 会反复触发。因此 `uart_intr` 第一次看到发送中断时直接清掉 `IER_TX_ENABLE`，之后只处理接收中断和 FIFO 超时：

```c
int iir = ReadReg(ISR);
if (iir & 0x01)
    return;

int source = (iir >> 1) & 0x07;
if (source == 0x01) { // 发送队列空
    WriteReg(IER, ReadReg(IER) & ~IER_TX_ENABLE);
    return;
}
if (source != 0x02 && source != 0x06) // 接收数据 / FIFO超时
    return;

print_lock();

while (1) {
    int c = uart_getc_sync();
    if (c == -1)
        break;
    if (c == '\r' || c == '\n') {
        uart_putc_sync('\r');
        uart_putc_sync('\n');
    } else if (c == '\b' || c == 0x7f) {
        uart_putc_sync('\b');
        uart_putc_sync(' ');
        uart_putc_sync('\b');
    } else {
        uart_putc_sync(c);
    }
}

print_unlock();
```

`\r` 和 `\n` 都按换行处理，统一输出 `\r\n`；`\b` 和 DEL（0x7f）按 Backspace 处理，输出 `\b \b`，先在终端上擦掉原字符再退回一格。

回显路径还必须与 `printf` 串行化：`printf` 在 `print.c` 中持有静态的 `print_lk`，现在由 `print_lock/print_unlock` 把这把锁暴露给其它输出路径，`uart_intr` 在进入 drain 循环前获取同一把锁、循环结束后释放。这样多核下 `printf` 的一段输出与 UART 回显不会在字符级别交错；`uart_putc_sync` 内部的 `push_off/pop_off` 只负责本核中断安全，不能替代这把跨 CPU 的锁。

### 2.4 trap 入口与分发

`trap.S` 中的 `kernel_vector` 是 S-mode 的统一入口：

1. `sp -= 256`，保存 32 个通用寄存器；
2. `call trap_kernel_handler`；
3. 从栈上恢复寄存器（`tp` 有意不恢复，处理函数不能修改它）；
4. `sret` 返回被打断的指令流。

`trap_kernel_handler` 首先用两个断言确认现场：

```c
assert(sstatus & SSTATUS_SPP, "trap_kernel_handler: not from s-mode");
assert(intr_get() == 0, "trap_kernel_handler: interreput enabled");
```

然后根据 `scause` 的最高位区分中断和异常，并按低 4 位分发：

- 中断 cause 1：`timer_interrupt_handler()`；
- 中断 cause 9：`external_interrupt_handler()`；
- 其他中断/异常：打印 `interrupt_info/exception_info`、`trap_id/sepc/stval`，然后 `panic`。

`trap_kernel_init` 只由 CPU-0 调用一次，负责共享的 `plic_init` 和 `timer_create`；`trap_kernel_inithart` 由每个 CPU 调用，负责 `plic_inithart`、`w_stvec(kernel_vector)`、使能 `sie.SSIE|SIE_SEIE` 和 `intr_on`。

### 2.5 启动流程

- CPU-0：`print_init → pmem_init → kvm_init → kvm_inithart → trap_kernel_init → trap_kernel_inithart`，然后置 `started = 1`；
- CPU-1：自旋等待 `started`，随后 `kvm_inithart → 打印启动信息 → trap_kernel_inithart`；
- 两个 CPU 都开启 MMU 和中断后进入空闲循环，后续工作全部由中断驱动。

CPU-0 先打开中断再置 `started`，因此时钟中断可能插入到 CPU-1 的启动信息之前；这与 README 截图中的输出顺序一致。

## 3. 运行结果

`make clean && make build` 无警告、无错误通过。QEMU 使用 `-m 128M -smp 2 -nographic`。

**测试 1：时钟滴答（`TIMER_TEST 1`，默认）**

```
cpu 0 is booting!
cpu 0:di da
cpu 1 is booting!
cpu 1:di da
cpu 1:di da
cpu 1:di da
cpu 0:di da
...
```

连续运行 5 秒，cpu-0 和 cpu-1 各输出 49 次 `di da`，没有 panic 或异常。两核计数一致，说明每个 hart 的 `MTIMECMP` 和 M-mode 转发都正常。

**测试 2：ticks 快慢（`TIMER_TEST 2`）**

```
cpu 0 is booting!
cpu 1 is booting!
ticks = 1
ticks = 2
...
ticks = 29
```

3 秒输出到 `ticks = 29`，与 `INTERVAL = 1000000`、10MHz timebase 下约 0.1 秒一个 tick 相符。

**测试 3：UART 输入回显（`TIMER_TEST 0`）**

输入 `abc`、一次 Backspace、`X`、回车，再输入 `line2`、回车，原始输出（`cat -v`）为：

```
cpu 0 is booting!
cpu 1 is booting!
abc^H ^HX^M
line2^M
```

终端上显示为：

```
abX
line2
```

`^H ^H` 正是 `\b \b` 的转义形式，说明 Backspace 覆盖了 `c`；`^M` 后换行说明 `\r\n` 生效。再输入 `hello`、两次 Backspace、`p`，原始输出为 `hello^H ^H^H ^Hp^M`，终端上显示为 `help`。

## 4. 补充测试

### 4.1 双核时钟一致性

默认模式下运行 5 秒：

```
cpu0: 49 ticks
cpu1: 49 ticks
```

两核都收到了时钟中断，且每个 tick 的 `ticks` 只由 CPU-0 增加一次；`timer_interrupt_handler` 中的自检断言每次都通过，说明 `timer_update/timer_get_ticks` 的锁和计数语义正确。

### 4.2 UART 长输入与时钟并发

在时钟输出保持开启的情况下，一次性输入 36 个字符、3 次 Backspace、`END` 和回车：

```
abcdefghijklmnopqrstuvwxyz0123456789^H ^H^H ^H^H ^HEND^M
```

回显完整，`di da` 行没有被截断或破坏；整个过程中无 panic。这说明 UART 接收中断、PLIC claim/complete、时钟软件中断可以同时工作。

进一步用连续输入做压力测试（保持 `TIMER_TEST 1`，连续发送 100~120 个字符）：在 `uart_intr` 与 `printf` 共用 `print_lk` 之前，可观察到 `cpu 0:dai da` 这类字符级交错；加锁后连续 3 次测试，所有 `cpu 0/1:di da` 行完整，输入字符全部回显，无 panic。

### 4.3 异常委托负向测试

临时在 CPU-0 打开中断后执行一条 `ecall`（测试代码未保留），验证 `medeleg` 是否把 S-mode 异常委托给 S-mode：

```
cpu 0 is booting!

unexpected exception: Environment call from S-mode
trap_id = 9, sepc = 80000168, stval = 0
panic! trap_kernel_handler
```

`ecall` 没有进入 M-mode，而是由 `kernel_vector` 按 cause 9 处理并 panic，说明异常委托和 `exception_info` 查表都正常。

### 4.4 INTERVAL 快慢测试

- 默认 `INTERVAL = 1000000`：2 秒输出 19 个 tick；
- 改为 `INTERVAL = 500000`：2 秒输出 39 个 tick，速度约翻倍；
- 恢复默认值后重新验证为 19 个 tick。

这里有一个构建系统的注意点：Makefile 虽然用 `-MD` 生成了 `.d` 依赖文件，但并没有 `include` 它们，所以修改 `trap/type.h` 中的 `INTERVAL` 后必须 `make clean && make build`，否则 `timer.o` 不会重新编译，看到的仍然是旧速度。

## 5. 实验总结

本次实验把内核从“只会轮询”推进到“能响应中断和异常”：

- M-mode 与 S-mode 的分工变得清晰：M-mode 只保留无法委托的时钟硬件操作，其余 trap 全部交给 S-mode；
- 时钟中断走了“CLINT → M-mode `timer_vector` → SSIP → S-mode 软件中断 → `kernel_vector`”的完整两级路径，`mscratch` 是 M-mode 保存现场和传递参数的关键；
- UART 中断需要同时理解 PLIC 和 16550 两层：PLIC 的 claim/complete 决定“是不是 UART”，IIR 决定“是接收还是发送”，任何一个判断错误都会表现为无回显或中断风暴；
- trap 处理与锁的关系更具体：中断处理中 `sstatus.SIE` 自动关闭，`printf` 的 `push_off/pop_off` 不会错误地重新打开中断，因此可以在处理函数里安全打印；UART 回显与 `printf` 共用 `print_lk`，整个回显批次不会被其它 CPU 的 `printf` 从中间插入字符。

测试也暴露了两个容易忽略的细节：`mret` 会从 `MPIE` 恢复 `MIE`，只改 `MPP` 不够；Makefile 没有自动头文件依赖，改宏之后必须清理重编译。这两点在后续实验修改常量或配置时仍会反复出现。

至此，lab-1 的启动/输出/锁、lab-2 的物理内存/页表、lab-3 的中断/异常已经组成一个可以响应外部事件的内核基础设施，为后续进程、系统调用和用户态打下基础。
