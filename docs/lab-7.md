# LAB-7 实验报告：文件系统之磁盘管理

## 1. 实验目标

1. 理解磁盘布局、文件系统格式化和超级块的作用，掌握 `block`、`bit` 与物理页之间的关系。
2. 理解 VirtIO 虚拟磁盘的基本工作方式，以及磁盘 I/O 通过 PLIC、陷阱和睡眠唤醒完成的路径。
3. 建立以 block 为单位的磁盘读写能力，并将磁盘驱动接入进程可睡眠的执行上下文。
4. 实现基于 `buffer` 的磁盘缓存，掌握引用计数、睡眠锁、非活跃链表和本课程规定的 LRU 规则。
5. 使用 bitmap 管理数据块与 inode 资源，掌握跨 bitmap block 扫描、置位/清零、写回持久化及错误传播。
6. 理解文件系统底层设施与进程调度、内存管理、锁和系统调用之间的协作关系。

本实验只完成文件系统的底层基础设施：超级块读取、磁盘块读写、buffer cache 和 bitmap 管理；没有实现 inode 文件操作、目录管理或文件打开接口。

## 2. 实验环境

| 项目 | 实际配置 |
| --- | --- |
| 主机操作系统 | Ubuntu 22.04.5 LTS（Linux 6.8.0-149-generic，x86_64） |
| 主机编译器 | `gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0`，用于编译 `mkfs` |
| RISC-V 交叉编译器 | `riscv64-linux-gnu-gcc (Ubuntu 11.4.0-1ubuntu1~22.04) 11.4.0` |
| QEMU | `qemu-system-riscv64` 5.1.0 |
| 目标机配置 | `CPUNUM = 2`（双核），`-m 128M` |
| 编译选项 | `-Wall -Werror -O -fno-omit-frame-pointer -ggdb -gdwarf-2` 等，详见 `common.mk` |
| 构建命令 | 在独立临时副本中执行 `make -s build`，交互运行时执行 `make -s run` |
| 磁盘配置 | `target/mkfs/disk.img`，原始镜像约 5 GiB，通过 VirtIO MMIO 作为初始磁盘 |
| 默认 buffer 配置 | `N_BUFFER = (32 * 512) = 16384` |
| 测试 buffer 配置 | 仅在临时副本中设置 `N_BUFFER = N_BUFFER_TEST = 8` 用于官方测试 2、3 和自主测试 |

测试在独立临时副本中完成，正式仓库的默认 `N_BUFFER` 与用户测试入口 `src/user/initcode.c` 未被修改。自动化运行使用 `timeout` 结束用户程序末尾的 `while(1)`，因此测试命令可能以 `124` 退出；该退出码来自 `timeout`，不是 QEMU 或内核报错。

## 3. 实验内容

| 文件 | Lab7 相关新增或调整 |
| --- | --- |
| `src/kernel/main.c` | 在 `mmap_init()` 之后调用 `virtio_disk_init()` |
| `src/kernel/mem/kvm.c` | 映射 `VIRTIO_BASE` 寄存器页；`vm_getpte` 在 `pgtbl == NULL` 时使用内核页表 |
| `src/kernel/trap/plic.c` | 设置并使能 `VIRTIO_IRQ` 的 PLIC 优先级和 hart 中断使能位 |
| `src/kernel/trap/trap_kernel.c` | 在 `external_interrupt_handler()` 中识别 `VIRTIO_IRQ` 并调用 `virtio_disk_intr()` |
| `src/kernel/proc/proc.c` | 在 `proc_return()` 释放进程锁后，仅对 PID 1 调用一次 `fs_init()` |
| `src/kernel/mem/uvm.c` | 增加 `uvm_copy_pte()`，在内核 copyin/copyout 遇到合法未映射用户栈页时复用 `uvm_ustack_grow()`；加固扩栈边界检查 |
| `src/kernel/fs/fs.c` | 实现 `fs_init()`：初始化 buffer，读取 block 0 超级块，复制到全局 `sb`，校验 `FS_MAGIC` 并输出布局 |
| `src/kernel/fs/buf.c` | 实现 buffer 初始化、`buffer_get`/`buffer_put`、`buffer_read`/`buffer_write`、`buffer_freemem`、`buffer_is_held`、`buffer_print_info` 已有接口 |
| `src/kernel/fs/bitmap.c` | 实现跨块 bitmap 分配、释放、打印、持久化和失败状态返回 |
| `src/kernel/fs/method.h` | 增加 `buffer_is_held`、bitmap try 接口等声明 |
| `src/kernel/syscall/syscall.c` | 注册 11 个 Lab7 系统调用（编号 11–21） |
| `src/kernel/syscall/sysfunc.c` | 实现 `SYS_alloc_block` 至 `SYS_flush_buffer` 共 11 个系统调用 |
| `src/mkfs/mkfs.c` | 修复教师工具中 32 位偏移溢出和 `block_read` 误用 `write` 的问题 |
| `src/kernel/fs/type.h`、`src/kernel/fs/virtio.c` | 教师提供的类型定义和 VirtIO 驱动，不重写驱动 |

需要区分三类来源：

- **教师直接提供**：`src/kernel/fs/virtio.c` 的 VirtIO 驱动、`fs/type.h` 和 `fs/method.h` 的基础结构、`mkfs/mkfs.c`/`mkfs.h` 辅助工具、`Makefile` 中的磁盘参数、11 个系统调用编号及 README 中的官方测试。
- **Lab1–Lab6 继承并复用**：物理内存管理、Sv39 页表与 `vm_getpte`/`vm_mappages`、进程调度、`proc_sleep`/`proc_wakeup`、自旋锁/睡眠锁、陷阱与 PLIC、系统调用分发、堆/mmap 与用户栈管理。
- **Lab7 本组新增或修复**：磁盘寄存器映射与中断接线、`fs_init`、完整的 buffer cache 和 bitmap 实现、11 个系统调用实现，以及针对用户栈扩栈、buffer 耗尽、bitmap 错误传播、buffer 自死锁和 `mkfs` 缺陷的修复。

## 4. 实验原理与总体设计

### 4.1 模块依赖关系

```mermaid
flowchart TD
    U[用户程序 initcode] --> S[系统调用 syscall/sysfunc]
    S --> B[bitmap.c]
    S --> C[buf.c buffer cache]
    B --> C
    C --> V[virtio.c VirtIO 驱动]
    V --> D[磁盘设备 disk.img]
    D --> P[PLIC 外设中断]
    P --> T[trap_kernel external_interrupt_handler]
    T --> I[virtio_disk_intr]
    I --> W[proc_wakeup]
    V --> SLEEP[proc_sleep 等待磁盘完成]
    SLEEP --> W
    S --> PC[proc.c 进程与调度]
    C --> L[睡眠锁 sleeplock / 自旋锁 spinlock]
```

磁盘是共享的慢速外设，用户程序不能直接操作 VirtIO 寄存器。系统调用先经过 bitmap 或 buffer 层，再由 buffer 关联的睡眠锁保护对磁盘块数据的访问；`virtio.c` 负责向设备提交请求并等待中断完成；等待磁盘和等待睡眠锁的过程都通过进程睡眠机制让出 CPU。

### 4.2 为什么需要缓存和三类同步资源

- **内存缓存**：磁盘读写耗时远大于内存访问。将最近使用的磁盘块保留在内存物理页中，可以复用已有数据并减少磁盘 I/O；`buf_valid[]` 用于标识缓存中的数据是否已经对应当前块。
- **全局自旋锁 `lk_buf_cache`**：保护双向链表指针、`block_num`、`ref` 等短临界区字段，禁止在持有它时睡眠或进行磁盘 I/O。
- **每个 buffer 的睡眠锁 `slk`**：保护 `data` 内容和磁盘 I/O 的独占访问；等待某块数据时可以睡眠，不占用 CPU。
- **引用计数 `ref`**：防止仍被进程使用的 buffer 被 miss 复用或被 `buffer_freemem` 释放数据页。

## 5. 磁盘布局与 mkfs

### 5.1 磁盘区域

`mkfs.h` 定义当前配置：

- `BLOCK_SIZE = 4096` 字节，与 `PGSIZE` 一致；
- `N_INODE = 1 << 16 = 65536`；
- `N_DATA_BLOCK = 5 * 512 * 512 = 1310720`，数据区域预留约 5 GiB。

按照 `mkfs.c` 的 `COUNT_BLOCKS` 和超级块字段计算，各区域如下：

| 区域 | 起始块 | 结束块 | 块数量 | 用途 |
| --- | ---: | ---: | ---: | --- |
| superblock | 0 | 0 | 1 | 文件系统标识、魔数、块大小和各区域布局 |
| inode bitmap | 1 | 2 | 2 | 65536 个 inode 的分配位图 |
| inode region | 3 | 1026 | 1024 | 65536 个 inode，每个 inode 占 64 字节 |
| data bitmap | 1027 | 1066 | 40 | 1310720 个数据块的分配位图 |
| data region | 1067 | 1311786 | 1310720 | 数据块区域 |
| 总计 | 0 | 1311786 | 1311787 | `total_blocks = 1 + 2 + 1024 + 40 + 1310720` |

当前实际生成的镜像逻辑大小为：

```text
total_blocks * BLOCK_SIZE = 1311787 * 4096 = 5373079552 Byte
```

`fs_init()` 读入超级块后，`sb_print()` 将大小换算为 `5124 MB` 并输出各区域范围。`mkfs` 还会按小端序写入 `magic_num = 0x12341234`、`block_size = 4096` 等字段。

### 5.2 byte、bit、block 与物理页的关系

- 一个磁盘块和一个物理页都是 `4096` 字节。
- 一个 bitmap block 有 `4096 * 8 = 32768` 个 bit，对应 `BIT_PER_BLOCK = 32768` 个资源位。
- 一个 inode 为 `64` 字节，因此每个磁盘块可容纳 `INODE_PER_BLOCK = 4096 / 64 = 64` 个 inode。
- 65536 个 inode 需要 `65536 / 32768 = 2` 个 inode bitmap 块；1310720 个数据块需要 `1310720 / 32768 = 40` 个 data bitmap 块。

位图本身存放在磁盘的 bitmap block 中；位图中的一个 bit 描述的是某个 inode 或 data block 是否已分配，二者不能混同。

### 5.3 mkfs 的生成流程

`mkfs.c` 的主流程是：

1. 按 `mkfs.h` 计算并填充 `super_block_t sb` 各字段；
2. 打开并截断目标镜像文件；
3. 用清零的 4096 字节缓冲区逐块写入 `sb.total_blocks` 个块；
4. 将 `sb` 写回 block 0；
5. 关闭文件。

### 5.4 教师 mkfs 的两个修复

教师提供的原始 `mkfs` 存在两个问题，本组在保留原有磁盘布局、魔数、块大小、inode 数量和数据块数量的前提下进行了最小修复：

1. **文件偏移 32 位溢出**：原始 `block_write`/`block_read` 使用 `BLOCK_SIZE * block_num` 计算文件偏移，`block_num` 为 `unsigned int`，乘法在 32 位无符号整数中回绕。`block_num = 1048576` 时偏移回绕为 0，导致生成的镜像逻辑大小只有 `4294967296` 字节（4 GiB），而超级块声明 `total_blocks = 1311787`，理论应生成 `5373079552` 字节。修复后使用 `off_t offset = (off_t)block_num * BLOCK_SIZE;`，并将 `lseek` 返回值与 `offset` 比较，确保 4 GiB 边界前后及最后合法块写入正确位置。修复提交为 `434d5f7`。
2. **`block_read` 误用 `write`**：原始 `block_read` 在定位后调用了 `write(disk_fd, buf, BLOCK_SIZE)`，会把调用者缓冲区反向写入磁盘，而不是读取磁盘到缓冲区。当前 `mkfs` 主流程只调用 `block_write`，不调用 `block_read`，因此该问题不影响镜像生成，但语义错误仍按最小范围改为 `read(disk_fd, buf, BLOCK_SIZE)`，提交为 `ceb3248`。这两处修改不表示 `mkfs` 由本组重写，原始工具和布局仍来自教师。

## 6. 磁盘驱动与内核配合

### 6.1 初始化与映射

- `main.c` 在 CPU0 初始化路径中依次执行 `pmem_init()`、`kvm_init()`、`kvm_inithart()`、`mmap_init()`、`virtio_disk_init()`、`proc_init()`、`proc_make_first()`、`trap_kernel_init()`、`trap_kernel_inithart()`。`virtio_disk_init()` 只完成 VirtIO MMIO 设备特征协商、队列和描述符环内存初始化，不进行磁盘块读写，也没有睡眠等待。
- `kvm_init()` 将 `VIRTIO_BASE`（`0x10001000`）寄存器页映射到内核页表，权限为 `PTE_R | PTE_W`。
- `virtio_disk_rw()` 中 `buf0` 位于内核栈，不能直接通过物理地址访问，因此使用 `vm_getpte(NULL, addr, false)` 查询内核页表，将内核虚拟页翻译为物理地址后填入 VirtIO 描述符。为此 `vm_getpte` 增加了 `pgtbl == NULL` 时使用 `kernel_pgtbl` 的分支。

### 6.2 磁盘中断与 PLIC

`plic.c` 在 `plic_init()` 中把 `UART_IRQ` 和 `VIRTIO_IRQ` 的优先级设为 1，并在每个 hart 的 `plic_inithart()` 中通过 `PLIC_SENABLE` 使能这两个中断。`trap_kernel.c` 的 `external_interrupt_handler()` 先 `plic_claim()` 领取中断号：

- `UART_IRQ`：调用 `uart_intr()`；
- `VIRTIO_IRQ`：调用 `virtio_disk_intr()`；
- 完成后调用 `plic_complete(irq)`。

### 6.3 一次块 I/O 的完成路径

1. 上层持有目标 buffer 的睡眠锁后调用 `buffer_read()` 或 `buffer_write()`，由 `virtio_disk_rw(b, write)` 向设备提交请求。
2. `virtio_disk_rw()` 获取 `disk.vdisk_lock`，用 `alloc3_desc()` 分配类型/块号、数据、状态三个描述符；若描述符不足则通过 `proc_sleep(&disk.free[0], &disk.vdisk_lock)` 睡眠等待，释放描述符的路径会唤醒等待者。
3. 驱动填写请求类型 `VIRTIO_BLK_T_IN`/`VIRTIO_BLK_T_OUT`、sector（`b->block_num * (BLOCK_SIZE / 512)`）和数据地址，设置 `b->disk = true`，记录 `disk.info[idx[0]].b = b`，更新 avail ring 并写 `VIRTIO_MMIO_QUEUE_NOTIFY`。
4. 提交后，调用者在仍持有 `disk.vdisk_lock` 的上下文检查 `while (b->disk == true)`，通过 `proc_sleep(b, &disk.vdisk_lock)` 睡眠，期间释放 `disk.vdisk_lock`。
5. 磁盘完成后触发外设中断，PLIC 分发到 `virtio_disk_intr()`。中断处理持 `disk.vdisk_lock` 扫描 used ring，检查状态字节，将 `b->disk = false`，调用 `proc_wakeup(b)` 唤醒等待该 I/O 的进程，最后向 PLIC 确认中断。
6. `virtio_disk_rw()` 被唤醒后释放描述符链和 `disk.vdisk_lock`，回到 `buffer_read`/`buffer_write`；上层随后归还睡眠锁。

`b->disk` 只表示“该 buffer 的 VirtIO I/O 尚未完成”，不是文件系统的 dirty 标志；中断处理清除它并唤醒等待者，并不表示数据需要延迟写回。

### 6.4 为什么不能一直持有全局自旋锁

`lk_buf_cache` 用于保护链表和引用计数，临界区应尽量短。磁盘 I/O 需要等待长时间中断，睡眠锁竞争也可能阻塞进程；如果持有 `lk_buf_cache` 调用 `proc_sleep` 或访问磁盘，不仅会阻塞其他进程访问缓存，还可能使自旋锁跨越调度切出，破坏中断/锁协议。因此 `buffer_get` 在全局锁内完成命中、引用和链表更新后立即释放 `lk_buf_cache`，再获取 `buf->slk` 并加载数据；`buffer_put` 也先释放睡眠锁，再在独立临界区内减少引用。

### 6.5 为什么 fs_init 必须在 proczero 的 proc_return 中执行

`fs_init()` 需要调用 `buffer_get(FS_SB_BLOCK)`，其 miss 路径最终会在 `virtio_disk_rw()` 中调用 `proc_sleep` 等待磁盘中断。`main` 的早期初始化阶段还没有可运行的用户进程上下文，`proc_sleep`/调度无法正常工作，因此不能在 `main` 中直接读取超级块。

当前实现将 `fs_init()` 放在 `proc_return()` 中：`proc_return()` 是首进程首次被调度时的内核入口，先释放调度器持有的 `p->lk`，随后仅当 `p->pid == 1`（`proczero`）时调用一次 `fs_init()`，再进入 `trap_user_return()`。这样既保证了可睡眠的进程上下文，也避免 `fork` 产生的子进程第一次调度时重复初始化文件系统。

### 6.6 内核与用户内存拷贝中的用户栈扩展

Lab5 已经实现了用户态缺页异常处理路径：用户直接访问合法但尚未映射的栈页时，`trap_user_handler()` 调用 `uvm_ustack_grow()` 扩展栈并更新 `p->ustack_npage`。但 Lab7 的 `SYS_read_block`/`SYS_write_block` 等系统调用会通过 `uvm_copyin`/`uvm_copyout` 在内核中访问用户缓冲区；若目标页尚未映射，内核不会自动经过用户态缺页异常处理。

`uvm.c` 中新增的静态辅助 `uvm_copy_pte(pgtbl, page_va)` 先查询 PTE：若已映射直接返回；若未映射，且当前进程存在、`p->pgtbl == pgtbl` 且 `p->state == RUNNING`，则调用已有 `uvm_ustack_grow()`。扩栈成功后同步 `p->ustack_npage = new_npage`，再重新查询 PTE。原有的 `PTE_U`、`PTE_R`/`PTE_W` 等权限断言保留；非法地址、已有映射页权限错误或非当前进程的页表都不会被误当作扩栈请求。`uvm_ustack_grow()` 同时增加了 `pgtbl != NULL`、最大栈页数、`page_va` 上下界和新页数范围检查。

## 7. Buffer Cache 与 LRU 实现

### 7.1 数据结构

`fs/type.h` 中定义了教师给定的 `buffer_t`：

| 字段 | 作用 |
| --- | --- |
| `block_num` | 该 buffer 当前缓存的磁盘块号；空闲时为 `BLOCK_NUM_UNUSED` |
| `ref` | 当前持有该 buffer 的引用次数 |
| `slk` | 保护 `data` 和磁盘 I/O 的睡眠锁 |
| `data` | 指向一个物理页（`BLOCK_SIZE = 4096` 字节）的缓存数据 |
| `disk` | VirtIO 驱动使用的 I/O 未完成标志 |

`buf.c` 中使用静态数组 `buf_cache[N_BUFFER]`、两个带头节点的双向循环链表 `buf_head_active`/`buf_head_inactive`、全局自旋锁 `lk_buf_cache` 以及 `buf_valid[N_BUFFER]`。课程给定 `N_BUFFER_TEST = 8` 与默认 `N_BUFFER = (32 * 512)`，`buffer_print_info()` 要求测试时 `N_BUFFER == N_BUFFER_TEST`。

### 7.2 LRU 与链表规则

本课程 README 规定的移动方向必须严格遵守，不能套用通用 LRU 实现：

| 操作 | 引用和链表变化 |
| --- | --- |
| active hit | 命中活跃链表节点，`ref++`，移动到活跃链表 `head->next` |
| inactive hit | 命中非活跃链表节点，`ref` 从 0 变为 1，移动到活跃链表 `head->next`，复用已有数据 |
| miss | 取非活跃链表 `head->prev`（最不活跃节点），更新 `block_num`，`ref = 1`，移到活跃链表 `head->prev`，按需分配数据页并读入磁盘块 |
| put 后 `ref == 0` | 释放睡眠锁后将节点移动到非活跃链表 `head->next` |
| put 后 `ref > 0` | 保持节点在原活跃位置，不移动 |
| flush/`buffer_freemem` | 从非活跃链表尾部 `head->prev` 向前扫描，回收 `ref == 0 && data != NULL` 的节点数据页 |

### 7.3 主要函数行为

- **`buffer_init`**：初始化 `lk_buf_cache` 和两个头节点；将所有 `buf_cache` 节点初始化为 `block_num = BLOCK_NUM_UNUSED`、`ref = 0`、`data = NULL`、`disk = false`、`buf_valid = false`，并逐个插入非活跃链表头部，使第一个 buffer 最终位于最不活跃的位置。
- **`buffer_get`**：
  - 先断言 `block_num != BLOCK_NUM_UNUSED`，获取 `lk_buf_cache`；
  - 依次扫描活跃链表、非活跃链表，miss 时取非活跃链表尾部；
  - 若活跃链表和非活跃链表都找不到可用节点（所有 buffer 都活跃），释放 `lk_buf_cache` 并返回 `NULL`，不破坏原有活跃节点的 `ref`、`block_num`、`buf_valid`；
  - 活跃链表命中且当前进程已持有该节点睡眠锁时，直接释放全局锁并返回 `NULL`，避免同一进程重复获取同一块产生自死锁；其他进程因 PID 不同，`sleeplock_holding` 返回 false，仍按正常流程增加引用、等待睡眠锁并交接；
  - 取得引用并释放全局锁后调用 `sleeplock_acquire(&buf->slk)`；若 `!buf_valid[idx]`，在 `data == NULL` 时分配物理页，调用 `buffer_read` 读入磁盘块，再置 `buf_valid[idx] = true` 返回。
- **`buffer_read`/`buffer_write`**：分别检查持有 `slk` 后调用 `virtio_disk_rw(buf, false/true)`；`buffer_write` 是实际同步写回磁盘，不是只设置 dirty 标志。
- **`buffer_put`**：断言当前进程持有睡眠锁，先 `sleeplock_release`，再获取 `lk_buf_cache` 将 `ref--`；归零时移到非活跃链表 `head->next`，否则保持原位置。
- **`buffer_freemem`**：在 `lk_buf_cache` 保护下从非活跃链表尾部向前扫描，最多回收 `buffer_count` 个满足 `ref == 0 && data != NULL` 的节点：调用 `pmem_free` 释放物理页，置 `data = NULL`、`block_num = BLOCK_NUM_UNUSED`、`buf_valid = false`，并累计实际回收数量返回。`SYS_flush_buffer` 仍按教师接口返回 0，内部实际回收数量由 `buffer_freemem` 返回但不作为系统调用返回值。
- **`buffer_is_held(buffer_t *buf)`**：先检查指针是否属于 `buf_cache` 节点且地址步长合法（不先解引用非法指针），再通过 `sleeplock_holding(&buf->slk)` 确认当前进程持有睡眠锁，最后在 `lk_buf_cache` 下确认 `ref > 0 && block_num != BLOCK_NUM_UNUSED`。该函数内部会获取 `lk_buf_cache`，因此禁止在已持有 `lk_buf_cache` 时调用。
- **`buffer_print_info`**：在全局锁下按从 `head->next` 到尾部的顺序输出 active/inactive 链表节点、`ref`、`data` 地址和 `block_num`。

### 7.4 设计要点

- **先加引用再释放全局锁**：`buffer_get` 在持有 `lk_buf_cache` 时确定节点并更新引用、链表，随后才释放全局锁；这样在等待睡眠锁或读取磁盘期间，节点不会因 `ref` 为 0 被其他进程当作 miss 牺牲者复用。
- **等待睡眠锁不持全局锁**：睡眠锁竞争会调用 `proc_sleep`，必须在释放 `lk_buf_cache` 后进行，否则会造成自旋锁跨睡眠或锁顺序问题。
- **引用归零后仍保留数据页**：`ref == 0` 只表示当前没有使用者，节点仍在 inactive 链表中可被下一次访问命中；只有 `buffer_freemem` 才释放数据页。这样可在内存充足时保持缓存命中，同时允许测试通过 `SYS_flush_buffer` 回收内存。
- **释放后重置 `block_num`**：`buffer_freemem` 释放数据页后将 `block_num` 置为 `BLOCK_NUM_UNUSED`，防止后续仍被当作有效缓存命中或出现悬空映射。
- **`buf_valid` 的意义**：节点在新的 miss 复用后先标记 `buf_valid = false`，直到成功读入目标块后才置为 true；这样在数据页刚分配或复用、尚未完成磁盘读取时，不会把旧数据或未初始化数据当作目标块内容。

## 8. Bitmap 资源管理

### 8.1 资源编号与位图位置换算

数据块编号和 inode 编号都是全局编号，而 bitmap 存放在独立的磁盘块中。设 `B = BIT_PER_BLOCK = BLOCK_SIZE * BIT_PER_BYTE = 32768`：

```c
// 数据块
i = block_num - sb.data_firstblock;
bitmap_block = sb.data_bitmap_firstblock + i / B;
index = i % B;

// inode
i = inode_num;
bitmap_block = sb.inode_bitmap_firstblock + i / B;
index = i % B;

byte = index / BIT_PER_BYTE;
shift = index % BIT_PER_BYTE;
mask = 1U << shift;
```

其中 `bitmap_block` 是磁盘上的位图块号，`index` 是该块内的资源位索引；`byte`、`shift` 和 `mask` 定位到数据字节的特定位。释放越界资源时应先返回失败，不能计算越界位图块。

### 8.2 分配、释放与持久化

- **`bitmap_search_and_set(bitmap_block_num, valid_count, index_out)`**：返回内部枚举 `bitmap_result_t`：
  - `BITMAP_ERROR`：`buffer_get` 返回 `NULL` 或输出指针为空，表示无法访问 bitmap 块；
  - `BITMAP_FULL`：本块 `valid_count` 个有效 bit 全为 1；
  - `BITMAP_FOUND`：找到第一个 0 bit，置 1 后 `buffer_write` 写回，再 `buffer_put` 归还 buffer，并通过 `index_out` 返回块内索引。
  扫描按字节和位循环，计算 `byte_count = (valid_count + 7) / 8`，每处理一个 bit 都检查 `index >= valid_count`，保证最后一个 bitmap 块只处理有效位，不足一个字节的尾部位也不会越界。
- **`bitmap_alloc_block()` / `bitmap_alloc_inode()`**：按 `block < sb.data_bitmap_blocks` / `sb.inode_bitmap_blocks` 逐块扫描。每块计算 `offset = block * BIT_PER_BLOCK`，若 `offset >= total` 则停止；`valid_count = MIN(BIT_PER_BLOCK, total - offset)`。遇到 `BITMAP_ERROR` 立即返回 `(uint32)-1`，遇到 `BITMAP_FULL` 继续下一块，`BITMAP_FOUND` 返回全局编号（数据块为 `sb.data_firstblock + offset + index`，inode 为 `offset + index`）。
- **`bitmap_clear(bitmap_block_num, index)`**：先检查 `index < BIT_PER_BLOCK`，获取 buffer 后检查 bit 是否为 1；若原本为 0（重复释放）则 `buffer_put` 后返回 `false`，不重复写盘；若为 1，则清位、`buffer_write` 写回，再 `buffer_put` 返回 `true`。检查和修改期间都持有 buffer 返回的睡眠锁。
- **`bitmap_try_free_block(block_num)` / `bitmap_try_free_inode(inode_num)`**：先检查资源编号范围（数据块需 `[data_firstblock, data_firstblock + data_blocks)`，inode 需 `< total_inodes`），换算到位图块和索引后调用 `bitmap_clear`，返回清除是否成功。教师原有的 `void bitmap_free_block/inode` 保留为兼容包装，调用 try 接口并丢弃返回值。
- **`bitmap_try_print(bool print_data_bitmap)`**：保留原 `bitmap_print` 的成功路径打印内容和顺序；遍历每个 bitmap 块时 `buffer_get` 失败打印 `buffer_get failed` 并返回 `false`，每个成功获取的 buffer 均 `buffer_put`；全部遍历完成后打印 `over!` 并返回 `true`。原 `void bitmap_print` 作为兼容包装。`sys_show_bitmap(0)` 调用 data bitmap（`true`），`sys_show_bitmap(1)` 调用 inode bitmap（`false`）。

### 8.3 三态搜索与错误传播

旧实现中 `bitmap_search_and_set` 用 `(uint32)-1` 同时表示“本块已满”和“buffer 获取失败”，上层无法判断是否应继续扫描；此外 `bitmap_clear` 为 `void`，`sys_free_block/inode` 无条件返回 0。当前实现将其拆分为：

- `BITMAP_FULL`：正常资源满，申请函数继续扫描下一个 bitmap block；
- `BITMAP_ERROR`：buffer 资源耗尽或访问失败，申请函数立即返回 `(uint32)-1`，系统调用返回 `(uint64)-1`；
- `bitmap_clear`、`bitmap_try_free_*`、`bitmap_try_print` 将失败以 `bool` 返回，`sys_free_block`/`sys_free_inode`/`sys_show_bitmap` 将失败传播为 `-1`。

这样当 `N_BUFFER_TEST = 8` 且全部 buffer 被占用时，数据块释放、inode 释放、位图打印和分配都会如实报告失败，而不会出现“返回成功但位图未修改”的静默错误。

## 9. 新增系统调用

`syscall.c` 在原有 Lab1–Lab6 系统调用之后注册编号 11–21 的服务函数，`syscall()` 从 `p->tf->a7` 取编号并把返回值写入 `p->tf->a0`。实际实现如下：

| 编号 | 系统调用 | 参数 | 功能 | 成功返回值 | 已实现失败返回值 |
| ---: | --- | --- | --- | --- | --- |
| 11 | `SYS_alloc_block` | 无 | 从 data bitmap 申请一个数据块 | 全局数据块号（全局编号 `1067..1311786`） | `(uint64)-1`（无可用位或 `BITMAP_ERROR`） |
| 12 | `SYS_free_block` | `uint32 block_num` | 清除 data bitmap 对应位 | `0` | `(uint64)-1`（越界、重复释放或 buffer 失败） |
| 13 | `SYS_alloc_inode` | 无 | 从 inode bitmap 申请一个 inode | inode 编号 `0..65535` | `(uint64)-1` |
| 14 | `SYS_free_inode` | `uint32 inode_num` | 清除 inode bitmap 对应位 | `0` | `(uint64)-1`（越界、重复释放或 buffer 失败） |
| 15 | `SYS_show_bitmap` | `uint32 choose_bitmap`：`0` data，`1` inode | 打印选定 bitmap 中已分配位 | `0` | `(uint64)-1`（选择值非法或 `bitmap_try_print` 失败） |
| 16 | `SYS_get_block` | `uint32 block_num` | 校验 `block_num < sb.total_blocks` 后获取 buffer | buffer 地址（转为 `uint64`） | `(uint64)-1`（块号越界、buffer 耗尽或同进程重复获取已持有块） |
| 17 | `SYS_read_block` | `uint64 addr_buf`, `uint64 addr_data` | 校验 buffer 由当前进程持有，将 `buf->data` 4096 字节复制到用户地址 | `0` | `(uint64)-1`（`buffer_is_held` 失败） |
| 18 | `SYS_write_block` | `uint64 addr_buf`, `uint64 addr_data` | 将用户 4096 字节复制到 `buf->data` 并调用 `buffer_write` 写盘 | `0` | `(uint64)-1`（`buffer_is_held` 失败） |
| 19 | `SYS_put_block` | `uint64 addr_buf` | 校验持有关系后调用 `buffer_put` 归还引用和睡眠锁 | `0` | `(uint64)-1`（`buffer_is_held` 失败） |
| 20 | `SYS_show_buffer` | 无 | 调用 `buffer_print_info()` 输出 active/inactive 链表 | `0` | 无普通失败返回；若 `N_BUFFER != N_BUFFER_TEST`，`buffer_print_info` 内断言触发 |
| 21 | `SYS_flush_buffer` | `uint32 buffer_count` | 调用 `buffer_freemem(buffer_count)` 回收非活跃 buffer 数据页 | `0` | 无普通失败返回；实际回收数量由内部 `buffer_freemem` 返回，系统调用固定返回 `0` |

其中 `SYS_read_block`/`SYS_write_block` 分别使用 `uvm_copyout`/`uvm_copyin` 访问用户地址空间，受到第 6.6 节用户栈按需扩展逻辑保护；`SYS_get_block` 在 `buffer_get` 返回 `NULL` 时返回 `-1`，`SYS_put_block`/`SYS_read_block`/`SYS_write_block` 通过 `buffer_is_held` 拒绝非法或已释放的 buffer 地址。

## 10. 实验问题与解决过程

### 10.1 官方测试 3 触发用户栈按需扩展

- **问题现象**：在不同 GCC 版本的用户栈布局下，官方测试 3 的局部数组可能落在尚未映射的用户栈页；`SYS_read_block`/`SYS_write_block` 通过内核 `uvm_copyout`/`uvm_copyin` 访问该页时，出现 `panic! uvm_copyout: user page not mapped`。当前虚拟机仅安装 GCC 11.4.0，没有 GCC 14；该问题记录中的 GCC 14 栈布局诊断通过临时副本中“合法未映射栈页的内核拷贝”回归测试在当前代码上复现并验证，不声称在当前环境直接运行过 GCC 14。
- **原因分析**：初始用户栈只映射 `[TRAPFRAME - PGSIZE, TRAPFRAME)`；`uvm_ustack_grow` 原先只在 `trap_user_handler` 的用户态缺页分支调用。`uvm_copyin`/`uvm_copyout` 直接 `vm_getpte` 并断言页面已映射，内核执行拷贝时不会触发用户态缺页异常，因此合法但尚未按需映射的栈页会触发断言。官方测试 3 使用 `char data[4096], tmp[4096]` 两个数组，不同编译器的栈帧布局会改变访问顺序和目标页。
- **修改方法**：在 `uvm.c` 增加 `uvm_copy_pte`：仅在 PTE 未映射、当前进程 `RUNNING`、`myproc()->pgtbl == pgtbl` 时调用 `uvm_ustack_grow`，成功后更新 `p->ustack_npage` 并重查 PTE；`uvm_ustack_grow` 增加页表指针、最大页数、旧栈底、页对齐地址及新页数范围检查。扩栈复用原有 `PTE_R | PTE_W | PTE_U` 映射逻辑和缺失区间未映射检查，不改变测试、不增加初始栈页、不修改优化等级或编译器。
- **回归验证**：基线临时副本的合法未映射栈页内核拷贝测试复现 `panic! uvm_copyout: user page not mapped`；修复后 GCC 11.4 临时副本 clean build 通过，官方测试 1/3/2 正常；自定义 `stack_copy_regression: PASS` 验证 `uvm_copyin`/`uvm_copyout` 扩栈、fork 后页表与 `ustack_npage` 一致；Lab5 用户栈扩展 `1 -> 4` 与 Lab6 测试 3 均回归通过。

### 10.2 buffer 耗尽时 bitmap 操作静默失败

- **问题现象**：`N_BUFFER = N_BUFFER_TEST = 8` 时，申请数据块 1067 与 inode 0，再持有 block 5000–5007 共 8 个 buffer；随后调用 `SYS_free_block(1067)`、`SYS_free_inode(0)`、`SYS_show_bitmap(0)`，三个系统调用都返回 0，但位图打印出现 `buffer_get failed`，flush 后重新打印发现 1067 和 inode 0 仍处于已分配状态。
- **原因分析**：`buffer_get` 在无可用节点时返回 `NULL`；旧 `bitmap_clear` 为 `void`，上层忽略失败；`bitmap_free_block/inode` 无返回值，`sys_free_block/inode` 无条件返回 0；旧 `bitmap_print` 获取失败只打印后返回，`sys_show_bitmap` 仍返回 0；`bitmap_search_and_set` 用 `(uint32)-1` 混用“块满”和“buffer 失败”。
- **修改方法**：将 `bitmap_clear` 改为返回 `bool`，新增 `bitmap_try_free_block`、`bitmap_try_free_inode` 和 `bitmap_try_print`，保留原 `void` 接口为兼容包装；内部搜索返回 `BITMAP_FOUND`/`BITMAP_FULL`/`BITMAP_ERROR` 三态；系统调用将 buffer 获取失败、重复释放、越界释放或打印失败统一传播为 `(uint64)-1`。所有成功获取 buffer 的路径均 `buffer_put`，修改 bit 后仍保持 `buffer_write` 再 `buffer_put`。
- **回归验证**：自主测试 `bitmap_status_test: PASS` 覆盖全 buffer 占用失败、释放 buffer 后重试、flush 后位图持久化、重新申请 1067/inode 0、重复释放、越界释放、跨 bitmap block 扫描和错误传播；`alloc_exhaust_test: PASS` 覆盖耗尽时分配失败和释放后重试；官方测试 1/3/2 均通过。

### 10.3 同一进程重复获取已持有 buffer 的自死锁

- **问题现象**：同一进程先 `SYS_get_block(5000)` 不归还，再调用 `SYS_get_block(5000)`，第二次请求持续阻塞直到测试超时。
- **原因分析**：`buffer_get` 的 active hit 分支先 `ref++` 并把节点移到活跃链表头，释放 `lk_buf_cache` 后调用 `sleeplock_acquire(&buf->slk)`。睡眠锁不可重入，当前进程已持有该 `slk` 时会在等待自身释放的循环中睡眠，且新增引用无法归还。
- **修改方法**：核对 `sleeplock_holding`/`sleeplock_acquire`/`sleeplock_release`、`proc_sleep`/`proc_wakeup`、`buffer_put`/`buffer_is_held` 的锁关系，确认不存在 `slk.lock → lk_buf_cache` 的反向嵌套后，在 active hit 增加 `ref` 和移动 LRU 之前检查 `sleeplock_holding(&node->buf.slk)`：若当前进程已持有则释放 `lk_buf_cache` 并返回 `NULL`。不同进程 PID 不同，仍按 active hit 增加引用、等待睡眠锁并正常交接。
- **回归验证**：`self_reget_test: PASS` 验证重复获取 block 5000/5001 均立即返回 `-1`、`SYS_show_buffer` 中 active 顺序和 `ref = 1` 不变、读写与 put 后重新获取正常；`indirect_bitmap_test: PASS` 验证持有 bitmap block 1027 时分配/释放/打印返回 `-1`、无死锁且 put 后可恢复；`cross_proc_test: PASS` 验证子进程等待父进程 put 后正常获得睡眠锁；官方测试 1/3/2 通过。

### 10.4 mkfs 文件偏移 32 位溢出

- **问题现象**：原始教师 `mkfs` 生成的 `disk.img` 逻辑大小只有 `4294967296` 字节（4 GiB），但超级块声明的 `total_blocks = 1311787` 对应应为 `5373079552` 字节（约 5.12 GiB 数据区加元数据）。请求接近 `total_blocks - 1` 的高块会在 `virtio` 驱动中触发 I/O 状态错误。
- **原因分析**：`BLOCK_SIZE * block_num` 中 `block_num` 为 `unsigned int`、`BLOCK_SIZE` 为 `int`，C 常规算术转换使乘法在 32 位 `unsigned int` 中完成；`block_num = 1048576` 时 `4096 * 1048576 = 2^32` 回绕为 0，`lseek` 回到镜像开头。原返回值检查也使用同一回绕表达式，无法发现偏移被截断。
- **修改方法**：在 `block_write` 和 `block_read` 中先用 `off_t offset = (off_t)block_num * BLOCK_SIZE;` 计算偏移，再将 `lseek(disk_fd, offset, 0)` 的返回值与 `offset` 比较；未改变布局、块数或魔数。
- **回归验证**：基线临时镜像 `4,294,967,296` 字节；修复后新镜像 `5,373,079,552` 字节，超级块字段全部匹配；主机测试和内核 `SYS_get_block`/`SYS_read_block`/`SYS_write_block` 对 block `1048575`（4 GiB 前最后一块）、`1048576`（4 GiB 边界后第一块）、`1311786`（最后合法块）和低块 `5000` 读写位置正确，邻居块与 superblock 未被覆盖。

### 10.5 mkfs 的 block_read 误用 write

- **问题现象**：`block_read` 本应将磁盘块内容读入调用者缓冲区，但原代码调用了 `write(disk_fd, buf, BLOCK_SIZE)`，导致调用者缓冲区内容反向覆盖磁盘。该问题来自教师原始辅助程序；当前 `mkfs` 的 `main` 只调用 `block_write`，不调用 `block_read`。
- **修改方法**：仅将 `block_read` 中的 `write` 精确改为 `read`，保留 `434d5f7` 的 `off_t` 偏移计算和 `lseek` 检查，不修改 `block_write`、布局或格式。
- **回归验证**：临时主机测试 `host_block_read_test: PASS` 验证 block `1048576`/`2` 读取到调用者缓冲区且磁盘不变、`block_write(3)` 正常；`mkfs` 主流程仍生成 `5,373,079,552` 字节镜像及正确超级块。

## 11. 官方测试与结果分析

以下测试均在最终提交 `ceb3248` 的独立临时副本中实际执行，每次测试前 `make clean` 并重新生成 fresh `disk.img`。测试 1 使用默认 `N_BUFFER`；测试 2/3 仅临时设置 `N_BUFFER = N_BUFFER_TEST = 8`。

### 11.1 官方测试 1：读取 superblock 与布局

**测试目的**：验证 `virtio_disk_init`、PLIC 中断、`fs_init`、`buffer_get(0)` 和超级块布局打印路径。

**测试方法**：使用默认测试入口 `src/user/initcode.c`（仅打印 `hello, world!`），在临时副本 clean build 后运行 `timeout 15s make -s run`。

**实际输出**：

```text
===== make success! =====
cpu 0 is booting!
cpu 1 is booting!

disk layout information:
1. super block:  block[0]
2. inode bitmap: block[1 - 2]
3. inode region: block[3 - 1026]
4. data bitmap:  block[1027 - 1066]
5. data region:  block[1067 - 1311786]
block size = 4096 Byte, total size = 5124 MB, total inode = 65536

hello, world!
```

**结果分析**：`disk layout information` 完整打印，`total size = 5124 MB` 与 `total_blocks * 4096 = 5373079552` 字节的整数 MB 输出相符；`hello, world!` 说明首进程能够进入用户态并执行系统调用。实际逻辑镜像大小为 `5373079552` 字节。

![官方测试 1](lab-7需提交文件/tests/official-test-1.png)

### 11.2 官方测试 2：bitmap 分配、释放与持久化

**测试目的**：验证 data bitmap 与 inode bitmap 的跨 buffer flush 持久化、分配顺序和释放逻辑。

**测试方法**：临时将 `N_BUFFER` 设为 `N_BUFFER_TEST`，使用 README 的 test-2 程序操作 20 个数据块和 20 个 inode，在关键步骤调用 `SYS_flush_buffer(8)` 和 `SYS_show_bitmap`。

**实际输出**：

```text
data bitmap alloced bits:
1067 1068 1069 1070 1071 1072 1073 1074 1075 1076 1077 1078 1079 1080 1081 1082 1083 1084 1085 1086 over!

data bitmap alloced bits:
1068 1070 1072 1074 1076 1078 1080 1082 1084 1086 over!

data bitmap alloced bits:
over!

inode bitmap alloced bits:
0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 over!

inode bitmap alloced bits:
over!
```

**结果分析**：首次申请得到数据块 `1067`～`1086`，说明数据区全局编号换算正确。test-2 的第一次释放循环是 `for (int i = 0; i < NUM; i += 2)`，即释放**申请数组中偶数下标对应的块**，不是释放“偶数编号的数据块”；释放后剩余 `1068, 1070, 1072, ..., 1086`，与图中的结果对应。随后释放奇数下标并全部释放，位图为空；inode bitmap 类似地从 `0`～`19` 分配后全部释放。每次 `SYS_flush_buffer` 后结果仍然正确，证明 `buffer_write` 的修改已持久化到磁盘。

![官方测试 2](lab-7需提交文件/tests/official-test-2.png)

### 11.3 官方测试 3：block 读写与 buffer LRU 状态

**测试目的**：检查 block 5000 的写入/重新读回，以及 `SYS_get_block`、`SYS_put_block`、`SYS_flush_buffer` 对 active/inactive 链表、`ref` 和物理页回收的影响。

**测试方法**：临时设置 `N_BUFFER = N_BUFFER_TEST = 8`，使用 README test-3 程序；运行中出现的 `page fault occured! trap id = 15` 与 `ustack_npage: 1 -> 2/3` 是 Lab5 已有的用户栈按需扩展调试输出，测试数据比较结果为 `write data: ABCDEFGH` / `read data: ABCDEFGH`。

**实际状态摘要**（物理地址按本次实际输出记录，完整输出见两张截图）：

| 状态 | active 链表（从头到尾） | inactive 链表（从头到尾）与页状态 |
| --- | --- | --- |
| state-1 | 空 | `buffer 0(block 0, ref 0, page=0x80416000)`，`buffer 7..1(block -1, ref 0, page=0)` |
| state-2 | 空 | `buffer 1(block 5000, ref 0, page=0x80418000)`，`buffer 0(block 0, ref 0, page=0x80416000)`，`buffer 7..2(block -1, ref 0, page=0)` |
| state-3 | 空 | `buffer 2(block 5000, ref 0, page=0x80418000)`，其余节点 `block -1, ref 0, page=0`；此前 flush 释放了旧数据页，重新从磁盘读入 block 5000 |
| state-4 | `buffer 2(5000)`, `buffer 3(5003)`, `buffer 4(5007)`, `buffer 5(5002)`, `buffer 6(5004)`，均 `ref = 1` | `buffer 1,0,7` 均 `ref = 0, block -1, page=0` |
| state-5 | `buffer 3(5003)`, `buffer 5(5002)`，均 `ref = 1` | `buffer 6(5004, page=0x8041c000)`, `buffer 2(5000, page=0x80418000)`, `buffer 4(5007, page=0x8041a000)`，以及 `buffer 1,0,7(block -1, ref 0, page=0)`；put 后归零节点移到 inactive `head->next` |
| state-6 | `buffer 3(5003)`, `buffer 5(5002)`，均 `ref = 1` | `buffer 6,2,4,1,0,7` 的页地址均变为 0、`block = -1`；`SYS_flush_buffer(3)` 回收了 inactive 尾部的 3 个数据页，未回收仍活跃的 buffer 3 和 5 |

**结果分析**：`state-4` 中连续获取 block 5000/5003/5007/5002/5004 后按题目要求的 miss 规则依次位于活跃链表中且 `ref = 1`；`state-5` 归还对应 buffer 后节点移动到 inactive 头部，`ref` 归零但数据页仍保留；`state-6` 的 `SYS_flush_buffer(3)` 只释放 inactive 链表中 3 个满足条件的数据页，活跃节点及其数据未受影响。`ABCDEFGH` 写入后被 `flush` 清除内存副本，再从磁盘重新读回仍一致，说明 `buffer_write` 与 `virtio_disk_rw` 的写盘、读盘路径均正确。

![官方测试 3 第一部分](lab-7需提交文件/tests/official-test-3-01.png)

![官方测试 3 第二部分](lab-7需提交文件/tests/official-test-3-02.png)

## 12. 自主测试及结果分析

自主测试选择“Buffer 资源耗尽情况下的 Bitmap 错误传播与资源恢复测试”，同时覆盖 D2 的 buffer 引用/回收边界和 D3 的 bitmap 一致性、写回持久化。完整测试源码、步骤、预期和实际输出见 `lab-7需提交文件/tests/self-test.md`。

测试在独立临时副本中设置 `N_BUFFER = N_BUFFER_TEST = 8`，使用 fresh `disk.img`，实际运行 `make -s build` 和 `make -s run`。核心过程与结果：

- 初始分配数据块得到 `1067`，分配 inode 得到 `0`；
- 持有 block 5000～5007 共 8 个 buffer 后，第 9 个未缓存块 5008 的 `SYS_get_block` 返回 `-1`；`SYS_flush_buffer(8)` 后 `SYS_show_buffer` 显示 8 个 active buffer 均 `ref = 1`且未被回收；
- 在全部 buffer 被占用时，`SYS_free_block(1067)`、`SYS_free_inode(0)`、`SYS_show_bitmap(0/1)`、`SYS_alloc_block`、`SYS_alloc_inode` 均返回 `-1`，打印 bitmap 时输出 `buffer_get failed`，没有 panic；
- 归还一个 buffer 后，重新打印 bitmap 仍显示 data bitmap 的 `1067` 与 inode bitmap 的 `0`，证明先前释放失败没有错误清除位图；再次释放两者均返回 `0`；
- 重复释放 data/inode 返回 `-1`，随后打印两个 bitmap 均为空；`SYS_flush_buffer(8)` 后再次打印仍为空；
- 再次申请得到 `1067` 和 inode `0`，证明释放已写回磁盘并可复用；
- 归还所有 buffer、释放重新申请的资源和 flush 后，最终输出 `self-test fails: 0` 与 `self-test: ALL PASS`。

自主测试结果说明：buffer 耗尽时的 bitmap 操作不再静默报告成功；在本次测试覆盖的场景下，未观察到引用或睡眠锁泄漏；释放和重复释放的返回值符合预期；flush 后重新读取位图证明持久化生效。完整实际输出和测试截图见下：

![自主测试](lab-7需提交文件/tests/self-test.png)

## 13. 实验总结与心得

1. **磁盘 I/O 与进程调度的协作**：磁盘驱动通过 `disk.vdisk_lock`、描述符链和 `b->disk` 标志提交异步请求，等待完成时通过 `proc_sleep` 让出 CPU，由磁盘中断调用 `proc_wakeup` 恢复进程；`fs_init` 必须放在可睡眠的 `proczero` 执行上下文中，而不是 `main` 的早期初始化阶段。
2. **缓存管理与资源生命周期**：`buffer_get` 的引用计数、active/inactive 链表和睡眠锁必须配合，严格遵循本课程规定的 `head->next`/`head->prev` 移动规则；引用归零只是可回收条件，`buffer_freemem` 才真正回收物理页并重置 `block_num`，`buf_valid` 防止未完成加载或复用旧数据时被误用。
3. **自旋锁和睡眠锁的边界**：全局自旋锁只保护短临界区，不能在持有它时等待睡眠锁或执行磁盘 I/O；同进程对同一 buffer 的重复请求通过 `sleeplock_holding` 在修改引用前拒绝，不同进程仍通过睡眠锁正常等待交接。
4. **位图管理与持久化**：bitmap 以 bit 为粒度管理资源，跨多个 block 扫描时必须限制最后一个块的有效位数；修改位图后必须 `buffer_write` 再归还 buffer；需要区分块已满、buffer 获取失败和重复释放等错误状态，并将状态逐层传播到系统调用。
5. **跨模块错误传播与验证**：`buffer_get` 的 `NULL`、bitmap 的 `BOOL` 状态、系统调用的 `-1`、`uvm_copy_pte` 的扩栈失败必须保持一致；许多问题只通过专项测试（buffer 耗尽、同进程重复获取、合法未映射栈页拷贝、4 GiB 边界写入）才能暴露，因此不能只依赖官方输出的表面通过，也不能通过修改测试、删除断言或更换编译器掩盖问题。
