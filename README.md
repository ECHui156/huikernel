# HuiKernel

HuiKernel 是华东师范大学 ECNU OSLab 2026 课程体系下，基于 RISC-V 64 位体系结构、运行于 QEMU `virt` 平台的教学型操作系统内核。项目使用 C 与 RISC-V 汇编实现，在教师提供的分阶段实验框架、接口定义、驱动基础与测试体系之上，完成了从 M-mode 启动、S-mode 内核初始化、Sv39 虚拟内存、Trap 与中断、多进程调度与生命周期，到块设备、简化文件系统、设备文件、ELF 装载与 22 个系统调用的完整链路。当前成果覆盖 Lab1–Lab9。仓库默认展示分支为 `master`，根目录 `README.md` 为项目总览；课程实验最终累积版本位于 `lab-9` 分支（截至本文档修订时，代码基线提交为 `07a157b`；Lab9 功能及测试基线为 `32bdf52`）。`master` 在整理前功能基线 `668ba74` 基础上补充了文件级来源与修改声明；相关整理仅涉及注释与文档，不改变功能与构建行为，详见第 11 节和 [docs/SOURCE-ATTRIBUTION.md](docs/SOURCE-ATTRIBUTION.md)。

本文档面向课程教师、助教、操作系统设计赛评审以及其他希望了解实现细节的开发者，重点说明最终源码的实际设计、模块协作、测试证据、工程改进和已知边界。

## 目录

- [1. HuiKernel](#1-huikernel)
- [2. 内核总体架构](#2-内核总体架构)
- [3. 从机器启动到完整实验内核](#3-从机器启动到完整实验内核)
- [4. 核心系统模块设计](#4-核心系统模块设计)
- [5. 从一次用户程序运行理解整个内核](#5-从一次用户程序运行理解整个内核)
- [6. 实现重点、工程改进与增量贡献](#6-实现重点工程改进与增量贡献)
- [7. 功能测试与性能评估](#7-功能测试与性能评估)
- [8. 编译、运行与复现](#8-编译运行与复现)
- [9. 项目局限与后续发展](#9-项目局限与后续发展)
- [10. 实验报告与过程性材料](#10-实验报告与过程性材料)
- [11. 基础版本、来源与增量贡献](#11-基础版本来源与增量贡献)
- [12. AI 辅助开发说明](#12-ai-辅助开发说明)
- [13. 开源许可与致谢](#13-开源许可与致谢)

## 1. HuiKernel

HuiKernel 的目标是在清晰、可核验的教学框架内建立一个小型但完整的操作系统内核：它能够启动双核 RISC-V 处理器，管理 128 MiB 物理内存与 Sv39 页表，接收时钟、UART 与 VirtIO 中断，加载并运行多个用户进程，通过系统调用操作磁盘上的文件、目录与设备，并依据 ELF 程序头装载新程序。项目不是对成熟通用操作系统的复刻，也不以生产级性能或完整 POSIX 语义为目标；其价值在于把启动、内存、中断、进程、同步、缓存、文件系统、设备与程序装载串成可运行、可测试、可追溯的系统。

| 项目 | 核实后的技术概况 |
| --- | --- |
| 体系结构 | RISC-V 64 位（RV64），M/S/U 三级特权级，Sv39 三级页表（39 位虚拟地址） |
| 运行平台 | QEMU `virt`，`-machine virt -bios none`，`-m 128M -smp 2 -nographic` |
| 开发语言 | C 与 RISC-V 汇编；主机侧 `mkfs` 为 C 程序 |
| 处理器配置 | `NCPU = 2`、`CPUNUM = 2`；时钟节拍间隔 `INTERVAL = 1000000`（QEMU 10 MHz timebase 下约 0.1 s） |
| 物理内存 | 128 MiB，4 KiB 页；内核区与用户区各自使用自旋锁保护的空闲页链表；`KERN_PAGES = 1024` 预留给内核区 |
| 虚拟内存 | Sv39 三级页表；内核直接映射与外设寄存器映射；用户堆 `brk`、按需扩展用户栈、匿名 `mmap`/`munmap`、页表复制与递归销毁 |
| 进程管理 | 最多 32 个 PCB；时间片抢占与每 CPU 轮转扫描；`fork`/`exec`/`exit`/`wait`/`sleep`/`wakeup`；睡眠锁与进程睡眠协议 |
| 文件系统 | 4096 字节块，逻辑镜像 5,373,079,552 字节（约 5.00 GiB，即 5,124 MiB）；超级块、inode/data 位图、65536 个 inode、1,310,720 个数据块；直接、一级与二级间接索引；单块目录、路径解析与硬链接 |
| 文件与设备 | 全局 `file_table[128]`、每进程 `open_file[10]`；`/dev` 下 6 个预设设备文件 `stdin`、`stdout`、`stderr`、`zero`、`null`、`gpt0`；`N_DEVICE = 16` |
| 缓存与块设备 | 默认 `N_BUFFER = 16384` 个 buffer；active/inactive 双链表 LRU；VirtIO MMIO v1 块设备，每个请求使用 3 个描述符，队列长度 8 |
| 系统调用 | 最终 ABI 共 22 个系统调用（编号 1–22），覆盖内存、进程、文件、目录与设备操作 |
| 构建系统 | GNU Make；`riscv64-linux-gnu-gcc`/`ld`/`objcopy` 编译 RISC-V 内核与用户程序；主机 `gcc` 编译 `mkfs`；`xxd` 生成 `initcode.h` |
| 完成程度 | Lab1–Lab9 均已实现；四项 Lab9 官方测试、阶段专项测试与自主测试均有真实 QEMU 记录；未开展系统化性能基准评估 |
| 许可证 | 源代码：[GPL-2.0](LICENSE)；原创文档：[CC BY-SA 4.0](LICENSE-DOCS.md)，具体范围及例外见第13节 |

### 1.1 已具备的系统能力

- 双核从 M-mode 启动并转入 S-mode，完成 UART、自旋锁、物理内存、内核页表、进程池和 Trap 初始化。
- 建立 M-mode 时钟转发、S-mode 软件中断、PLIC 外部中断和 UART 接收中断路径，支持时钟抢占、定时睡眠与控制台行缓冲输入。
- 创建首个用户进程 `proczero`，支持 `fork` 复制地址空间、`exec` 装载 ELF、`exit` 进入 ZOMBIE、`wait` 回收并复用 PCB。
- 实现用户态与内核态之间的跨页数据复制、合法未映射栈页的按需扩展、堆增长与收缩，以及匿名 `mmap`/`munmap`。
- 实现基于自定义磁盘镜像的文件系统：超级块、inode/data 位图、Buffer Cache、inode 缓存、直接/一级/二级间接索引、单块目录、绝对与相对路径解析。
- 实现文件描述符、`file_t` 共享偏移量协议、工作目录、硬链接、设备文件、目录项枚举、创建与删除操作。
- 支持 `stdin`/`stdout`/`stderr`、`/dev/zero`、`/dev/null` 以及课程预设的 `/dev/gpt0` 问答设备；`/dev/gpt0` 只是固定问答演示设备，不接入任何真实 GPT 或大模型推理服务。
- 通过 22 个系统调用向用户程序提供内存、进程、文件、目录与设备接口；系统调用入口对用户地址、路径、参数长度与权限进行显式检查。

### 1.2 代码规模与统计口径

以下为整理前功能基线提交 `668ba74` 的源码规模统计（按 `wc -l`，包含注释、空行和教师提供的框架代码，不将仓库总量当作项目作者独立编写的行数）：

| 目录 | 文件数 | 行数 | 说明 |
| --- | ---: | ---: | --- |
| `src/kernel` | 56 | 8,142 | `.c` 6,473 行、`.h` 1,355 行、`.S` 314 行；包含教师骨架、类型/接口、驱动基础与本组实现 |
| `src/user` | 11 | 893 | 用户运行库、`initcode.c` 与 `test_1.c`–`test_4.c`；其中 `.c` 共 661 行 |
| `src/mkfs` | 2 | 437 | `mkfs.c` 330 行与 `mkfs.h` 107 行；基于教师工具做最小修复 |
| `src/loader` | 2 | 74 | `kernel.ld` 42 行与 `user.ld` 32 行两个链接脚本 |
| 合计 | 71 | 9,546 | 上述四个目录中的 `.c`/`.h`/`.S`/`.ld` 文件，按 `wc -l` 统计 |

统计方法示例：

```sh
find src/kernel -type f \( -name '*.c' -o -name '*.h' -o -name '*.S' \) \
  -print0 | xargs -0 cat | wc -l
```

相对于教师仓库的 Lab9 学生骨架（远端分支 `other/lab9`，提交 `a5b97aa`），对整理前提交 `668ba74` 执行 `git diff --numstat other/lab9..668ba74 -- src Makefile common.mk` 得到 38 个文件、4,434 行新增、734 行删除。`other` 是本项目开发环境中教师仓库的本地远程名称；其他开发者需根据自己的远程配置使用相应名称。该差异包含恢复本地 Lab1–Lab8 实现、合入教师骨架、精确增量合并与后续修复，只用于说明相对基线的改动规模，不等同于独立的原创代码量，也不能据此推导 AI 与人工各自贡献的精确行数。更细的来源与 AI 分工见第 11、12 节。

截至本轮来源与修改声明整理完成，`src/` 仍为 71 个文件，按 `wc -l` 为 10,498 行（`src/kernel` 9,042、`src/user` 893、`src/mkfs` 467、`src/loader` 96）；较 `668ba74` 增加的 952 行全部为文件头来源/修改声明及局部来源注释，`Makefile` 与 `common.mk` 另增加 18 行 `#` 注释。包含这些注释后，当前工作树相对 `other/lab9` 的 `src/`、`Makefile`、`common.mk` 差异为 62 个文件、+5,404/−734 行（`git diff --numstat other/lab9 -- src Makefile common.mk`）；这些注释差异不代表新增内核功能或独立原创实现。逐文件来源、分类和修改日期见 [docs/SOURCE-ATTRIBUTION.md](docs/SOURCE-ATTRIBUTION.md)。

## 2. 内核总体架构

HuiKernel 采用“单一地址空间内核 + 每进程独立用户页表”的结构。内核在 M-mode 完成最基本的启动与时钟硬件初始化后转入 S-mode；用户程序运行在 U-mode，通过异常与中断在用户页表和内核页表之间切换。S-mode 内核内部按启动、锁、内存、Trap、进程、系统调用和文件系统分层组织，但模块之间保持直接函数调用与明确的锁协议，而不是微内核式消息传递。

```mermaid
flowchart TB
    APP["U-mode 用户程序<br/>initcode / test_1..4<br/>src/user"]
    subgraph K["S-mode 内核"]
        SC["System Call Interface<br/>syscall.c / sysfunc.c"]
        TR["Trap / Interrupt<br/>trap.S / trampoline.S<br/>trap_kernel.c / trap_user.c<br/>timer.c / plic.c"]
        PR["Process Management<br/>proc.c / exec.c"]
        VM["Virtual Memory Management<br/>uvm.c / kvm.c / mmap.c"]
        PM["Physical Memory Management<br/>pmem.c"]
        FS["File System<br/>fs.c / inode.c / dentry.c<br/>device.c / bitmap.c"]
        BC["Buffer Cache<br/>buf.c"]
        IO["Console / UART / VirtIO<br/>console.c / uart.c / print.c<br/>virtio.c"]
    end
    HW["RISC-V Hardware / QEMU virt<br/>2 × RV64 hart · Sv39 · CLINT · PLIC<br/>16550A UART · VirtIO MMIO Block"]

    APP -->|"ecall / page fault / interrupt"| TR
    TR -->|"ecall 分派"| SC
    SC --> PR
    SC --> VM
    SC --> FS
    PR -->|"页表/地址空间/资源生命周期"| VM
    PR -->|"cwd / open_file 继承与回收"| FS
    VM --> PM
    FS --> PM
    FS --> BC
    BC --> IO
    TR --> HW
    VM --> HW
    IO --> HW
```

### 2.1 用户态与内核态边界

1. 用户程序通过 `ecall` 发起系统调用；执行数据读写时，可能因页面未映射或权限不足产生 Load Page Fault（13）或 Store/AMO Page Fault（15），当前内核仅对其中符合用户栈扩展条件的缺页执行按需分配。取指阶段的未映射或无权限访问会产生 Instruction Page Fault（12），当前未实现通用指令缺页恢复。外部设备与时钟中断也会打断用户执行。
2. U-mode Trap 首先进入位于 `trampoline` 高地址别名的 `user_vector`。该跳板页同时映射在用户页表和内核页表中，代码把通用寄存器保存到当前进程的 `trapframe`，加载内核栈顶、hartid、内核 Trap 入口与内核页表 `satp`，随后跳转到 `trap_user_handler`。
3. `trap_user_handler` 读取 `scause/sepc/stval`，区分中断、`U-mode ecall` 与用户页故障；系统调用通过 `trapframe` 的 `a7` 查表分派，参数从 `a0`–`a5` 读取，返回值写回 `a0`。返回前由 `trap_user_return` 和 `user_return` 切回用户页表、恢复寄存器并执行 `sret`。
4. S-mode 内部发生中断或被抢占时使用 `kernel_vector`，在进程内核栈或调度器栈上保存寄存器并调用 `trap_kernel_handler`；时钟中断清除 SSIP 后调用 `proc_yield`，PLIC 外部中断按 IRQ 分发到 UART 或 VirtIO 驱动。
5. `trap_user_handler` 和 `trap_kernel_handler` 都使用完整 `scause` 原因码，避免只取低 4 位导致异常编号混淆；内核 Trap 在可能发生调度后恢复进入时保存的 `sepc/sstatus`。

`syscall()` 在服务函数返回后重新读取 `myproc()->tf` 再写入返回值；这一细节是 `exec` 替换进程页表和 trapframe 后，系统调用仍能正确返回新用户现场的前提。源码见 [`src/kernel/trap/trampoline.S`](src/kernel/trap/trampoline.S)、[`src/kernel/trap/trap_user.c`](src/kernel/trap/trap_user.c)、[`src/kernel/trap/trap_kernel.c`](src/kernel/trap/trap_kernel.c) 与 [`src/kernel/syscall/syscall.c`](src/kernel/syscall/syscall.c)。

### 2.2 模块协作关系

- **进程管理与内存管理**：`proc_pgtbl_init` 建立用户页表与 trapframe/trampoline 映射；`proc_fork` 通过 `uvm_copy_pgtbl` 复制代码、数据、堆、栈和 `mmap` 页面，并深拷贝 `mmap_region` 链表；`proc_free` 调用 `uvm_destroy_pgtbl` 归还用户页和页表页。
- **进程管理与文件系统**：`proc_t` 保存当前工作目录 `cwd` 与 `open_file[10]`；`fork` 使用 `inode_dup`/`file_dup` 继承引用；`proc_wait` 在锁内摘出子进程文件与 cwd，解锁后执行 `file_close`/`inode_put`，避免持有自旋锁等待睡眠锁或磁盘 I/O。
- **文件系统与内存管理**：用户数据在 `uvm_copyin`/`uvm_copyout` 中经页表翻译；合法未映射栈页在命中当前运行进程、同一页表和栈区边界时复用 `uvm_ustack_grow`。普通文件内容经 Buffer Cache 读写磁盘，目录内容只使用单个数据块。
- **文件系统与设备层**：设备文件读写按主设备号分发到控制台或虚拟设备回调；`/dev/stderr` 固定输出 `ERROR: ` 前缀，`/dev/gpt0` 提供课程预设问答，`/dev/zero` 与 `/dev/null` 为简化虚拟设备。阻塞式标准输入通过 `cons_read` 在控制台自旋锁下睡眠，不占用文件 inode 睡眠锁。
- **文件系统与 Buffer Cache/VirtIO**：磁盘访问统一经过 `buf.c` 的 buffer 引用计数、active/inactive 链表和每 buffer 睡眠锁；未命中时由 `virtio_disk_rw` 提交请求并在 `b->disk` 上睡眠，完成中断唤醒等待者。

### 2.3 项目目录结构

```text
.
├── Makefile / common.mk         构建、QEMU 运行与调试配置
├── 前置Spec.md / Spec-Coding说明.md / Spec提交模板.md
├── docs/                        Lab1–Lab9 报告、Spec、反思、测试与日志
├── src/
│   ├── kernel/
│   │   ├── main.c               双核启动握手、初始化顺序与调度入口
│   │   ├── arch/                RISC-V 类型、CSR 访问与通用定义
│   │   ├── boot/                entry.S / start.c
│   │   ├── lock/                spinlock.c / sleeplock.c
│   │   ├── lib/                 cpu / console / uart / print / utils
│   │   ├── mem/                 pmem.c / kvm.c / uvm.c / mmap.c
│   │   ├── trap/                trap.S / trampoline.S / timer / PLIC / handlers
│   │   ├── proc/                proc.c / exec.c / swtch.S
│   │   ├── syscall/             syscall.c / sysfunc.c / 接口定义
│   │   └── fs/                  fs.c / inode.c / dentry.c / device.c / buf.c / bitmap.c / virtio.c
│   ├── user/                    initcode.c / syscall.c / help.c / test_1.c–test_4.c
│   ├── mkfs/                    主机侧 disk.img 构造工具
│   └── loader/                  kernel.ld / user.ld
└── picture/ pictures/           课程参考图片与历史截图目录
```

核心源文件职责概览：

| 目录/模块 | 关键文件 | 职责 |
| --- | --- | --- |
| 启动与入口 | [`src/kernel/boot/entry.S`](src/kernel/boot/entry.S)、[`src/kernel/boot/start.c`](src/kernel/boot/start.c)、[`src/kernel/main.c`](src/kernel/main.c) | 设置每核初始栈、M→S 切换、Trap 委托、时钟初始化、双核启动握手与初始化顺序 |
| 锁与 CPU 局部状态 | [`src/kernel/lock/`](src/kernel/lock/)、[`src/kernel/lib/cpu.c`](src/kernel/lib/cpu.c) | 自旋锁、中断嵌套关闭、睡眠锁、当前 hart/进程读取 |
| 物理与虚拟内存 | [`src/kernel/mem/`](src/kernel/mem/) | 物理页空闲链表、Sv39 页表、内核直接映射、用户拷贝、堆/栈、`mmap`、页表复制/销毁 |
| Trap 与中断 | [`src/kernel/trap/`](src/kernel/trap/) | 内核/用户 Trap 入口、trampoline、M-mode 时钟转发、PLIC、UART/VirtIO 中断分发 |
| 进程管理 | [`src/kernel/proc/proc.c`](src/kernel/proc/proc.c)、[`src/kernel/proc/exec.c`](src/kernel/proc/exec.c) | PCB/状态机/调度、`fork`/`exit`/`wait`/`sleep`/`wakeup`、`proc_exec` |
| 系统调用 | [`src/kernel/syscall/`](src/kernel/syscall/) | 系统调用表、参数读取、22 个服务函数、用户地址范围检查 |
| 文件系统 | [`src/kernel/fs/`](src/kernel/fs/) | 超级块、Buffer Cache、bitmap、inode、目录项、路径/链接、文件对象、设备分发、VirtIO 驱动 |
| 用户环境 | [`src/user/`](src/user/) | `initcode` 启动流程、系统调用封装、最小用户库、官方测试程序 |
| 镜像与链接 | [`src/mkfs/`](src/mkfs/)、[`src/loader/`](src/loader/) | 生成初始 `disk.img`；规定内核与用户 ELF 的链接布局 |

## 3. 从机器启动到完整实验内核

HuiKernel 按照“先让机器跑起来，再让程序跑起来，最后让程序使用持久化文件与设备”的顺序分九个实验建设。每个阶段都以前面的能力为前提，并在阶段末通过临时副本运行当时可用的测试；后续阶段合入新骨架时保留已验证实现，再补齐新的接口与边界。

### 3.1 第一阶段：建立内核基础设施（Lab1–Lab3）

- **Lab1：机器启动与基础输出。** 完成 M-mode 到 S-mode 的切换、双核启动握手、UART 输出、`printf`/`panic`/`assert` 与自旋锁。`entry.S` 按 `mhartid` 为每个核设置独立初始栈，`start.c` 设置 `mepc=main` 并执行 `mret`；Lab1 阶段 CPU0 完成 `print_init` 后置 `started=1`，CPU1 等待后再输出（最终 Lab9 的 `main.c` 将发布点后移到所有共享初始化完成之后，见 4.1 节）。自旋锁采用关中断、原子测试置位和内存屏障，解决多核输出交错与临界区保护问题。详见 [Lab1 报告](docs/lab-1.md)。
- **Lab2：物理内存与内核页表。** 把可分配物理内存按 4 KiB 划分为内核区和用户区两个 `alloc_region_t`，每个区域维护空闲页链表、自旋锁和 `allocable` 计数；实现 `pmem_init/alloc/free`。在 Sv39 基础上实现 `vm_getpte`、`vm_mappages`、`vm_unmappages` 与 `kvm_init`，为 UART、CLINT、PLIC、内核代码/数据、可分配内存建立内核直接映射，并通过 `satp` 开启 MMU。补充了并发申请/释放和 15 项 panic 负向测试。详见 [Lab2 报告](docs/lab-2.md)。
- **Lab3：中断与异常。** 在 M-mode 设置 `medeleg/mideleg` 委托、初始化每核 CLINT 时钟寄存器与 `timer_vector`；M-mode 时钟中断转发为 S-mode 软件中断，由 CPU0 在 `timer_interrupt_handler` 中更新全局 `ticks`，各 CPU 清除相应的软件中断挂起位，为 Lab6 引入基于时钟中断的抢占式调度提供基础。实现 PLIC 初始化、UART 16550A 中断识别、输入回显与 Backspace 处理，以及内核态 Trap 保存/恢复路径。修正了 IER 收发中断位定义与 `mret` 后 `MPIE` 使能问题。详见 [Lab3 报告](docs/lab-3.md)。

### 3.2 第二阶段：建立用户执行环境与多进程系统（Lab4–Lab6）

- **Lab4：首个用户进程。** 创建 `proczero`（PID 1），建立用户页表并映射 `TRAPFRAME`、共享 `TRAMPOLINE`、初始用户栈和 `initcode` 代码页；实现首次 `swtch → trap_user_return → user_return → sret` 进入 U-mode，以及 `user_vector → trap_user_handler → trap_user_return` 的完整往返。修正 `scause & 0xf` 截断原因码的问题，确保仅 U-mode `ecall` 将保存的 PC 前进 4 字节。详见 [Lab4 报告](docs/lab-4.md)。
- **Lab5：系统调用与用户虚拟内存。** 建立 `syscall()` 跳转表分发与 `arg_uint32/64/str` 参数读取，实现 `uvm_copyin/out` 逐页翻译与权限检查、`uvm_copyin_str` 有界复制、`sys_brk` 与 `uvm_heap_grow/ungrow`、用户栈缺页自动扩展、`mmap_region_node` 节点池和 `uvm_mmap/munmap`，以及 `uvm_copy_pgtbl/uvm_destroy_pgtbl`。修正了 `uvm_mmap` 返回类型与字符串终止符边界。详见 [Lab5 报告](docs/lab-5.md)。
- **Lab6：多进程调度与生命周期。** 引入 `N_PROC=32` 的 PCB 数组、每槽位独立内核栈 `KSTACK(i)`、进程状态机与调度器；实现时钟抢占、`fork`/`exit`/`wait`/`reparent`、`sleep`/`wakeup`、`timer_wait`、`sleeplock` 以及相关系统调用。调度器使用每 CPU `sched_next` 轮转起点，修复了低槽位进程长期占用 CPU 的问题；同时修复 `proc_sched` 跨 `swtch` 丢失 `cpu->origin`、`myproc` 读取缺少关中断保护、`proc_fork` 锁序不一致和 `sleeplock_holding` 竞态。详见 [Lab6 报告](docs/lab-6.md)。

### 3.3 第三阶段：构建文件系统并完成系统整合（Lab7–Lab9）

- **Lab7：磁盘、Buffer Cache 与 Bitmap。** 接入 VirtIO MMIO 块设备、PLIC 磁盘中断和可睡眠的磁盘 I/O；实现 `fs_init` 读取超级块、`buf.c` 的 active/inactive 缓存链表与 LRU 规则、每 buffer 睡眠锁、`bitmap.c` 跨块搜索/置位/清除与写回；修复 `mkfs` 32 位偏移溢出和 `block_read` 误用 `write`，并修复内核拷贝访问合法未映射栈页触发断言以及同进程重复获取 buffer 的自死锁。详见 [Lab7 报告](docs/lab-7.md)。
- **Lab8：inode、目录项与绝对路径。** 实现内存/磁盘 inode 的分层缓存、延迟加载 `valid_info`、`ref`/`inode_busy` 生命周期、直接与一级/二级间接索引、数据块读写及递归释放；实现单块目录的 `dentry_search/create/delete`、绝对路径逐层解析与父目录解析。修复 inode 并发删除/创建编号复用竞争、超长路径分量截断误匹配和目录项 inode 编号越界检查。详见 [Lab8 报告](docs/lab-8.md)。
- **Lab9：文件管理、设备、ELF 与全系统整合。** 实现文件对象、fd 表、工作目录、相对路径、硬链接、设备文件、目录连续读取逻辑偏移、父子目录 `nlink`；实现 `sys_exec` 参数复制与 `proc_exec` 提交式 ELF 装载，补齐 10、11、14–22 共 11 个系统调用，并加入用户地址/缓冲区检查、`find_free_fd` 预检查和失败回滚。完成四项官方测试与一项 fd 表耗尽自主测试。详见 [Lab9 报告](docs/lab-9.md)。

### 3.4 Lab1–Lab9 演进表

| 阶段 | 建立的核心能力 | 主要解决的问题或边界 | 为后续提供的依赖 | 报告 |
| --- | --- | --- | --- | --- |
| Lab1 | 双核 M→S 启动、UART、`printf`、自旋锁 | 多核输出串行化、初始栈与启动同步 | 内核入口、控制台输出、自旋锁 | [Lab1](docs/lab-1.md) |
| Lab2 | 物理页管理器、Sv39 页表、内核 MMU 映射 | 页分配并发保护、映射/解映射断言、内核直接映射 | 所有内核内存与用户页表基础 | [Lab2](docs/lab-2.md) |
| Lab3 | M/S Trap 入口、CLINT 时钟转发、PLIC/UART 中断 | `MPIE` 使能、IER 位定义、Trap 分发与回显 | 时钟中断与 Trap 基础、外设事件、用户 Trap 基础 | [Lab3](docs/lab-3.md) |
| Lab4 | 首进程、`trapframe`/`trampoline`、U↔S 往返 | `ecall` 返回 PC 与完整 `scause` 原因码、用户/跳板页权限 | 用户执行环境、Trapframe 生命周期 | [Lab4](docs/lab-4.md) |
| Lab5 | 系统调用分发、用户数据拷贝、堆/栈/`mmap`、页表复制销毁 | 字符串终止符、`uvm_mmap` 返回值、堆与 mmap 边界 | 进程地址空间与用户接口 | [Lab5](docs/lab-5.md) |
| Lab6 | 多进程 PCB、调度/抢占、`fork/exit/wait/sleep`、睡眠锁 | 调度轮转、`origin` 中断状态、锁序与睡眠唤醒 | 后续系统调用/文件资源所需进程上下文 | [Lab6](docs/lab-6.md) |
| Lab7 | VirtIO、Buffer Cache/LRU、Bitmap、VirtIO 中断 | 用户栈内核拷贝、`buffer_get` 失败语义、bitmap 错误传播、自死锁、`mkfs` 偏移 | 磁盘块 I/O、缓存与资源分配 | [Lab7](docs/lab-7.md) |
| Lab8 | inode 缓存/索引/读写、目录项、绝对路径解析 | inode 并发删除竞争、路径截断、inode 编号校验 | 持久化文件数据组织与路径层次 | [Lab8](docs/lab-8.md) |
| Lab9 | 文件对象/fd、cwd、链接、设备文件、ELF/exec、22 系统调用 | 目录连续读偏移、父子目录 nlink、进程 fd 表耗尽创建副作用、ELF 入口与用户缓冲区检查 | 完整用户程序执行与文件/设备访问 | [Lab9](docs/lab-9.md) |

这一顺序的依赖关系是明确的：没有 Lab1 的入口与串口就无法观察结果；没有 Lab2 的物理页和页表，就没有用户地址空间与进程隔离；没有 Lab3 的 Trap/时钟/PLIC，就缺少后续抢占式调度与外设中断的基础；Lab4–Lab5 把内核从“内核态程序”推进到“能运行用户程序并安全收发数据”；Lab6 提供多进程与睡眠/唤醒，才使 Lab7 的磁盘 I/O 可以在等待中断时让出 CPU；Lab7 的块缓存与位图是 Lab8 inode/目录持久化的基础；Lab8 的 inode 与目录路径又是 Lab9 文件对象、设备文件和 ELF 装载的基础。

## 4. 核心系统模块设计

### 4.1 内核启动与多核初始化

相关源码：[`src/kernel/boot/entry.S`](src/kernel/boot/entry.S)、[`src/kernel/boot/start.c`](src/kernel/boot/start.c)、[`src/kernel/main.c`](src/kernel/main.c)、[`src/kernel/lock/spinlock.c`](src/kernel/lock/spinlock.c)、[`src/kernel/lib/print.c`](src/kernel/lib/print.c)。

**启动流程**

1. QEMU `virt` 把内核镜像装入 `0x80000000`，按 `kernel.ld` 的 `ENTRY(_entry)` 从 `_entry` 开始执行，此时处理器处于 M-mode。`entry.S` 读取 `mhartid`，计算 `sp = CPU_stack + (hartid + 1) * 4096`，跳转到 `start()`。
2. `start()` 关闭分页（`satp = 0`），把 hartid 保存在 `tp` 供 S-mode 的 `mycpuid()` 使用；写 `medeleg = 0xffff`、`mideleg = 0xffff` 把异常和 S/U-mode 中断委托给 S-mode；设置 `mstatus.MPP = S` 并同时置 `MPIE`，设置 `mepc = main`。
3. 时钟硬件是唯一必须在 M-mode 初始化的中断源：每个 hart 调用 `timer_init()`，将 `MTIMECMP` 设为 `MTIME + INTERVAL`，准备 `mscratch` 暂存区、设置 `mtvec = timer_vector` 并开启 `MIE_MTIE` 和 `mstatus.MIE`，最后通过 `mret` 转入 S-mode 的 `main()`。
4. `main()` 按 CPU 分工初始化。CPU0 依次执行 `print_init → pmem_init → kvm_init → kvm_inithart → mmap_init → virtio_disk_init → proc_init → proc_make_first → trap_kernel_init → trap_kernel_inithart`，然后设置 `started = 1`；CPU1 等待 `started` 与内存屏障后执行自己的 `kvm_inithart`、打印启动信息并调用 `trap_kernel_inithart`。两个 hart 最终进入 `proc_scheduler()`。
5. 初始化顺序保证共享资源先于使用：物理内存和内核页表先于进程/fs 初始化；`mmap_init` 在 `proc_make_first` 申请用户进程前完成；`virtio_disk_init` 在首进程初始化文件系统前完成；进程池和首进程在通用 Trap 初始化前就绪，避免时钟中断访问空的 `myproc()`。

**多核同步与输出**

- `spinlock_t` 包含 `locked`、名称与持有者 `cpuid`。`spinlock_acquire` 先调用 `push_off()` 关闭本核中断并记录最外层中断状态，再用 `__sync_lock_test_and_set` 原子获取锁、以 `__sync_synchronize` 获取内存屏障；`spinlock_release` 清除持有者、执行释放屏障、原子清零并 `pop_off()` 恢复中断。`push_off/pop_off` 使用 `cpu->noff` 与 `cpu->origin` 支持嵌套关中断。
- `printf` 在整个格式化输出期间持有 `print_lk`，底层 `uart_putc_sync` 负责单字符轮询和本核中断安全；UART 中断回显通过同一 `print_lk` 串行化，避免多核字符级交错。
- 控制台在 [`src/kernel/lib/console.c`](src/kernel/lib/console.c) 中维护 128 字节环形输入缓冲、`read_idx/writ_idx/edit_idx` 与自旋锁。`cons_edit` 处理 Ctrl-U、Backspace/Ctrl-H/`0x7f`、`\r → \n`，只有在遇到换行或缓冲满时推进 `writ_idx` 并 `proc_wakeup`，实现行缓冲输入；`cons_read` 在缓冲为空时通过 `proc_sleep(&cons.read_idx, &cons.lk)` 释放控制台锁后睡眠。

**设计取舍与限制**

- 内核采用高地址 trampoline 与固定 `KSTACK(i)` 映射，避免在用户页表和内核页表之间切换时失去指令映射；`kvm_init` 一次性为 `N_PROC` 个 PCB 槽位预映射内核栈，简化调度切换但占用固定内核页。
- 启动同步使用全局 `started` 标志和内存屏障，适合最大 `NCPU = 2` 的课程配置；没有通用 CPU 热插拔或多核启动协议。
- 自旋锁是忙等实现，依赖“短临界区 + 关中断”的约定；不支持锁优先级继承、递归锁或运行时锁检测。

### 4.2 物理内存与虚拟内存管理

相关源码：[`src/kernel/mem/pmem.c`](src/kernel/mem/pmem.c)、[`src/kernel/mem/kvm.c`](src/kernel/mem/kvm.c)、[`src/kernel/mem/uvm.c`](src/kernel/mem/uvm.c)、[`src/kernel/mem/mmap.c`](src/kernel/mem/mmap.c)、[`src/kernel/mem/type.h`](src/kernel/mem/type.h)。

**物理内存组织**

- 可用物理区从链接脚本确定的 `ALLOC_BEGIN` 到 `ALLOC_END = 0x80000000 + 128M`（`kernel.ld` 中定义），按 4 KiB 划分。前 `KERN_PAGES = 1024` 页归 `kern_region`，其余归 `user_region`；两个 `alloc_region_t` 各自拥有起止地址、自旋锁、`allocable` 计数和单链表头。
- 空闲页本身前 64 位保存 `next` 指针，不需要额外节点数组。`region_init` 按物理地址递增串链；`pmem_alloc` 持锁摘除链表头、递减计数，解锁后清零整页返回；`pmem_free` 校验页对齐和区域归属，持锁头插、递增计数。分配和释放为 O(1) 锁内操作，页面耗尽时打印区域名并 panic。
- `pmem_stat` 在 Lab9 中实现，分别获取 `kern_region.lk` 与 `user_region.lk`，把 `allocable` 复制到局部变量后写出，不持锁打印、不同时占用两把区域锁，并允许输出指针为空。

**内核页表**

`kvm_init` 申请顶级页表页，为 UART、CLINT、PLIC、VirtIO 寄存器页建立直接映射（RW）；为内核代码区建立 RX、内核数据区与可分配内存区建立 RW；把共享 `trampoline` 映射到高地址 `TRAMPOLINE`，并为每个 PCB 槽位分配一页映射到 `KSTACK(i)`。`kvm_inithart` 写入 `satp = MAKE_SATP(kernel_pgtbl)` 并执行 `sfence_vma`。`vm_getpte(pgtbl, va, alloc)` 逐级使用 `VA_TO_VPN` 查询/创建页表；`pgtbl == NULL` 时回退到内核页表，供 VirtIO 驱动把内核栈上的 `buf0` 翻译为物理地址。`vm_mappages`/`vm_unmappages` 按页写 PTE、解映射并按 `freeit` 归还物理页；所有入口用断言检查对齐、长度和地址范围。

**用户地址空间布局**

```text
VA_MAX (1 << 38)
  VA_MAX - PGSIZE             TRAMPOLINE：1 页，RX，不置 PTE_U，内核/用户页表共享
  TRAPFRAME = VA_MAX - 2*PGSIZE
                               TRAPFRAME：1 页，RW，不置 PTE_U，每进程私有
                               [MMAP_END, TRAPFRAME) 用户栈保留区（最大 16 MiB）
                               ustack 从 TRAPFRAME 向下按需扩展
  MMAP_END = TRAPFRAME - 16 MiB
                               [MMAP_BEGIN, MMAP_END) 匿名 mmap 区域（64 MiB）
  MMAP_BEGIN = MMAP_END - 64 MiB
                               heap: [heap_base, heap_top)，由 brk 调整
  USER_BASE = 0x1000           用户代码/数据起始页（initcode 或 ELF 装载）
  [0x0000, 0x0fff]             不映射的保护页
```

**用户拷贝、堆、栈与 mmap**

- `uvm_copyin`/`uvm_copyout` 按页循环：计算 `ALIGN_DOWN` 页地址、页内偏移与本轮长度，检查 PTE 有效、叶子、`PTE_U` 以及方向所需 `PTE_R`/`PTE_W`，再把物理页偏移作为内核可访问地址执行 `memmove`。`uvm_copyin_str` 最多复制 `maxlen` 字节，成功遇到 `\0` 时停止；不保证在达到上限时自动补终止符，调用者使用 `STR_MAXLEN + 1` 缓冲区并自行置尾。
- 为覆盖系统调用在内核中访问尚未映射的用户栈页，`uvm_copy_pte` 在 PTE 缺失且当前进程 `RUNNING`、页表相同、目标页属于合法栈区间时调用 `uvm_ustack_grow`，更新 `p->ustack_npage` 后重新查询；其他情况保留原有断言，不把权限错误或非法地址当作扩栈。
- `proc_t` 保存 `heap_top` 与不可收缩的 `heap_base`。`sys_brk(0)` 查询当前堆顶；`sys_brk(new_top)` 拒绝低于 `heap_base` 或高于 `MMAP_BEGIN` 的请求，增长/收缩差值须适应 `uint32` 参数。`uvm_heap_grow` 以 `flag | PTE_U` 映射新页，因此普通堆使用 `PTE_R | PTE_W`，ELF `prepare_heap` 可以根据 program header 设置 `R/W/X`；`uvm_heap_ungrow` 只解除完全位于新堆顶以上的整页。
- 用户栈初始只有 `[TRAPFRAME - PGSIZE, TRAPFRAME)` 一页。用户态数据读写访问合法但尚未映射的更低栈页时，会触发 Load Page Fault（13）或 Store/AMO Page Fault（15）；`trap_user_handler` 调用 `uvm_ustack_grow`，函数检查 `page_va >= MMAP_END`、目标页位于旧栈底以下且待扩展区间全部未映射，逐页分配并映射为 `PTE_R | PTE_W | PTE_U`，返回新的 `ustack_npage`。成功后不修改 `sepc`，由 `sret` 重试触发指令；失败则 panic/报告异常。该机制只处理符合上述条件的用户栈扩展，不构成通用缺页恢复。
- `mmap.c` 维护 `N_MMAP = 256` 个 `mmap_region_node_t` 全局节点池（自旋锁保护）。每个进程的 `p->mmap` 为按 `begin` 递增、互不重叠且尽量合并的已分配区域链。`sys_mmap` 在系统调用层校验页对齐、范围、溢出与重叠，合法时调用 `uvm_mmap`：自动选址使用 first-fit 扫描空隙，插入后与相邻区域合并，再逐页 `pmem_alloc(false)` 并映射为 `perm | PTE_U`；`sys_munmap` 校验目标完全落在某个已分配区域后调用 `uvm_munmap`，按左裁、右裁、整段删除或中间拆分更新链表并 `vm_unmappages(..., true)` 释放物理页。
- 设计限制：`uvm_mmap`/`uvm_heap_grow` 内部在物理页或节点分配失败时按课程约定 panic；`sys_mmap`/`sys_munmap`/`sys_brk` 负责在进入内部实现前拒绝非法参数并返回 `-1`，没有实现部分分配后的全量回滚。`mmap` 仅支持匿名页，没有文件映射、权限修改或写时复制。

**地址空间复制与销毁**

`uvm_copy_pgtbl` 对 `[USER_BASE, heap_top)` 的代码/数据/堆、已分配用户栈页以及每个 `mmap` 区域逐页申请新物理页、复制整页内容并保留原 PTE 标志；`trapframe` 与 `trampoline` 不在该范围内，前者由新进程单独分配，后者共享。`uvm_destroy_pgtbl` 先用 `freeit=true` 解除并释放私有 trapframe，再以 `freeit=false` 解除共享 trampoline，最后递归 `destroy_pgtbl`：叶子页归还用户区，中间页表页归还内核区，顶级页表也归还内核区。`proc_free` 在销毁页表后逐个归还 mmap 描述节点并把 PCB 槽位重新发布为 `UNUSED`。

### 4.3 中断、异常与系统调用

相关源码：[`src/kernel/trap/`](src/kernel/trap/)、[`src/kernel/syscall/syscall.c`](src/kernel/syscall/syscall.c)、[`src/kernel/syscall/sysfunc.c`](src/kernel/syscall/sysfunc.c)、[`src/kernel/syscall/type.h`](src/kernel/syscall/type.h)、[`src/user/syscall_num.h`](src/user/syscall_num.h)。

**Trap 入口与分工**

- 内核态 Trap 入口 `kernel_vector` 在进入时压栈保存通用寄存器，调用 C 函数 `trap_kernel_handler`，返回后恢复寄存器并 `sret`。该路径处理 S-mode 软件中断（M-mode 时钟转发）、PLIC 外部中断（UART/VirtIO）以及内核异常。
- 用户态 Trap 入口位于 `trampoline` 段的 `user_vector`。它利用 `sscratch` 取得并保存 `TRAPFRAME`，保存全部寄存器后从 trapframe 读取内核栈顶、hartid、`trap_user_handler` 地址与内核 `satp`；完成所有加载后切换 `satp` 和 `sfence.vma`，再跳转 C 处理函数。
- `trap_user_return` 在返回前关闭中断，填写 trapframe 中下次进入内核所需的 `user_to_kern_satp/sp/trapvector/hartid`，设置 `sstatus.SPP=0`、`SPIE=1`、`sepc` 与用户 Trap 入口地址，最后经高地址 `user_return` 切换用户页表、恢复寄存器并 `sret`。
- `trap_user_handler` 确认来自 U-mode 且中断关闭，先保存用户 `sepc` 到 `tf->user_to_kern_epc`，再将 `stvec` 改为 `kernel_vector`。中断分支不修改保存的 PC；只有 `scause == 8` 的 U-mode `ecall` 分支将 `user_to_kern_epc += 4`；Load Page Fault（13）或 Store/AMO Page Fault（15）尝试调用 `uvm_ustack_grow` 并以原 `sepc` 重试；未实现通用缺页恢复，扩栈条件不满足或其他异常时打印信息后 panic。
- `trap_kernel_handler` 使用完整 `trap_id = scause & ~(1ULL<<63)`，按中断位区分中断/异常，只对已知的软件中断 1 与外设中断 9 分发；访问 16 项 `interrupt_info`/`exception_info` 数组前检查 `trap_id < 16`，未知原因打印 `sepc/stval` 后 panic。若时钟路径在内核中触发了调度，返回前恢复本次进入时保存的 `sepc` 与 `sstatus`。

**时钟与外部中断**

- CLINT 的 `MTIMECMP` 到期触发 M-mode 时钟中断，`timer_vector` 把 `MTIMECMP` 增加 `INTERVAL`、向 `sip` 写入 `SSIP`（bit 1，值 2）并 `mret`；S-mode 收到软件中断后，仅 CPU0 在 `sys_timer.lk` 保护下执行 `timer_update()`（`ticks++` 并 `proc_wakeup(&sys_timer)`），每个 CPU 清除自己的 `sip & ~2` 后调用 `proc_yield()`。`timer_wait(ntick)` 在同一条件锁下检查 `ticks` 差值并 `proc_sleep(&sys_timer, &sys_timer.lk)`，醒来后循环重查。
- PLIC 配置 UART IRQ 10 与 VirtIO IRQ 1 的优先级和 hart 中断使能。`external_interrupt_handler` 通过 `plic_claim()` 领取中断号，UART 调用 `uart_intr()`，VirtIO 调用 `virtio_disk_intr()`，处理完成后 `plic_complete(irq)`。
- `uart_intr` 读取 IIR 识别接收数据可用/FIFO 超时，逐个读取 RHR 交给 `cons_edit(c)`；遇到 THR empty 中断时关闭 `IER_TX_ENABLE` 避免反复触发。回显批次使用 `print_lock()/print_unlock()` 与 `printf` 共享串行化。

**系统调用分发与用户边界检查**

用户程序调用 `sys_<name>` 封装，将调用号放入 `a7`、参数放入 `a0`–`a5` 后执行 `ecall`。`syscall()` 校验调用号范围与表项非空，按表调用服务函数；`arg_raw` 从当前 `tf` 读取寄存器的原始值，`arg_fd` 额外检查 fd 范围与 `open_file[fd]` 非空。`sys_exec` 等路径通过 `copy_user_string`/`copy_user_u64` 与 `user_range_accessible` 逐页检查 `PTE_V`、叶子、`PTE_U` 和目标权限，避免底层复制函数因非法用户地址触发断言；`sys_read` 要求目标缓冲区可写，`sys_write` 要求源缓冲区可读，`sys_fstat`/`sys_get_dentries` 要求输出缓冲区可写，零长度请求直接返回 0。

```mermaid
sequenceDiagram
    participant U as 用户程序
    participant T as trampoline
    participant H as trap处理器
    participant S as syscall
    participant K as 内核子系统
    U->>T: ecall，a7=调用号，a0..a5=参数
    T->>T: 保存通用寄存器到 trapframe 并切换内核页表/栈
    T->>H: 跳转到 trap_user_handler
    H->>H: 保存 sepc；ecall 时将保存的 PC 加 4
    H->>S: 按 a7 查表调用服务函数
    S->>K: arg_* 读取参数并调用进程/内存/文件服务
    K-->>S: 返回 uint64 结果
    S-->>H: 重新取当前 tf 并写回 a0
    H->>T: trap_user_return / user_return
    T-->>U: 恢复现场并 sret
```

**最终支持的系统调用（22 个）**

`SYS_MAX_NUM = 22`，分发表下标 0 不使用。下表按功能分类列出最终 ABI；Lab7、Lab8 阶段用于临时验证的 `alloc_block` 等测试接口并未保留在最终系统调用 ABI 中。

| 类别 | 编号与名称 | 说明 |
| --- | --- | --- |
| 内存 | 1 `SYS_brk` | 查询/调整用户堆顶，受 `heap_base` 与 `MMAP_BEGIN` 约束 |
| 内存 | 2 `SYS_mmap` | 创建匿名映射，指定页对齐地址或自动选址 |
| 内存 | 3 `SYS_munmap` | 解除完整落在已分配区域内的映射并释放物理页 |
| 进程 | 4 `SYS_fork` | 复制地址空间、trapframe、mmap、cwd 与打开文件引用 |
| 进程 | 5 `SYS_wait` | 等待并回收子进程，向非零用户地址写回退出码 |
| 进程 | 6 `SYS_exit` | 退出当前进程并进入 ZOMBIE，等待父进程回收 |
| 进程 | 7 `SYS_sleep` | 按相对 tick 数阻塞等待时钟 |
| 进程 | 8 `SYS_getpid` | 返回当前进程 PID |
| 进程 | 9 `SYS_exec` | 安全复制路径和参数，提交式装载 ELF 程序 |
| 文件 | 10 `SYS_open` | 校验打开模式，打开已有普通文件、目录或设备文件，支持按需创建普通文件并分配文件描述符 |
| 文件 | 11 `SYS_close` | 清空 fd 槽位并释放文件引用 |
| 文件 | 12 `SYS_read` | 从文件、目录或设备读取，写入用户缓冲区 |
| 文件 | 13 `SYS_write` | 向文件、目录（拒绝）或设备写入 |
| 文件 | 14 `SYS_lseek` | 按 SET/ADD/SUB 移动偏移并按边界夹取 |
| 文件 | 15 `SYS_dup` | 共享同一 `file_t` 与偏移量，分配新 fd |
| 文件 | 16 `SYS_fstat` | 获取类型、nlink、大小、inode 号与当前偏移快照 |
| 目录 | 17 `SYS_get_dentries` | 枚举目录有效目录项 |
| 目录 | 18 `SYS_mkdir` | 创建目录并写入 `.`/`..` 与父子 nlink |
| 目录 | 19 `SYS_chdir` | 验证目录并切换当前工作目录 |
| 目录 | 20 `SYS_print_cwd` | 用临时内核页反推并打印当前工作目录绝对路径 |
| 目录 | 21 `SYS_link` | 为符合条件的非目录 inode 建立硬链接并维护 nlink |
| 目录 | 22 `SYS_unlink` | 删除目录项、检查非空目录并释放目标/父目录链接数 |

### 4.4 进程管理与调度

相关源码：[`src/kernel/proc/proc.c`](src/kernel/proc/proc.c)、[`src/kernel/proc/type.h`](src/kernel/proc/type.h)、[`src/kernel/proc/swtch.S`](src/kernel/proc/swtch.S)、[`src/kernel/proc/exec.c`](src/kernel/proc/exec.c)。

**三种现场与 PCB**

- `context_t` 只保存 `ra/sp/s0`–`s11` 等被调用者保存寄存器，由 `swtch` 在内核执行流（调度器和进程）之间切换，不负责特权级切换或页表切换。
- `trapframe_t` 保存全部用户通用寄存器、用户 PC 以及进入内核所需的 `satp`、内核栈顶、Trap 入口和 hartid，位于每进程私有的一页中，由 `proc_pgtbl_init` 映射在固定高地址 `TRAPFRAME`。
- `proc_t` 保存 `pid`、名称、状态、父进程、退出码、`sleep_space`、`pgtbl`、`heap_top/heap_base`、`ustack_npage`、`mmap`、`tf`、`kstack`、`ctx`、`cwd` 与 `open_file[N_OPEN_FILE_PER_PROC]`。`lk` 保护状态和父子字段，其他锁按 `wait_lk → 进程锁` 的顺序获取。
- 进程池为静态 `proc_list[N_PROC]`（`N_PROC = 32`），`proc_init` 初始化所有 PCB 槽位、自旋锁、PID 计数器和每 CPU 调度游标；`proc_alloc` 扫描并锁定一个 `UNUSED` 槽位，分配 PID、trapframe 与内核栈地址，返回时仍持锁；`proc_make_first` 创建 PID 1 的 `proczero`，复制 `initcode` 到 `USER_BASE` 并建立初始栈和 trapframe。

**调度与时钟抢占**

- `proc_scheduler` 是每个 CPU 常驻的内核循环。循环开启中断后，从本 CPU 的 `sched_next[cpuid]` 开始扫描 `proc_list`，找到 `RUNNABLE` 后将其改为 `RUNNING`、设置 `mycpu()->proc`、更新下一个扫描起点，并在持有该进程锁的情况下 `swtch` 进入进程。进程切回时调度器清空 `mycpu()->proc` 并释放进程锁。
- `proc_yield` 在持锁时将当前 `RUNNING` 进程改为 `RUNNABLE` 并调用 `proc_sched` 切出；时钟中断在每个 tick 调用 `proc_yield`，因此用户态和内核态都可能被抢占，并在返回点恢复执行。
- `proc_sched` 要求当前进程锁已持有、状态不是 `RUNNING`、`noff == 1` 且中断关闭；切出前保存当前 CPU 的 `origin`，`swtch` 返回后重新调用 `mycpu()` 写回，避免进程被调度到另一 CPU 后恢复错误的中断状态来源。
- 内核栈按 PCB 槽位映射：`KSTACK(procid) = TRAPFRAME - ((procid) + 1) * 2 * PGSIZE`，每个进程有独立内核栈，调度切换不会覆盖其他进程的内核局部变量与调用链。

```mermaid
stateDiagram-v2
    [*] --> UNUSED
    UNUSED --> RUNNABLE: proc_make_first / proc_fork 初始化完成
    RUNNABLE --> RUNNING: proc_scheduler 选中
    RUNNING --> RUNNABLE: proc_yield / 时钟抢占
    RUNNING --> SLEEPING: proc_sleep
    SLEEPING --> RUNNABLE: proc_wakeup / proc_try_wakeup
    RUNNING --> ZOMBIE: proc_exit
    ZOMBIE --> UNUSED: proc_wait 后 proc_free
```

**进程生命周期**

- `proc_fork` 先获取 `wait_lk`，再调用 `proc_alloc` 取得子进程锁；初始化子进程独立页表并复制父进程 `[USER_BASE, heap_top)`、用户栈与 mmap 页面，深拷贝 `mmap_region` 链表，复制 trapframe 并将子进程 `a0` 设为 0；父进程的 `cwd` 通过 `inode_dup` 继承，`open_file` 中非空槽位通过 `file_dup` 继承共享偏移量。资源全部就绪后设置 `RUNNABLE`，保存 PID，先释放子进程锁再释放 `wait_lk`，因此其他 CPU 不会看到半初始化子进程。
- `proc_exit` 将当前进程状态改为 `ZOMBIE`，保存退出码，把自己的子进程（包括已是 ZOMBIE 的子进程）过继给 `proczero` 并尝试唤醒父进程，随后调用 `proc_sched` 切出；`proczero` 不允许退出。退出进程的文件和 cwd 引用保留在 PCB 中，直到父进程 `wait` 回收。
- `proc_wait` 在 `wait_lk` 下扫描子进程：无子进程返回 `-1`；找到 ZOMBIE 子进程后，在持有其锁时把 fd/cwd 移出并清空 PCB 字段，调用 `proc_free` 销毁页表与 mmap 节点并释放子锁；随后释放 `wait_lk`，在锁外把退出码写回用户地址（`user_addr == 0` 时跳过），逐个 `file_close` 并把 `cwd` `inode_put`，最后返回子进程 PID；若无 ZOMBIE 则通过 `proc_sleep(p, &wait_lk)` 阻塞并重新扫描。
- `proc_sleep(sleep_space, lock)` 要求调用者持有条件锁 `lock`。它在仍持有 `lock` 时获取当前进程锁，登记 `sleep_space` 和 `SLEEPING`，释放条件锁后仅持进程锁切出；恢复后清理 `sleep_space`、释放进程锁并重新获取条件锁，由调用者循环检查条件。`proc_wakeup(sleep_space)` 遍历所有 PCB，把等待同一地址的睡眠进程改为 `RUNNABLE`；`proc_try_wakeup(parent)` 在持有父进程锁时用于退出/等待路径。
- `sleeplock_t` 以内部自旋锁保护 `locked/pid`，竞争失败时调用 `proc_sleep(lk, &lk->lock)` 睡眠，成功时记录持有者 PID，释放后调用 `proc_wakeup(lk)`。它不能递归持有，用于保护可能跨越睡眠/磁盘 I/O 的资源。

### 4.5 并发控制与同步机制

相关源码：[`src/kernel/lock/spinlock.c`](src/kernel/lock/spinlock.c)、[`src/kernel/lock/sleeplock.c`](src/kernel/lock/sleeplock.c)、[`src/kernel/lib/cpu.c`](src/kernel/lib/cpu.c)、[`src/kernel/proc/proc.c`](src/kernel/proc/proc.c)、[`src/kernel/fs/buf.c`](src/kernel/fs/buf.c)、[`src/kernel/fs/inode.c`](src/kernel/fs/inode.c)、[`src/kernel/fs/fs.c`](src/kernel/fs/fs.c)。

**同步机制与使用场景**

| 机制 | 实现要点 | 主要用途与边界 |
| --- | --- | --- |
| 自旋锁 | `push_off/pop_off` 嵌套关中断、原子 test-and-set、acquire/release 屏障、`cpuid` 记录持有者、递归获取 panic | 保护物理页链表、内核/用户页表短操作、PCB 状态、全局 file/inode 表、Buffer Cache 链表、控制台缓冲等短临界区；不得持锁睡眠或等待磁盘/睡眠锁 |
| 关中断嵌套 | `cpu->noff` 记录深度，`cpu->origin` 记录最外层原状态，`pop_off` 仅在深度归零时恢复 | 防止本核在持锁期间被中断抢占；`proc_sched` 跨 `swtch` 保存/恢复 `origin`，`myproc` 用 `push_off/pop_off` 保护读取 |
| 睡眠锁 | 内部自旋锁保护状态与 PID，竞争时 `proc_sleep(lk, &lk->lock)`，释放后 `proc_wakeup(lk)` | 保护 inode 元数据/读写、Buffer Cache 每块数据与磁盘 I/O 等可能长时间持有的对象；持有者是进程，不能递归 |
| 条件等待 | `proc_sleep(space, lock)` 在释放条件锁前登记等待对象与状态，返回前重新获取条件锁，调用者循环检查条件 | 定时等待、`wait` 等待子进程、睡眠锁；条件锁与等待对象匹配，避免检查条件与入睡之间的丢失唤醒 |
| 锁顺序与锁外释放 | `wait_lk → 子进程锁`；inode 路径 `slk → lk_inode_cache`；`lk_file_table` 只保护短引用操作；`proc_wait` 在锁外执行 `file_close`/`inode_put`/`uvm_copyout` | 避免自旋锁跨睡眠、ABBA 锁环和 PCB 复用后的悬空访问；设备读先在 inode 锁内快照 `major`，解锁后再调用可能阻塞的 `device_read_data` |
| 中断/设备等待 | `virtio_disk_rw` 持 `disk.vdisk_lock` 提交请求后，在 `b->disk` 为真时 `proc_sleep(b, &disk.vdisk_lock)`；中断处理唤醒 | 避免自旋锁跨磁盘 I/O；`b->disk` 只表示请求未完成，不是文件系统 dirty 标志 |

**已知并发问题的处理**

- 同一进程重复获取已持有的 buffer 睡眠锁会造成自死锁：`buffer_get` 在活跃链表命中、增加 `ref` 和移动 LRU 之前检查 `sleeplock_holding(&node->buf.slk)`，若当前进程已持有则释放 `lk_buf_cache` 并返回 `NULL`；其他进程仍按正常引用增加与睡眠等待处理。
- inode 删除期间槽位被复用的问题通过 `inode_busy[]` 与等待删除线程释放 `slk` 解决；等待者在释放 `lk_inode_cache` 后获取/释放目标 `slk` 并重新扫描，清除 busy 的操作安排在释放 `slk` 之前，避免唤醒者观察到旧状态。
- `buffer_get` 在全部 buffer 活跃时不再断言卡死，而是释放全局锁并返回 `NULL`；`buffer_is_held` 检查指针是否属于 `buf_cache`、当前进程是否持有睡眠锁以及引用/块号是否有效。该函数是 Lab7 阶段的内部/测试辅助，最终 22 项 ABI 不包含块或 buffer 测试系统调用，最终源码中保留定义但无调用者。

**限制**

当前采用忙等式自旋锁和粗粒度全局锁，未实现锁依赖图检测、优先级继承或可扩展的多核缓存设计；`NCPU` 与 `N_PROC` 均为编译期常量（2 与 32）。所有断言/panic 路径用于暴露不变量破坏，不提供从任意内核错误中恢复的能力。

### 4.6 文件系统

相关源码：[`src/kernel/fs/`](src/kernel/fs/)、[`src/mkfs/`](src/mkfs/)。最终磁盘布局与结构以 `src/kernel/fs/type.h` 和 `src/mkfs/mkfs.h` 为准。

**磁盘布局**

| 区域 | 起始块 | 结束块 | 块数量 | 作用 |
| --- | ---: | ---: | ---: | --- |
| Superblock | 0 | 0 | 1 | `FS_MAGIC = 0x12341234`、块大小、各区起始与数量 |
| Inode bitmap | 1 | 2 | 2 | 65536 个 inode 的分配位图 |
| Inode region | 3 | 1026 | 1,024 | 65536 个 64 字节 `inode_disk_t`，每块 64 个 |
| Data bitmap | 1027 | 1066 | 40 | 1,310,720 个数据/索引块的分配位图 |
| Data region | 1067 | 1,311,786 | 1,310,720 | 普通数据块与各级索引块共用的数据区 |
| 总计 | 0 | 1,311,786 | 1,311,787 | `1,311,787 × 4,096 = 5,373,079,552` 字节 |

- 块大小为 4,096 字节，与物理页大小一致。超级块读入全局 `sb` 后，`sb_print()` 输出各区域范围；`fs_init()` 还会校验 `FS_MAGIC`。
- `inode_disk_t` 大小为 64 字节，含 `type/major/minor/nlink/size/index[13]`；`index[0..9]` 为直接块，`index[10..11]` 为一级间接索引块，`index[12]` 为二级顶部索引块。一个索引块可容纳 1,024 个 `uint32`，一级索引覆盖 2,048 个数据块，二级索引理论覆盖 1,048,576 个数据块；由于 `size` 为 `uint32`，实际文件大小受 `INODE_MAX_SIZE = 0xFFFFFFFF` 限制。
- 目录项 `dentry_t` 为 64 字节（`name[60]` + `inode_num`），每个目录只使用一个数据块 `index[0]`，最多 64 个目录项，文件名最多 59 字节。`ip->disk_info.size` 对目录表示已占用范围，删除中间槽位会留下空槽，只有尾部连续空槽会收缩 `size`。
- 数据 bitmap 同时管理普通数据块和间接索引块。最终 `src/mkfs/mkfs.c` 创建根目录 `.`/`..`，并按命令行参数把所有用户程序 ELF 作为根目录文件写入；Lab8 历史阶段的教师 `mkfs` 布局还预置了 `ABCD.txt`/`abcd.txt` 测试文件（见 [Lab8 报告](docs/lab-8.md) 与历史日志），本组保留了相应历史记录。`mkfs` 的 `inode_append` 为简化只支持直接块，适合初始小文件，运行时的完整索引扩展由内核 `inode.c` 实现。

**Buffer Cache 与 LRU**

- [`src/kernel/fs/buf.c`](src/kernel/fs/buf.c) 使用静态 `buf_cache[N_BUFFER]`、两个带头节点的双向循环链表 `buf_head_active`/`buf_head_inactive`、全局自旋锁 `lk_buf_cache` 和 `buf_valid[]`。`N_BUFFER = 32 * 512 = 16384`，数据页容量理论上限为 64 MiB，另有节点元数据开销；正式源码保留 `N_BUFFER_TEST = 8` 宏及 `buffer_print_info` 中的 `N_BUFFER == N_BUFFER_TEST` 断言，Lab7 测试时仅在临时副本将 `N_BUFFER` 设为该值，正式默认配置仍为 16384。
- 每个 buffer 有 `block_num`、`ref`、`slk`、`data`、`disk` 字段。`lk_buf_cache` 只保护链表、块号和引用计数短临界区；`slk` 保护数据内容与磁盘 I/O，等待它或磁盘时可以睡眠。
- `buffer_get` 查找顺序遵循课程指定规则：active 链命中 `ref++` 并移到 active `head->next`；inactive 链命中将引用从 0 置为 1 并移到 active `head->next`；未命中取 inactive 尾部 `head->prev`，更新块号、`ref=1`、移入 active 尾部 `head->prev`，分配/复用数据页后从磁盘读入并置 `buf_valid`。获取引用后才释放全局锁并获取睡眠锁，避免等待期间节点被复用。
- `buffer_put` 先释放睡眠锁，再在全局锁内 `ref--`；归零时移到 inactive `head->next`。`buffer_freemem` 从 inactive 尾部向前回收满足 `ref == 0 && data != NULL` 的节点并归还物理页，重置块号与有效位。`buffer_is_held` 验证指针、睡眠锁归属、引用与块号；`buffer_get` 失败时释放全局锁返回 `NULL` 而非破坏已有活跃链表。

**Bitmap 资源管理**

- [`src/kernel/fs/bitmap.c`](src/kernel/fs/bitmap.c) 将全局数据块/inode 编号换算到 bitmap 块内偏移：`index / BIT_PER_BLOCK` 定位位图块，`index % BIT_PER_BLOCK` 定位块内 bit；`BIT_PER_BLOCK = 4096 * 8 = 32768`。最后一个 bitmap 块可能不满，扫描按 `valid_count = MIN(BIT_PER_BLOCK, total - offset)` 限制有效位。
- 内部搜索返回 `BITMAP_FOUND/BITMAP_FULL/BITMAP_ERROR` 三态：只有当前块确实已满才继续下一块；`buffer_get` 失败属于错误，立即向上返回 `(uint32)-1`。`bitmap_clear` 仅在 bit 原为 1 时清除并写回，重复释放、索引越界或 buffer 失败返回 `false`；`bitmap_try_free_*`、`bitmap_try_print` 供内核 inode/dentry 路径做断言/错误处理及 Lab7 阶段测试系统调用传播失败，旧 `void bitmap_free_*` 接口保留兼容包装；最终 22 项 ABI 不包含这些块/bitmap 测试系统调用。

**inode 生命周期与数据读写**

- `inode_cache[N_INODE]`（`N_INODE = 64`）保存内存 inode：`disk_info`、`valid_info`、`inode_num`、`ref` 和 `slk`。`lk_inode_cache` 保护槽位扫描、`ref` 和 `inode_busy[]`；`slk` 串行化 `disk_info` 延迟加载、写回、数据读写与删除。
- `inode_get` 命中活跃缓存时增加 `ref`；未命中时选择空闲槽位（`inode_num = 目标号, ref=1, valid_info=false`），若同编号槽位正在创建/删除则释放全局锁后等待其 `slk` 并重试。`inode_lock` 首次发现 `valid_info == false` 时调用 `inode_rw(ip,false)` 从 inode region 读取 64 字节记录并置有效位；`inode_rw(ip,true)` 把 `disk_info` 写回对应 inode region 块。`inode_create` 先在 inode bitmap 申请编号，再初始化内存槽位并写回磁盘；`inode_dup` 只增加内存引用；`inode_put` 在最后一个引用释放时检查 `valid_info && nlink == 0`，满足则 `inode_delete` 递归释放索引块/数据块并清 inode bitmap，否则仅使缓存有效位失效。
- `locate_existing_block` 只读查已有映射，未映射返回 0，保证读路径不分配磁盘块；`locate_or_add_block` 为写路径按需分配直接块、一级索引块或二级顶部/子索引块，失败时通过 `inode_free_new_block` 回滚尚未挂入索引树的 bitmap 位（新块的 buffer 已在 `inode_alloc_zero_block` 中归还）。索引块本身也是从 data bitmap 申请的磁盘块；删除时 `__free_data_blocks` 按后序递归先释放子数据块和低层索引块，再释放索引块本身。
- `inode_read_data` 截断到 `size - offset`，逐块读取并在用户目标时经 `uvm_copyout` 复制；只使用已有映射，缺块触发断言。`inode_write_data` 拒绝 `offset > size` 的空洞写入和 `offset + len` 溢出；扩展新块时先清零整块，再经 `uvm_copyin` 或 `memmove` 写入，调用 `buffer_write` 写回，并在 `size` 增长时 `inode_rw(ip,true)` 写回元数据。`file_read`/`file_write` 在 inode 睡眠锁内按实际传输字节推进 `file->offset`。

**目录项与路径**

- `dentry_search`/`dentry_search_2` 要求持有目录睡眠锁，按 `name[0] == '\0'` 识别空槽（不能以 `inode_num == 0` 判断，因为根 inode 编号就是 0），在单块目录内线性查找名称或 inode 编号。`dentry_create` 校验名称长度、斜杠、重名与 inode 编号范围，优先复用最靠前的空槽并只在 `size` 增长时写回目录 inode；空目录首次插入时申请并清零目录数据块，失败时回滚 bitmap。`dentry_delete` 清空匹配槽位并只收缩尾部连续空槽的 `size`，返回原 inode 编号。
- `__path_to_inode` 统一实现绝对/相对路径：`path[0] == '/'` 从 `ROOT_INODE` 开始，否则从当前进程 `cwd` 的引用开始；每轮跳过连续 `/`，在调用教师提供的 `get_element` 前检查原始分量长度是否达到 60，防止截断后误匹配已有 59 字节文件名；逐层锁定一个目录、检查类型、查找目录项、释放当前引用并转移下一引用，不持有两把目录睡眠锁。`find_parent_inode` 模式在末级返回父目录和名称；普通模式返回最终 inode 且不保持锁。`inode_to_path` 从目标目录沿 `..` 反向回溯并利用 `dentry_search_2` 找到子名称，尾部向前填充字符串并返回起始偏移，带步数和长度上限。
- `path_create_inode` 要求父目录已存在且 `nlink > 0`，创建子目录时写入 `.`/`..`，失败时删除已写入项并释放子 inode；创建目录成功后递增父目录 `nlink` 并写回（检查 `0x7fff` 上限）。`path_link` 禁止目录硬链接，先锁源 inode 预增 `nlink` 并写回，再插入父目录项；插入失败则将 `nlink` 回滚。`path_unlink` 拒绝根、`.`、`..` 和非空目录，删除目录项成功后递减目标 `nlink`；若目标为目录还递减父目录 `nlink`，失败不修改计数。目录约定为：新目录初始 `nlink=1`；每增加/删除一个直接子目录，父目录 `nlink` 加一/减一；普通文件、设备、硬链接不改变父目录 `nlink`。`device_init` 首次创建 `/dev` 使根目录 `nlink` 为 2。

**文件对象、描述符与资源生命周期**

- `file_table[N_FILE]`（`N_FILE = 128`）是全局运行时文件对象池，`file_t` 保存 `inode_t *ip`、`readable`、`writbale`（沿用课程字段拼写）、`offset` 与 `ref`；`proc_t.open_file[N_OPEN_FILE_PER_PROC]`（每进程 10 项，0/1/2 初始为标准流）把 fd 映射到 file。`lk_file_table` 只保护 file 槽分配和引用计数短临界区。
- `file_open` 先校验路径非空和打开模式（只允许 `CREATE|READ|WRITE` 且至少读写之一），**先** `file_alloc()` 预留全局槽位，再解析路径/按需 `path_create_inode`，锁 inode 检查类型与权限：目录拒绝写打开，设备调用 `device_open_check`，普通数据文件允许读写；失败统一 `inode_put` 与 `file_close`。先预留 file 槽可避免全局表耗尽时在失败路径留下新建文件。
- `file_read`/`file_write` 按类型分派：普通文件在 inode 锁内调用 `inode_read_data/write_data` 并按实际字节更新 `file->offset`；目录在 inode 锁内调用 `dentry_transmit_from(ip, file->offset, ...)` 逻辑枚举并更新 offset，禁止写入；设备先在锁内快照 `major` 后立即解锁，再调用 `device_read_data/write_data`，不修改文件 offset。`file_lseek` 支持 SET/ADD/SUB，对普通文件按 `disk_info.size` 夹取，对目录按 `dentry_logical_size` 夹取并向下对齐到目录项大小；`file_get_stat` 在 inode 锁内取 `type/nlink/size/inode_num/offset` 快照，解锁后复制到用户。
- 独立 `open` 得到不同的 `file_t`，即使指向同一 inode 也有各自 offset；`dup` 和 `fork` 共享同一个 `file_t`，因此共享 offset 且 `file->ref` 增加。`file_close` 递减引用，归零时清空槽位并 `inode_put`；`sys_dup` 在 `alloc_fd` 失败时 `file_close(new_file)` 抵消临时引用；`sys_open` 用 `find_free_fd` 预检查进程 fd 表，满表时不进入 `file_open`，同时保留二次分配失败回滚。`unlink` 只移除目录项并减少 `nlink`；已经被打开的文件可在 `nlink=0` 后继续存活，直到最后一个 file 引用释放触发 `inode_put` 删除。

```mermaid
flowchart LR
    P["proc_t<br/>open_file 0..9"] -->|"fd"| F["file_t<br/>file_table 128 槽<br/>readable / writbale / offset / ref"]
    F -->|"ip"| I["inode_t<br/>inode_cache 64 槽<br/>disk_info / valid_info / ref / slk"]
    I -->|"index 0..9"| DB["数据块"]
    I -->|"index 10..11"| L1["一级间接索引块"]
    L1 --> DB
    I -->|"index 12"| L2["二级顶部索引块"]
    L2 --> L2C["二级子索引块"]
    L2C --> DB
    I -->|"inode_rw 读写"| ID["磁盘 inode_disk_t<br/>inode region"]
    D["目录数据块<br/>dentry_t name + inode_num"] -->|"解析 inode 编号"| I
    DB --> BC["Buffer Cache<br/>buf.c active/inactive LRU"]
    L1 --> BC
    L2 --> BC
    L2C --> BC
    D --> BC
    ID --> BC
    BC -->|"VirtIO 块请求"| DISK["virtio.c → disk.img"]
```

### 4.7 设备管理与输入输出

相关源码：[`src/kernel/fs/device.c`](src/kernel/fs/device.c)、[`src/kernel/lib/console.c`](src/kernel/lib/console.c)、[`src/kernel/lib/uart.c`](src/kernel/lib/uart.c)、[`src/kernel/trap/plic.c`](src/kernel/trap/plic.c)、[`src/kernel/fs/virtio.c`](src/kernel/fs/virtio.c)。

**设备文件组织**

- 全局 `device_table[N_DEVICE]`（`N_DEVICE = 16`）按主设备号注册设备名和调用回调；`INODE_TYPE_DIVICE`（项目沿用该拼写）表示设备 inode，`major` 表示设备号，次设备号统一为 `INODE_MINOR_DEFAULT = 1`。
- `device_init()` 注册 `stdin`（major 2，读）、`stdout`（3，写）、`stderr`（4，写）、`zero`（5，读）、`null`（6，读写）、`gpt0`（7，写），并确保 `/dev` 目录和这六个设备节点存在；已存在的目录/节点会校验类型与主设备号，重复初始化不会重复创建。设备节点创建使用 `path_create_inode`，因此它们会进入文件系统路径与目录枚举。
- `device_open_check(major, open_mode)` 检查 major 在有效范围、设备已注册、模式不含未知位且至少包含 `READ` 或 `WRITE`，并确认请求方向对应回调非空；`file_open` 在 inode 类型为设备时调用它，拒绝 `OPEN_CREATE`-only、空模式或对无写回调设备写打开。设备读写回调接受 `(len, addr, is_user)` 参数，使用 `uvm_copyin/out` 或内核缓冲完成数据拷贝。
- `stderr` 写入在输出数据前固定打印 `ERROR: `；`zero` 每次读调用申请一页清零的内核页并在循环中重复复制给调用者（读取任意长度均返回零），调用结束释放该页；`null` 写返回长度、读返回 0；`gpt0` 对固定字符串（如 `Hello`、`Guess who I am`、`How many free memory left`、`Good job`）给出预设回答，其中 `How many free memory left` 调用 `pmem_stat` 读取两区空闲页数。`gpt0` 是课程设计的固定问答设备，不是 GPT 或任何模型推理服务。

**控制台、UART 与 PLIC**

- `uart_init` 配置 16550A 波特率、8 位无校验和 FIFO，并开启收发中断；`uart_intr` 通过 IIR 区分接收数据/FIFO 超时与 THR empty，使用 `print_lk` 串行化回显。回显交给 `cons_edit` 写入 128 字节行缓冲并维护 `read_idx/writ_idx/edit_idx`；Ctrl-U、Backspace/Ctrl-H/`0x7f`、`\r → \n` 均有处理，换行或缓冲满时更新可读边界并 `proc_wakeup(&cons.read_idx)`。
- `cons_read` 在环形缓冲为空时调用 `proc_sleep(&cons.read_idx, &cons.lk)`，睡眠前交出自旋锁、醒来后重新获取；读到换行或达到 `len` 返回。`cons_write` 每次复制最多 64 字节到内核临时缓冲再逐字符写入，避免大缓冲区占用 4 KiB 内核栈。
- PLIC 通过 `plic_init` 设置 UART/VirtIO 优先级、`plic_inithart` 使能每 hart 对应中断；`external_interrupt_handler` 统一 `claim/dispatch/complete`，不会把 UART 中断误发到磁盘驱动。

**VirtIO 块设备**

- `virtio_disk_init` 检查 VirtIO MMIO v1 设备标识与 magic/vendor，协商关闭只读、SCSI、多队列、间接描述符等特性，设置队列长度 `VIRTIO_NUM = 8`，使用 4 KiB 对齐、8 KiB 连续空间的 `desc`/`avail`/`used` 环（`desc`/`avail` 在第 1 页，`used` 在下一页）。`kvm_init` 将 `VIRTIO_BASE = 0x10001000` 映射到内核页表。
- `virtio_disk_rw(buffer_t *b, bool write)` 在 `disk.vdisk_lock` 下分配三个描述符（请求头、数据页、状态字节），把请求头所在内核栈页通过 `vm_getpte(NULL, ...)` 翻译成物理地址，更新 avail ring 并写 `VIRTIO_MMIO_QUEUE_NOTIFY`，然后在 `b->disk == true` 时 `proc_sleep(b, &disk.vdisk_lock)`。磁盘中断 `virtio_disk_intr` 扫描 used ring、检查状态、清除 `b->disk` 并 `proc_wakeup(b)`，等待者醒来后释放描述符链和锁。
- `fs_init` 必须通过 `buffer_get` 读取超级块，可能触发磁盘 I/O 睡眠，因此放在首进程首次被调度时的 `proc_return` 中、释放进程锁之后执行，且仅在 `pid == 1` 时调用一次；`main` 早期初始化阶段不进行磁盘读写。VirtIO 驱动的寄存器/描述符框架来自教师提供的驱动基础，本组完成内核页表映射、PLIC/陷阱接线、可睡眠上下文与设备文件层整合。
- 限制：只实现 QEMU `virt` 上 VirtIO MMIO v1 块设备，队列长度固定 8 且一次请求占用 3 个描述符；没有热插拔、DMA 多磁盘或异步批量 I/O 接口。

### 4.8 ELF 装载与系统整合

相关源码：[`src/kernel/proc/exec.c`](src/kernel/proc/exec.c)、[`src/kernel/syscall/sysfunc.c`](src/kernel/syscall/sysfunc.c)、[`src/user/initcode.c`](src/user/initcode.c)、[`src/mkfs/mkfs.c`](src/mkfs/mkfs.c)、[`src/loader/`](src/loader/)。

**镜像与用户程序加载链路**

1. `Makefile` 编译用户库和 `test_*.c` 为 `target/user/*.elf`，再以 `gcc -Werror -Wall` 构建 `target/mkfs/mkfs`，把输出镜像路径和所有用户 ELF 传给 `mkfs` 生成 `target/mkfs/disk.img`。
2. `initcode.c` 单独用 `ld -N -e main -Ttext 0` 链接、`objcopy -S -O binary` 提取裸二进制，再由 `xxd -i` 生成 `src/user/initcode.h`；内核 `proc.c` 包含该头文件，将 `initcode` 镜像复制到首进程用户代码页 `USER_BASE = 0x1000`。`src/loader/user.ld` 同样把用户程序入口设为 `main`、代码起始虚拟地址设为 `0x1000`。
3. `mkfs` 在主机侧初始化超级块与位图、根目录 `.`/`..`，并按命令行参数把各用户程序 ELF 写入根目录和文件内容；简化版 `mkfs` 只支持直接块，因此初始用户程序大小需适配其 10 块（40 KiB）限制。实际测试中对超过限制的临时测试 ELF 仅在临时副本 strip 调试段后重建镜像，正式源码和构建参数未改变。
4. 默认 `src/user/initcode.c` 的 `path = "./test_1"`、`argv = {"test_1","111","222","333",0}`。`initcode` 先 `fork`：子进程打印启动信息并调用 `sys_exec(path, argv)`；父进程调用 `sys_wait(&exit_state)`，根据子进程退出码打印 `======== test sucess ========` 或 `test fail`，之后进入 `while(1)`。其他测试程序通过临时修改 `path/argv` 并清理重建来切换，`make run` 不会自动依次运行四个测试。

**`sys_exec` 与 `proc_exec` 的提交式替换**

- `sys_exec` 在旧页表仍有效时复制用户路径与 argv：`copy_user_string` 逐个检查用户字节可读并在容量内遇到 `\0`，路径复制到内核栈上的 `path[STR_MAXLEN + 1]`（128 字节）；最多读取 `ELF_MAXARGS = 32` 个参数字符串（每个槽位 `ELF_MAXARG_LEN = PGSIZE / 32 = 128` 字节，集中放在一页内核 `argbuf` 中，`kargv` 指针数组在内核栈），读取第 33 个指针确认其为 `NULL`；所有失败和 `proc_exec` 返回路径都会释放 `argbuf`，避免 4 KiB 内核栈放置大数组。
- `proc_exec` 保留当前进程身份（同一 PCB 与 PID），只替换其程序映像和用户地址空间；它先在独立的新 trapframe/新页表上工作，不修改旧进程资源：
  1. 分配 `new_tf` 并 `proc_pgtbl_init` 建立新页表（映射新 trapframe 与共享 trampoline）；
  2. `path_to_inode` 取得 ELF 普通文件 inode，锁 inode 检查文件类型、`ELF_MAGIC`、`ph_ent_size == sizeof(program_header_t)`、程序头数量非零、程序头表范围不超过文件大小；
  3. `prepare_heap` 遍历 `PT_LOAD` program header，检查 `mem_size >= file_size`、虚拟地址范围不溢出且页对齐，按 `flags` 调用 `uvm_heap_grow(..., perm)` 获取带有 R/W/X 权限的映射（R/W/X 权限由 program header flags 决定，不会无条件将入口页设为可执行），再由 `load_segment` 从 inode 读取段内容（不足页部分依赖 `pmem_alloc` 清零）；
  4. 检查入口地址位于 `[USER_BASE, new_heap_top)` 且小于 `VA_MAX`，并通过 `vm_getpte` 确认入口 PTE 有效、是叶子、具有 `PTE_U` 和 `PTE_X`；
  5. `prepare_stack` 在 `[TRAPFRAME - PGSIZE, TRAPFRAME)` 映射一页用户栈，按 16 字节对齐从栈顶向下复制参数字符串和 `argv` 指针数组，设置 `argc`/`sp`；参数过多或超过一页时返回失败；
  6. 全部资源就绪后才执行唯一提交点：替换 `p->pgtbl`、`p->tf`、`heap_top`、`heap_base`、`ustack_npage = 1`、`mmap = NULL`，并以路径 basename 设置进程名；随后销毁旧页表、释放旧 mmap 节点，不再访问旧用户地址。
  7. 新页表建立后，提交前可恢复的失败路径统一进入 `fail_pgtbl`，通过 `uvm_destroy_pgtbl(new_pgtbl)` 释放新页表及其拥有的 `new_tf` 等资源，保留原有进程地址空间，系统调用返回 `(uint64)-1`。参数预检查失败时直接返回错误；底层仍采用 panic/assert 的不可恢复异常不属于该回滚机制的覆盖范围。
- `syscall()` 在 `sys_exec` 返回后重新取得 `myproc()->tf`，把返回值 `argc` 写入新 trapframe 的 `a0`；`test_1` 因此看到 `a0 = 4` 和正确的 `argv`。教师提供的 `load_segment`/`prepare_heap`/`prepare_stack` 保持原有实现，本组的 `proc_exec` 在其外围完成 ELF 范围、入口与页表权限检查，并在可恢复路径上统一回收新页表。

**文件系统与首进程初始化**

`proc_return()` 是首进程首次被调度时的内核入口：释放调度器持有的进程锁后，若 `pid == 1` 则调用 `fs_init()` 初始化 Buffer Cache、读取超级块、初始化 inode/file 表并执行 `device_init()`；随后 `proc_init_first_files` 获取根 inode 作为 `cwd`，依次以 `READ`/`WRITE` 打开 `/dev/stdin`、`/dev/stdout`、`/dev/stderr` 填入 fd 0/1/2，失败时清理已打开资源并 panic。`fs_init` 内部顺序为 `buffer_init → 读取/校验 superblock → inode_init → file_init → device_init`；设备节点初始化在第一进程进入用户态前完成，使 `test_3`/`test_4` 可以直接解析 `/dev` 与 `dev` 相对路径。

## 5. 从一次用户程序运行理解整个内核

下面以 Lab9 的 `test_1` 为例，把启动、进程、内存、文件系统、设备和系统调用串起来。`test_1` 是默认 `initcode.c` 启动的程序，实际测试记录见 [`docs/lab-9-test-logs/test-1.log`](docs/lab-9-test-logs/test-1.log)。

```mermaid
sequenceDiagram
    participant Q as QEMU virt
    participant B as Boot
    participant P as Scheduler
    participant U as initcode
    participant K as Kernel
    participant E as ExecLoader
    participant V as Console
    Q->>B: 复位到 0x80000000，两核在 M-mode 进入 _entry
    B->>B: entry.S 设置每核栈；start.c 委托 trap、配置时钟并 mret 到 main
    B->>P: CPU0 初始化内存/页表/mmap/VirtIO/进程/Trap；CPU1 等待后开启 MMU 与 Trap
    P->>U: 调度 proczero；proc_return 执行 fs_init 与标准流初始化，返回 U-mode 0x1000
    U->>K: sys_fork；父进程 wait，子进程打印 run ./test_1 ...
    U->>K: sys_exec("./test_1", argv)
    K->>E: 复制 path/argv；新页表装载 ELF、校验入口并建立用户栈
    E-->>K: 唯一提交点替换进程，返回 argc=4
    K-->>U: test_1 在 U-mode 运行，打印 4 个参数
    U->>K: stdout(tmp, len) → sys_write(STDOUT, len, addr)
    U->>K: stdin(input, sizeof(input)) → sys_read(STDIN, len, input)
    K->>V: file_read 设备分发到 cons_read，缓冲区为空时睡眠
    Q->>K: UART 中断 → PLIC → uart_intr → cons_edit → proc_wakeup
    V-->>U: 读回 ECNU9，输出 OUTPUT: ECNU9 与 ERROR: ECNU9
    U->>K: sys_exit(0) → ZOMBIE
    K->>P: 父进程 wait 回收：proc_free，锁外释放 fd/cwd 引用
    P-->>Q: initcode 打印 ======== test sucess ========
```

逐步说明：

1. **机器启动与双核初始化。** QEMU 从 `0x80000000` 送入两个 hart，两者在 M-mode 执行 `_entry`，各自使用 `CPU_stack` 的独立 4 KiB 初始栈。`start()` 完成 Trap 委托、`MPP/MPIE` 设置和每核 CLINT 时钟初始化后 `mret` 到 S-mode `main()`。CPU0 建好物理内存管理器、内核页表、mmap 节点池、VirtIO 设备、进程池和 Trap 后发布 `started=1`；CPU1 开启自己的 MMU/Trap 后进入调度器。此时 `/dev` 尚未创建，磁盘内容仍由 `mkfs` 提供。
2. **创建首进程并初始化文件系统。** `proc_make_first()` 申请 PID 1 的 `proczero`，建立用户页表、映射 `TRAPFRAME`/`TRAMPOLINE`、复制 `initcode` 镜像到 `USER_BASE` 并发布 `RUNNABLE`。调度器选中它后通过 `swtch` 进入 `proc_return()`；`proc_return()` 释放进程锁，发现 `pid == 1`，调用 `fs_init()`：Buffer Cache 从 VirtIO 读取 block 0 的超级块，校验 `FS_MAGIC`，初始化 inode 缓存、file 表并执行 `device_init()` 创建 `/dev` 和六个设备节点。随后 `proc_init_first_files()` 打开 `/dev/stdin`、`/dev/stdout`、`/dev/stderr` 得到 fd 0/1/2，设置根目录为 `cwd`，再经 `trap_user_return` 进入 `initcode`。
3. **`initcode` 创建子进程。** `initcode` 在 U-mode 调用 `sys_fork`，父进程进入 `proc_wait` 等待；子进程得到父进程地址空间的独立页表副本，并通过 `inode_dup`/`file_dup` 继承根 `cwd` 与标准文件引用。子进程打印 `run ./test_1 test_1 111 222 333` 和测试开始标记，调用 `sys_exec("./test_1", argv)`。
4. **ELF 装载与提交。** `sys_exec` 从子进程旧页表把路径复制到内核栈上的 `path[STR_MAXLEN + 1]`（128 字节），把最多 32 个参数字符串复制到一页内核 `argbuf`（`kargv` 指针数组也位于内核栈）；`proc_exec` 保留当前子进程身份并新建页表和 trapframe，通过 `path_to_inode("./test_1")` 找到 ELF 文件并校验 ELF 头与程序头。此时子进程继承了根目录 `cwd`，相对路径 `./test_1` 从 `cwd` 解析到根目录下的 ELF；文件内容由 `inode_read_data` 经 `buffer_get` 和 VirtIO 读入。装载按以下顺序完成：`prepare_heap` 按 `PT_LOAD` program header 建立代码/数据页并按 `flags` 设置 R/W/X 权限，由 `load_segment` 写入段内容；检查 ELF 入口地址位于 `[USER_BASE, new_heap_top)` 且小于 `VA_MAX`，入口 PTE 有效、为叶子、具有 `PTE_U` 和 `PTE_X`；`prepare_stack` 建立一页用户栈并写入 argv；设置新 trapframe 的入口、栈指针与参数个数后，在唯一提交点替换当前进程的页表、trapframe、堆基址和 mmap 状态，再销毁旧页表与旧 mmap 节点，返回 `argc=4`。当前子进程随后从 `test_1` 的入口开始执行，PID 与进程身份不变。
5. **用户程序读写设备。** `test_1` 打印 `get 4 argument:` 和四个参数，然后经用户库 `stdout(tmp1, sizeof(tmp1))` 输出 `INPUT: `。`stdin(input, sizeof(input))` 由 `help.c` 封装为 `sys_read(STDIN, len, str)`，对应 `sys_read(0, sizeof(input), input)`（`STDIN = 0`）；`stdout`/`stderr` 分别封装为 `sys_write(STDOUT/STDERR, len, addr)`，参数顺序均为 `(fd, len, addr)`。`sys_read` 校验用户缓冲区可写、fd 0 有效后进入 `file_read`；文件类型为设备，锁内读取 `major` 后解锁，调用 `device_stdin_read → cons_read`。此时控制台缓冲为空，`cons_read` 在 `cons.lk` 下睡眠并释放控制台锁，让出 CPU。
6. **中断唤醒与输出。** 用户在 QEMU 终端输入 `ECNU9` 并按回车，UART 产生接收中断，PLIC claim 到 IRQ 10，`uart_intr` 读取字符并调用 `cons_edit`，遇到换行后将完整行写入环形缓冲并 `proc_wakeup(&cons.read_idx)`。`cons_read` 醒来逐个复制字符到用户缓冲区并返回长度，`test_1` 先经 `stdout(tmp2, sizeof(tmp2))` 输出 `OUTPUT: `，再通过 `stdout(input, strlen(input))` 与 `stderr(input, strlen(input))` 输出读到的内容，分别封装为 `sys_write(STDOUT, strlen(input), input)` 和 `sys_write(STDERR, strlen(input), input)`；向 stderr 输出时，`device_stderr_write` 先打印 `ERROR: ` 前缀，因此日志出现 `ERROR: ECNU9`（这是正常设备行为，不是内核错误）。`sys_write` 在进入 `file_write` 前检查源用户缓冲区可读，避免非法用户指针触发底层断言。
7. **退出与回收。** `test_1` 调用 `sys_exit(0)`，`proc_exit` 将子进程状态改为 `ZOMBIE`，唤醒等待的父进程 `proczero`；父进程从 `proc_wait` 醒来，取出子进程 fd/cwd、`proc_free` 销毁页表和 mmap 节点，释放锁后先将退出码写回用户地址，再逐个关闭文件并 `inode_put(cwd)`，最终返回子 PID。`initcode` 检查 `waited_pid == pid && exit_state == 0` 后打印 `======== test sucess ========`。`test_1` 的完整日志在 [`docs/lab-9-test-logs/test-1.log`](docs/lab-9-test-logs/test-1.log)，日志中的 `ECNU9` 交互由真实串口输入产生。

这一条路径同时验证了多个模块的边界：`proc_fork` 的地址空间复制与 trapframe 返回值、`sys_exec` 用户参数复制与 ELF 装载、文件系统的路径解析/设备文件分发、`uvm_copyin/out` 对用户缓冲区的权限检查、`cons_read` 的锁交接与 UART 中断唤醒，以及 `proc_wait` 的锁外资源回收。`test_2`/`test_3` 在此基础路径上进一步覆盖目录枚举、创建/删除、硬链接、相对路径与 unlink。

## 6. 实现重点、工程改进与增量贡献

本节从实际提交和源码中选取 8 个技术价值较高的案例。需要强调的是，HuiKernel 使用的是课程要求的进程状态机、Sv39 页表、LRU、inode 多级索引和提交式 `exec` 等经典机制，没有独立的理论或算法创新；下面的贡献主要是实现正确性、失败边界、并发一致性和系统整合方面的工程改进，并严格区分“教师基础/课程要求”与“本组实现/修复”。

### 6.1 多核调度轮转起点与 `swtch` 跨上下文状态

- **问题与触发条件**：Lab6 初版 `proc_scheduler` 每次从 `proc_list[0]` 开始扫描。双核运行 fork 树测试时，较低槽位的可运行进程容易被反复选中，新创建的高槽位子进程长期得不到 CPU，现象为 `level-3` 实际输出次数少于预期的 4 次。另一方面，代码审查发现 `proc_sched` 切出时没有保存 `cpu->origin`，而调度器切入进程时重新获取进程锁会把 `origin` 改写为 1，进程恢复后释放进程锁可能错误开启内核中断。
- **原因**：固定扫描起点没有轮转状态，会持续偏好低编号槽位；`push_off/pop_off` 的 `origin` 是每 CPU 状态，但 `swtch` 不保存 CPU 的 CSR/`origin`，且进程可能迁移到另一 CPU，返回后不能使用旧 `cpu_t *`。
- **解决**：在 `proc_init` 为每 CPU 初始化 `sched_next[cpuid]`，调度命中后更新为 `(i + 1) % N_PROC`，扫描从该下标开始；`proc_sched` 在 `swtch` 前保存 `mycpu()->origin`、增加 `intr_get() == 0` 断言，返回后重新调用 `mycpu()` 恢复 `origin`；同时修复 `myproc` 读取未关中断、`proc_fork` 未持 `wait_lk` 以及 `sleeplock_holding` 未加内部锁。相关记录见 `bdae08c`、`8e7232a` 及 [Lab6 报告](docs/lab-6.md)。
- **验证**：Lab6 官方测试 2 稳定输出 `level-1=1 / level-2=2 / level-3=4`；临时插桩对照显示修复前 `sys_sleep/sys_wait/proc_yield` 内核内 SIE 为 `0 → 1`，修复后均为 `0 → 0`；进程表耗尽、100 轮 `fork/exit/wait` 等专项测试通过。

### 6.2 使用完整 `scause` 原因码并保护异常表访问

- **问题**：早期 `trap_kernel.c` 与 `trap_user.c` 使用 `scause & 0xf` 取原因码。RISC-V 异常原因码字段超过 4 位（例如编号 24 会被截断为 8，误判为 `ecall`），且直接用该值索引 16 项 `interrupt_info`/`exception_info` 数组可能越界。
- **解决**：以 `uint64 trap_id = scause & ~(1ULL << 63)` 保留完整原因码；U-mode `ecall` 显式判断 `scause == 8`；打印未知中断/异常前检查 `trap_id < 16`，越界打印 `unknown cause`。提交 `61b1f1d` 同步更新 Trap 源码、Spec/反思/记录。
- **验证**：默认 `make build` 通过；QEMU 输出两行 `proczero: hello world`；连续 5 次 `SYS_helloworld` 自主测试输出恰好 5 行；文档同步更新。此修复使异常分类不再依赖低 4 位巧合，是后续用户态页故障、`ecall` 与设备中断共存的可靠基础。

### 6.3 用户栈按需扩展从用户缺页路径延伸到内核拷贝路径

- **问题**：Lab5 只在用户态 load/store page fault 路径调用 `uvm_ustack_grow`；Lab7 官方测试 3 的 `sys_read_block`/`sys_write_block` 在内核通过 `uvm_copyin/out` 访问局部数组所在栈页时，若该页合法但尚未映射，底层 `uvm_copyin/out` 会断言 `user page not mapped`。历史记录指出该现象与 GCC 栈布局有关，当前机器没有 GCC 14；本组在当前 GCC 11.4 临时副本中构造合法未映射栈页的内核拷贝测试，复现了同一断言。
- **解决**：增加 `uvm_copy_pte(pgtbl, page_va)`：仅当 PTE 缺失、当前进程 `RUNNING` 且页表相同、页地址在合法栈区间时调用 `uvm_ustack_grow` 并同步 `p->ustack_npage`，再重新查询。`uvm_ustack_grow` 同时加强 `pgtbl` 非空、旧/新 `ustack_npage` 上限、页边界和“所有待扩展页必须未映射”的检查。提交 `de42acf`。
- **验证**：修复前临时测试复现 `panic! uvm_copyout: user page not mapped`；修复后 `stack_copy_regression: PASS`、Lab5 用户栈 `1 → 4`、Lab6 测试 3、Lab7 官方测试 1/2/3 回归通过。未修改测试数组、编译器版本或删除断言。

### 6.4 修复教师 `mkfs` 的 32 位偏移溢出与读接口误用

- **问题**：教师原始 `mkfs` 使用 `BLOCK_SIZE * block_num` 计算文件偏移，`block_num` 为 `unsigned int`，乘法在 32 位无符号数中回绕。`block_num = 1048576` 时偏移回绕为 0，导致镜像逻辑大小只有 4 GiB，而超级块声明 `total_blocks = 1311787`（应为 5,373,079,552 字节）。此外 `block_read` 误调用了 `write`，若使用会将调用者缓冲区反向覆盖磁盘。
- **解决**：提交 `434d5f7` 在 `block_write`/`block_read` 中先计算 `off_t offset = (off_t)block_num * BLOCK_SIZE` 并比较 `lseek` 返回值；提交 `ceb3248` 仅把 `block_read` 中的 `write` 改为 `read`。未改变磁盘布局、超级块结构、魔数、inode/数据块数量、VirtIO 驱动或构建配置。
- **验证**：修复前临时镜像 `4,294,967,296` 字节，修复后 `5,373,079,552` 字节且超级块字段一致；主机测试验证 block `1048575`、`1048576`、`1311786` 与低块 `5000` 读写位置正确、邻居块和超级块未被覆盖；`block_read` 主机测试通过。属于对教师工具的缺陷修复，不包装为原创设计。

### 6.5 Buffer Cache 自死锁、耗尽返回与 Bitmap 错误传播

- **问题**：Lab7 阶段临时块/bitmap 系统调用中，同一进程先 `SYS_get_block(5000)` 不归还再获取同一块时，`buffer_get` 的 active 命中增加引用并尝试获取不可重入的睡眠锁，进程会等待自身释放而永久阻塞。另一条路径是 buffer 全部占用时，旧 `bitmap_clear`/`bitmap_print` 为 `void`、内部搜索混用 `-1` 表示“块满”和“buffer 失败”，Lab7 阶段系统调用仍返回成功，造成位图未修改却报告成功的静默错误；`buffer_get` 耗尽时还会直接断言。
- **解决**：`buffer_get` 在 active 命中增加 `ref`/移动 LRU 前检查 `sleeplock_holding(&node->buf.slk)`，当前进程已持有则释放全局锁返回 `NULL`；耗尽时也返回 `NULL` 并保持原链表不变。引入 `buffer_is_held` 校验 buffer 指针是否属于缓存、当前进程是否持有睡眠锁及引用有效，Lab7 阶段临时 `sys_put/read/write_block` 对非法句柄返回 `-1`（最终 22 项 ABI 不包含这些块/bitmap 测试系统调用）。`bitmap.c` 拆分 `BITMAP_FOUND/FULL/ERROR` 三态搜索，`bitmap_clear` 与 `bitmap_try_*` 返回 `bool`，供内核路径与 Lab7 阶段临时系统调用将失败传播为 `(uint64)-1`，旧 `void` 接口保留兼容包装。提交 `de42acf`、`feef6b0`。
- **验证**：临时副本将 `N_BUFFER` 设为 `N_BUFFER_TEST=8` 的测试中，8 个活跃 buffer 占满后第 9 个返回 `-1`，原活跃链表和引用不变；`buffer_get` 失败的 bitmap 释放、打印、分配均返回 `-1`；归还 buffer 后重试成功；`self_reget_test`、`indirect_bitmap_test`、`cross_proc_test`、`bitmap_status_test`、`alloc_exhaust_test` 均 PASS，Lab7 官方测试 1/2/3 通过。

### 6.6 inode 并发删除竞争、路径截断与 inode 编号校验

- **问题**：`inode_put` 释放最后一个引用时先设置 `inode_busy` 并调用 `inode_delete`，在 `inode_delete` 中释放 inode bitmap 位，但 `inode_busy` 要到随后才清除；若另一处理器在此期间 `inode_create` 重新申请到同一 inode 编号，旧逻辑会把 `inode_busy && ref == 0` 的同编号槽位误判为活跃重复对象并 `panic("inode_create: duplicate inode in cache")`。此外，教师 `get_element` 会把路径分量截断到 59 字节，导致 60 字节同前缀路径误匹配已有 59 字节文件；`dentry_create` 未拒绝越界 inode 编号，损坏目录项也可能让 `inode_get` 越界断言。
- **解决**：`inode_create` 区分同编号 `busy && ref == 0`（视为删除中，释放全局锁后等待该槽位的 `slk` 再重试）与 `ref > 0`（真正的重复缓存，保留 panic）；`inode_create`/`inode_put` 在释放 `slk` 前清除 `inode_busy`，避免等待者观察到旧忙状态。`__path_to_inode` 在调用 `get_element` 前检查原始分量长度 `>= MAXLEN_FILENAME` 则释放引用返回 `NULL`；`dentry_create` 拒绝 `inode_num >= sb.total_inodes`，路径解析在 `inode_get` 前检查目录项编号范围。提交 `4097cec`。
- **验证**：在临时宿主 pthread 测试中用 fake `bitmap_try_free_inode` 打开删除窗口，基线 `0e35948` 触发 `PANIC: inode_create: duplicate inode in cache`（退出码 2），修复后等待删除完成并复用 inode，输出 `race_test: PASS waited_ms=200 alloc_calls=2 inode_num=3`；临时 QEMU 测试覆盖 59/60 字节路径、非法编号插入不改变目录/bitmap、引用平衡。此修复属于并发与边界工程改进，不改变 inode 索引算法。

### 6.7 文件对象、目录逻辑偏移与资源耗尽边界

- **问题一：目录连续读忽略 offset。** 初始 `file_read` 对目录直接调用 `dentry_transmit`，每次都从第一个有效目录项开始，读取后虽增加 `file->offset`，但下一次读取仍重复第一项；`file_lseek` 又使用包含删除空槽的物理 `disk_info.size` 作为上界，目录实际逻辑长度与 seek 结果不一致。
- **解决一**：提交 `7d9b052` 新增 `dentry_transmit_from(ip, offset, ...)`，按有效目录项的单位跳过前 `offset / sizeof(dentry_t)` 项并紧凑复制，空槽不消耗 skip；`dentry_logical_size` 统计有效项乘以 64 字节；`file_read` 目录分支传 `file->offset`，`file_lseek` 对目录使用逻辑大小并向下对齐 64 字节；旧 `dentry_transmit` 保持从头完整枚举兼容。同时调整 `file_open` 先 `file_alloc()` 预留全局 128 槽，失败时统一释放临时 inode 引用与未绑定 file 槽，避免全局 `file_table` 耗尽时 `OPEN_CREATE` 留下文件。
- **问题二：进程 fd 表耗尽仍创建文件。** 阶段 4 修复全局文件表后，`sys_open` 仍是 `file_open → alloc_fd`；本进程 10 个 `open_file` 槽位全满且带 `OPEN_CREATE` 时，`file_open` 已创建磁盘 inode/目录项，随后 `alloc_fd` 失败只回滚 memory file 引用，磁盘文件残留。解决为新增 `find_free_fd(p)` 并在 `sys_open` 调用 `file_open` 前预检查，满表直接失败；保留二次 `alloc_fd` 失败时 `file_close` 回滚，`sys_dup` 同样保留引用回滚。
- **问题三：目录父子 nlink 未维护。** `mkfs` 根目录初始 `nlink=1`，`device_init` 创建 `/dev` 后根目录应为 2；创建/删除直接子目录还需要调整父目录 `nlink`。解决为在 `path_create_inode` 目录项插入成功后递增父目录 nlink，在 `path_unlink` 删除目录项成功后递减目标与父目录 nlink，检查上限 `0x7fff` 与下溢条件，失败不改计数。提交 `32bdf52`。
- **验证**：阶段 2 内核级测试输出 `FILE_API_PASS`、`REF_SEQ 1 2 4 / 2 / 0`、`STAGE2_FIX_TEST_PASS`（单核）和 `STAGE2_FIX_DUAL_PASS`（双核，定向测试未修改官方测试）；目录空槽/连续读/lseek/共享 offset/独立 open 隔离均覆盖，文件表 active 3→128→3 且 bitmap 哈希前后一致。`TMP_NLINK_TEST_PASS` 验证根 2→创建 `/a` 后 3/`a`1→创建 `/a/b` 后根3/`a`2/`b`1 等计数路径且 bitmap 一致。Lab9 自主测试 `test_fd_full.c` 15 条 PASS：fd 3–9 填满、16 次 dup 失败、满表 CREATE 失败、释放 fd3 后只读打开仍失败、复用 fd3、写入 18 字节/`LSEEK_SET 0`/读回与 `0xAA` 哨兵、fstat size/offset 18、清理 unlink 后 fd 复用与 stdout/stderr 正常。日志 [`docs/lab-9-test-logs/self-test.log`](docs/lab-9-test-logs/self-test.log)，文档 [`docs/lab-9需提交文件/tests/self-test.md`](docs/lab-9需提交文件/tests/self-test.md)。

### 6.8 ELF 装载的提交式替换、入口权限与用户缓冲区检查

- **问题**：若直接在当前进程地址空间中装载 ELF，文件校验、段装载或用户栈构造失败可能破坏旧程序的运行环境，因此需要在新地址空间完整建立后再执行替换。初版实现已采用独立新页表和提交式替换，但尚缺少对 ELF 入口地址范围及用户可执行权限的充分检查。此外，`sys_read`、`sys_write` 需要提前验证用户缓冲区权限，避免非法地址触发底层断言。`sys_exec` 也需要从旧页表安全读取路径与 argv，并限制参数个数和总容量。
- **解决**：提交 `962e73a` 实现 `proc_exec` 的“新 trapframe + 新页表 → 校验/装载/建栈 → 唯一提交点 → 销毁旧资源”，失败 `fail_pgtbl` 只销毁新资源；`sys_exec` 用逐字节权限检查复制字符串和指针数组，最多 32 个参数并检查第 33 个指针为 `NULL`，一页 `argbuf` 在所有路径释放；`syscall()` 在服务返回后刷新当前 `tf`。提交 `35612e3` 补充入口 `[USER_BASE, new_heap_top) < VA_MAX` 检查与入口 PTE 有效叶子/`PTE_U`/`PTE_X` 检查，重构 `user_range_accessible` 并让 `sys_read`/`sys_write` 分别校验 `PTE_W`/`PTE_R`，零长度直接返回 0。
- **验证**：默认双核完整 `-Werror` 构建下官方 `test_1` 输出 `argc=4`、四个正确参数、`INPUT/OUTPUT/ERROR: ECNU9` 与 `test sucess`；临时坏入口 ELF（`0x3000`/`0x2000`）测试返回 `-1` 且旧程序继续运行，32 次失败后空闲页稳定为 `(914, 31334)`；用户缓冲区测试输出 `EXEC_BAD_ENTRY_FAIL_PASS`、`BUFFER_FAIL_CASES_PASS`、`BUFFER_LEGAL_CROSS_PASS`、`BUFFER_CHECK_TEST_PASS`。该案例清楚区分了教师提供的 ELF helper（保留 panic/assert 语义）与本组提交的事务式控制、入口校验和用户地址检查。

## 7. 功能测试与性能评估

### 7.1 测试环境

当前主机与 Lab9 测试记录中的实际环境如下：

| 项目 | 实际值 |
| --- | --- |
| 主机操作系统 | Ubuntu 22.04.5 LTS（Linux 6.8.0-149-generic，x86_64） |
| 主机编译器 | `gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0`，用于构建 `mkfs` |
| 交叉编译器 | `riscv64-linux-gnu-gcc (Ubuntu 11.4.0-1ubuntu1~22.04) 11.4.0`，以及对应 `ld`/`objcopy` |
| 模拟器 | `qemu-system-riscv64` 5.1.0 |
| 目标配置 | `CPUNUM=2`、`-m 128M -smp 2 -nographic`，`-machine virt -bios none` |
| 编译选项 | `-Wall -Werror -O -fno-omit-frame-pointer -ggdb -gdwarf-2 -MD -mcmodel=medany -ffreestanding -fno-common -nostdlib -mno-relax -I.`，附带工具链支持的 `-fno-stack-protector`/非 PIE 选项 |
| 磁盘配置 | 每次 `make clean && make build` 生成新的 `target/mkfs/disk.img`（5,373,079,552 字节），VirtIO MMIO 块设备接入 |
| 测试方式 | 功能测试在独立临时副本或对应历史分支中执行；Lab8/Lab9 保存纯串口日志与截图；本轮来源注释整理在独立临时副本完成构建与回归，不改变正式仓库测试入口 |

本节列出的环境为 Lab9 最终测试环境。各阶段测试结果以对应实验分支、提交及当时保存的实验记录为准；Lab7–Lab9 涉及磁盘镜像的测试使用对应阶段生成的 `disk.img`。Lab9 的最终官方与自主测试基线为提交 `32bdf52`，后续 `b0d169e` 保存日志/截图，`40dff14`、`ee00a63`、`07a157b` 只增加报告、Spec 材料和文档修订。`master` 的功能代码基线为 `668ba74`（当时 `src/`、`Makefile`、`common.mk` 与 `32bdf52` 一致）；其后的文件级来源与修改声明整理仅增加注释，不改变功能与构建行为，详见 [docs/SOURCE-ATTRIBUTION.md](docs/SOURCE-ATTRIBUTION.md)。历史功能测试结论仍以 `32bdf52` 及对应留证为准。

### 7.2 各阶段功能测试汇总

| Lab | 测试目标 | 主要测试项目与验证方式 | 实际结果 | 证据 |
| --- | --- | --- | --- | --- |
| 1 | 双核启动、UART/printf、自旋锁 | QEMU 双核启动输出；临时 `printf` 格式测试；无锁/加锁并行加法与并行输出程序 | 双核分别打印 `cpu 0/1 is booting!`；格式测试输出正确；无锁并行输出观察到字符级交错，恢复 `print_lk` 后输出行完整不交错；加锁累加在完成累加后报告 `2000000`（另一个 CPU 因先执行打印可能观察到中间值） | [Lab1 报告](docs/lab-1.md)、[pictures/01.png](pictures/01.png) |
| 2 | 物理页分配/释放、页表映射、内核 MMU | 串行页分配/释放/清零/计数；双核并发申请释放；页表映射/解映射/重映射；15 项负向 panic 测试 | `test_case_2 passed!`、`test_mapping_and_unmapping passed!`、补充测试与并发压力测试全通过，负向 15 项触发预期 panic；连续 5 次运行 `all tests passed!` | [Lab2 报告](docs/lab-2.md)、[pictures/02.png](pictures/02.png)–[pictures/05.png](pictures/05.png) |
| 3 | M/S Trap、时钟与 UART 中断 | 时钟滴答与双核 ticks；ticks 快慢调整；UART 回显/Backspace/长输入并发；异常委托负向测试 | 5 秒两核各 49 tick；默认 2 秒约 19 tick，`INTERVAL=500000` 时约 39 tick；回显与 `di da` 行完整；`ecall from S-mode` 进入预期异常路径 | [Lab3 报告](docs/lab-3.md) |
| 4 | 首个用户进程、U→S→U、ecall、时钟/UART | 官方测试 1：两次 `SYS_helloworld`；官方测试 2：临时调试输出时钟标记与 UART 回显；自主测试连续 5 次 `SYS_helloworld` | 恰好输出两行/五行 `proczero: hello world`；时钟与 UART 中断后仍回到用户循环，无 panic | [Lab4 报告](docs/lab-4.md)、[官方测试 1](docs/lab-4需提交文件/tests/official-test-1.png)、[官方测试 2](docs/lab-4需提交文件/tests/official-test-2.png)、[self-test.md](docs/lab-4需提交文件/tests/self-test.md) |
| 5 | 用户/内核数据迁移、堆栈、mmap/munmap、页表生命周期 | 官方测试 1 数据迁移；测试 2 堆/栈页表；测试 3 mmap 节点池双核；测试 4 七次 mmap 与七次 munmap 的 14 个阶段；测试 5 页表复制/销毁；自主测试 7 项边界 | 所有官方截图输出与预期链/页表一致；`lifecycle test passed`；7 项边界全部 `PASS`（`brk_below_base`、`mmap_overlap` 等） | [Lab5 报告](docs/lab-5.md)、[self-test.md](docs/lab-5需提交文件/tests/self-test.md)、[self-test.png](docs/lab-5需提交文件/tests/self-test.png) |
| 6 | 多进程 PCB、调度/抢占、fork/exit/wait、sleep/wakeup、睡眠锁 | 官方测试 1 `getpid/hello`；测试 2 fork tree；测试 3 mmap/堆/字符串与 wait 退出码；测试 4 sleep tick 差；自主测试进程表耗尽与 100 轮生命周期 | 官方输出层次 `1/2/4`、`good boy!`、`Ready to sleep!/Ready to exit!/Child exit!`；`sleep tick diff = 30` 来自临时在 `sys_sleep` 插桩打印 `timer_get_ticks()` 前后差值，正式源码不保留该调试输出；自主测试输出 `self-test: ALL PASS`，含 31 个子进程、fork 满表返回 -1、全部回收与 100 轮循环 | [Lab6 报告](docs/lab-6.md)、[tests/self-test.md](docs/lab-6需提交文件/tests/self-test.md)、[tests 图片](docs/lab-6需提交文件/tests/official-test-1.png) |
| 7 | VirtIO、Buffer Cache/LRU、Bitmap 与磁盘 I/O | 官方测试 1 超级块布局；测试 2 bitmap 分配/释放/持久化；测试 3 block 5000 读写与 active/inactive 状态；自主测试 buffer 耗尽与 bitmap 错误传播 | 布局打印 `5124 MB / 65536 inode`；位图输出与 flush 后一致；`ABCDEFGH` 写回读回一致；`self-test: ALL PASS`，失败计数 0 | [Lab7 报告](docs/lab-7.md)、[tests/self-test.md](docs/lab-7需提交文件/tests/self-test.md)、[官方测试 1](docs/lab-7需提交文件/tests/official-test-1.png) |
| 8 | inode 生命周期、多级索引、目录项与绝对路径 | 官方测试 1 inode 引用/删除/bitmap；测试 2 小文件与 174,940,000 字节大文件；测试 3 目录查找/创建/删除；测试 4 多级绝对路径与父目录；自主测试三级索引边界与 bitmap 恢复 | 官方测试 1–4 日志与参考输出一致；`self-test.log` 输出 `size=8433664`、两个 bitmap 恢复 `PASS`、`self-test: ALL PASS` | [Lab8 报告](docs/lab-8.md)、[test-1.log](docs/lab-8-test-logs/test-1.log)–[test-4.log](docs/lab-8-test-logs/test-4.log)、[self-test.log](docs/lab-8-test-logs/self-test.log) |
| 9 | 文件/目录/设备/ELF 与 22 系统调用整合 | 官方 `test_1`–`test_4`；阶段 0/1/2/3/4 定向内核测试；自主 fd 表耗尽测试 `test_fd_full.c`；默认双核、严格 `-Werror`、fresh 镜像 | 四项官方测试均输出 `test sucess`，关键数据见 7.3；自主测试 15 条 `PASS`、`FD_FULL_TEST_PASS`；详见 7.4 | [Lab9 报告](docs/lab-9.md)、[test-1.log](docs/lab-9-test-logs/test-1.log)–[test-4.log](docs/lab-9-test-logs/test-4.log)、[self-test.log](docs/lab-9-test-logs/self-test.log) |

**证据边界**：Lab1–Lab7 的官方输出主要以报告记录与截图形式保存在 `docs/lab-4需提交文件/`–`docs/lab-7需提交文件/tests/` 及 `picture/`/`pictures/` 中，未全部建立独立纯文本日志目录；Lab8 和 Lab9 有 `docs/lab-8-test-logs/`、`docs/lab-9-test-logs/` 的纯串口日志。上表是各阶段历史记录汇总，不代表当前最后一个提交重新执行了 Lab1–Lab8 所有历史测试；各阶段之间的骨架合入回归情况以对应报告的“教师框架/前序实现/本组实现”说明和 AI 台账为准。

### 7.3 Lab9 全系统测试

以下结果来自 [`docs/lab-9-test-logs/`](docs/lab-9-test-logs/) 的真实串口日志，均在默认双核、完整 `-Werror` 和每次新生成 `disk.img` 的临时副本中执行。测试程序、官方断言与预期结果未被修改。

| 测试 | 覆盖内容 | 关键实际输出 | 日志与截图 |
| --- | --- | --- | --- |
| `test_1` | `initcode → fork → exec("./test_1", argv)` 参数传递、标准输入输出、stderr 前缀与 `wait` | `get 4 argument:`、`arg 0..3 = test_1/111/222/333`、`INPUT: ECNU9`、`OUTPUT: ECNU9`、`ERROR: ECNU9`、`======== test sucess ========` | [test-1.log](docs/lab-9-test-logs/test-1.log)、[official-test-1.png](docs/lab-9需提交文件/tests/official-test-1.png) |
| `test_2` | `open/dup/fstat/close`、`sys_open(OPEN_CREATE)` 创建 `ABC.txt`、跨块写入 500 条记录、`LSEEK_SUB 50` 回退读取、目录枚举 | root `type=dir inum=0 nlink=2 size=448`；`ABC.txt` inum 12、size/offset 12390；`read data = 498:... 499:...`；枚举含 8 项（含 `dev`、`ABC.txt`） | [test-2.log](docs/lab-9-test-logs/test-2.log)、[official-test-2.png](docs/lab-9需提交文件/tests/official-test-2.png) |
| `test_3` | `mkdir/chdir/print_cwd`、相对路径与 `..`、独立 open 同 inode 不同偏移、硬链接、`unlink` 与目录枚举 | cwd 从 `/` 到 `/new_workdir/2025_12_22/19:00` 再回 `/`；`hello world!`；`hello.txt inum=15 nlink=2 size=12 offset=12`；unlink 后根目录枚举恢复 7 项 | [test-3.log](docs/lab-9-test-logs/test-3.log)、[official-test-3.png](docs/lab-9需提交文件/tests/official-test-3.png) |
| `test_4` | `/dev` 六设备节点、`zero`/`null` 语义、`gpt0` 四次问答与 `pmem_stat` | `/dev` 8 项（`.`、`..`、6 设备）；`zero` 读 32 个 0；`null` 写 128/读 0；`gpt0` 四组回答；空闲页本次真实值 `909/31333`；`test sucess` | [test-4.log](docs/lab-9-test-logs/test-4.log)、[official-test-4.png](docs/lab-9需提交文件/tests/official-test-4.png) |

补充说明：

- 官方 `test_2` 直接验证的是 `dup` 后描述符可用性（副本 `fstat`、关闭副本后原 root fd 仍能枚举）、目录逻辑枚举、普通文件跨块写入与 `LSEEK_SUB` 回退读取、`fstat` 快照和带 `OPEN_CREATE` 的路径创建；它没有交替使用两个描述符读写以验证共享偏移量联动，也没有覆盖 `lseek` SET/ADD/SUB 完整边界和越界夹取。后两项由阶段 2 内核级测试验证：`AI-20261223-13` 的 `FILE_API_PASS` 覆盖普通文件读写、`lseek` SET/ADD/SUB 与边界夹取、独立 open offset 隔离及 dup 共享 offset，`REF_SEQ 1 2 4 / 2 / 0` 验证共享 file 引用序列；`AI-20261223-14` 的 `STAGE2_FIX_TEST_PASS` 进一步覆盖目录逻辑大小、目录 `lseek` 夹取/对齐与 dup 共享 offset。这些不能归为官方 `test_2` 的覆盖范围。
- 官方 `test_2` 的根目录 `nlink=2` 来自 `/dev` 作为直接子目录；`test_3` 的 `hello.txt` `nlink=2` 来自 `/link.txt`；`test_4` 的 `909/31333` 为本次构建状态下的实际空闲页数，参考图片中的其他数值来自不同环境/构建，测试结论以真实串口日志为准。
- **默认测试入口**：仓库 `src/user/initcode.c` 当前默认执行 `./test_1` 并携带四个 argv；`make run` 只运行这一项，**不会**自动依次运行 `test_1`–`test_4`。切换测试时应在临时副本修改 `initcode.c` 的 `path` 与 `argv`（`test_2` 等使用无额外参数的形式），并执行 `make clean && make build && make run` 重新生成 `initcode.h`、用户 ELF 与 fresh `disk.img`；测试结束后恢复 `initcode.c`。`test_1` 需要输入 `ECNU9` 回车，`test_4` 需要按提示输入四次内容，`test_2`/`test_3` 无交互。测试程序退出后 `initcode` 进入 `while(1)`，需要以 QEMU `-nographic` 退出方式或外部 `timeout` 结束。

### 7.4 自主测试与健壮性验证

| 实验/测试 | 设计目标与检查点 | 实际结果 | 证据与范围说明 |
| --- | --- | --- | --- |
| Lab4 自主测试 | 临时将 `initcode` 改为连续 5 次 `SYS_helloworld`，验证每次 ecall 保存 PC 只前进 4 字节、连续 U↔S 往返正常 | 恰好输出 5 行 `proczero: hello world`，之后保持用户循环 | [self-test.md](docs/lab-4需提交文件/tests/self-test.md)、[self-test.png](docs/lab-4需提交文件/tests/self-test.png)；临时副本，非正式入口 |
| Lab5 自主测试 | 7 项边界：`brk` 低于 `heap_base` 拒绝且原堆顶不变、等值请求成功、首次 mmap 指定地址、重叠 mmap 拒绝、部分未映射 munmap 拒绝、合法 munmap 成功、自动选址返回 `MMAP_BEGIN` | 7 项全部 `PASS`，无 panic | [self-test.md](docs/lab-5需提交文件/tests/self-test.md)、[self-test.png](docs/lab-5需提交文件/tests/self-test.png)；用户态临时副本测试 |
| Lab6 自主测试 | 无子进程 `wait` 返回 -1；创建 31 个子进程占满 32 个 PCB；满表额外 `fork` 返回 -1；逐个 `wait` 校验 PID/退出码 42；回收后 `wait` 再返回 -1；再次 fork 复用 PCB；连续 100 轮 `fork/exit/wait` | `create_31_children`、`fork_when_full`、`wait_reap_children`、`wait_after_reap`、`fork_after_reap`、`repeat_100_cycles` 均 `PASS`，最终 `self-test: ALL PASS` | [self-test.md](docs/lab-6需提交文件/tests/self-test.md)、[self-test.png](docs/lab-6需提交文件/tests/self-test.png)；固定等待 10 ticks 不严格证明全部子进程在该时刻已为 ZOMBIE，额外 fork 返回 -1 验证表满；独立临时插桩曾观测到 31 个 ZOMBIE，但不属于测试程序输出 |
| Lab7 自主测试 | 临时将 `N_BUFFER` 设为 `N_BUFFER_TEST=8` 时分配数据块 1067/inode 0，持有 8 个活跃 buffer 5000–5007，验证第 9 个请求返回 -1、`flush` 不回收活跃 buffer、满表时 bitmap 释放/打印/分配失败传播为 -1、归还一个 buffer 后原 bit 仍置位、重试释放与重复释放、flush 持久化和重新申请复用 | 第 9 个请求 `num = -1`；满表 bitmap 操作均返回 -1 并打印 `buffer_get failed`；重试释放为 0、重复释放为 -1；flush 后位图仍为空；重新分配 1067/0；`self-test fails: 0`、`self-test: ALL PASS` | [self-test.md](docs/lab-7需提交文件/tests/self-test.md)、[self-test.png](docs/lab-7需提交文件/tests/self-test.png)；临时修改 `N_BUFFER`，不改变正式默认配置；同进程重复获取/跨进程等待等历史专项测试 `self_reget_test`、`indirect_bitmap_test`、`cross_proc_test`、`bitmap_status_test`、`alloc_exhaust_test` 见 [Lab7 报告](docs/lab-7.md) 与 AI 记录，不属于本正式自测输出的子项 |
| Lab8 自主测试 | 创建数据 inode，按逻辑块写入 0–2058 共 2059 个数据块；覆盖直接→一级、一级内跨索引块、一级→二级三个边界读取；解除引用后重新加载元数据；删除并检查 inode/data bitmap 恢复 | `size=8433664`、`data_blocks=2059 index_blocks=4`；三个 4 字节跨块读取均 `PASS`；`inode bitmap restored: PASS`、`data bitmap restored: PASS`；`self-test: ALL PASS` | [self-test.log](docs/lab-8-test-logs/self-test.log)、[self-test.md](docs/lab-8需提交文件/tests/self-test.md)；写入按逻辑块完整写入，不直接声称验证单次跨块写入；未清空 Buffer Cache，重新加载不能单独证明实际 VirtIO 磁盘重读 |
| Lab9 自主测试 | `test_fd_full.c`：初始 `/fd_full_test` 不存在与标准流可用；填满 fd 3–9；满表 16 次 dup 返回 -1 且已有 fd 可用；满表 `OPEN_CREATE` 失败且无路径残留；释放 fd3 后只读打开仍失败；再次 CREATE 复用 fd3；写 18 字节、`LSEEK_SET 0`、读回逐字节匹配且 `read` 不补 NUL（`0xAA` 哨兵）；fstat size/offset=18；unlink/close 后路径不可访问、fd 可复用、stdout/stderr 正常 | 15 条 `PASS`，`FD_FULL_TEST_PASS`，父进程 `======== test sucess ========` | [self-test.log](docs/lab-9-test-logs/self-test.log)、[self-test.md](docs/lab-9需提交文件/tests/self-test.md)、[self-test.png](docs/lab-9需提交文件/tests/self-test.png)；用户态黑盒测试未直接读取内核 `file.ref`/`inode.ref`/`nlink` 或磁盘位图，结论限于可观察行为，不覆盖所有内部资源是否泄漏 |

**可靠性与测试性质区分**

- **正式留证**：Lab8/Lab9 的官方测试与自主测试日志、截图、测试文档保存在 `docs/lab-8-test-logs/`、`docs/lab-9-test-logs/` 和对应 `tests/` 目录；Lab4–Lab7 的 `tests/` 保存提交截图和测试说明。每个结论均可回溯到报告/日志/截图，而非仅凭 `test sucess` 横幅。
- **临时定向/插桩测试**：Lab2 双核并发页分配/释放、Lab3 双核 tick 与长 UART 输入、Lab4 时钟标记、Lab5 页表复制/销毁、Lab6 SIE 中断状态对照与进程表状态插桩、Lab7 用户栈内核拷贝回归与 `self_reget_test`/`cross_proc_test`/`bitmap_status_test`/`alloc_exhaust_test` 等 buffer/bitmap 专项、Lab8 宿主 pthread inode 竞态窗口测试、Lab9 阶段 0–4 内核级测试和坏 ELF/用户缓冲区测试均在独立临时副本中执行，具体输出记录在 [`docs/ai-usage.md`](docs/ai-usage.md) 对应记录和 [Lab7 报告](docs/lab-7.md) 等阶段报告中；这些测试代码未作为正式测试程序保留。
- **静态代码审查**：scause 截断、fork 锁序、sleeplock 读取竞态、`file_open` 顺序、ELF 入口权限、目录项编号校验、syscall 表边界等问题先由源码核对发现，再通过定向测试验证；静态审查结论与动态测试结果分开记录。
- **测试局限**：有限次数通过不能证明“绝对无泄漏、无死锁或完全正确”。Lab6 自测的 100 轮过程未直接覆盖所有 mmap 资源组合；Lab7/Lab9 自测在用户态无法直接观察内核内部计数；官方测试未覆盖所有非法 fd、全局 `N_FILE=128` 与进程 `N_OPEN_FILE_PER_PROC=10` 组合错误分支、所有畸形 ELF 与并发故障注入。现有证据证明的是已列出的正常路径、边界场景和定向故障路径。

### 7.5 性能评估

**实测数据现状**：目前尚未开展统一环境下的性能基准测试，以下分析主要基于源码结构、算法复杂度和资源管理方式。现有材料没有统一可复现的吞吐量、延迟、缓存命中率、周期数或重复次数统计，也没有与基线内核或其他实现的对照实验；因此不列出未经测量的吞吐量、延迟、命中率、加速比或百分比，也不将“通过了多少次检查”“磁盘 5 GiB”“空闲页 909/31333”当作性能指标。

**基于源码的定性分析（非实测结论）**

| 路径/模块 | 可据源码判断的复杂度与代价 | 局限与多核影响 |
| --- | --- | --- |
| 物理页分配/释放（`pmem_alloc/free`） | 加锁后摘除/插入链表头，单次 O(1)；初始化按页建链 O(总页数) | 每个区域一把全局自旋锁；高并发时锁竞争；耗尽直接 panic，没有回收/交换 |
| 页表访问与映射（`vm_getpte/mappages`） | Sv39 固定 3 级，查询 O(3) 次内存访问；按页映射/解除 O(页数) | 每次启用/切换页表执行 `sfence_vma`；没有 ASID/PCID 或 TLB shootdown 优化 |
| 进程调度（`proc_scheduler`） | 每次选择最多扫描 `N_PROC=32` 个 PCB，命中一个后切出；O(N_PROC) 次锁检查 | 每 CPU 独立轮转扫描起点，缓解固定起点造成的低编号槽位偏好及高编号进程饥饿问题，但不构成严格的公平性或无饥饿保证；仍是简单时间片轮转，无优先级/负载均衡；时钟 tick 约 0.1 s，时间粒度较粗 |
| 进程复制（`proc_fork`） | 复制父进程用户页、栈、mmap 页并深拷贝 mmap 链表，O(已映射页数 + 区域数) | 无写时复制，创建进程的内存复制成本随地址空间线性增长；`proc_fork` 仅在无空闲 PCB 时返回 -1，启动子进程资源分配后的内存/节点失败会 panic，未实现部分初始化回滚 |
| Buffer Cache（`buffer_get/put`） | 命中/未命中均需线性扫描 active/inactive 链表，最坏 O(N_BUFFER)（默认 16384 个节点）；命中后免磁盘读，未命中触发一次块 I/O | 未使用哈希索引；`lk_buf_cache` 为全局锁，命中扫描和链表操作会串行化两个 CPU；每个 buffer 睡眠锁允许多个不同块 I/O 并发，但 `N_BUFFER=16384` 物理页缓存占用可达 64 MiB；`buffer_freemem` 线性扫描非活跃链表 |
| inode 缓存与索引（`inode_get/locate_*`） | inode 缓存线性扫描 `N_INODE=64`；直接索引 O(1) 查 `index[0..9]`，一级/二级间接每层需 `buffer_get` 索引块（最坏 1/2 次额外块访问）；读写按块分段 | 每个 inode 一把睡眠锁串行化元数据与数据读写；`lk_inode_cache` 短临界区；无 inode 哈希表、预读或目录索引；大文件顺序访问每块可能命中缓存但索引块/数据块读写仍受磁盘同步 I/O 约束 |
| 目录与路径解析 | 单块目录最多 64 项，`dentry_search` 线性 O(64)；绝对/相对路径按层解析，深度为 d 时 O(d × 64) 次项比较与每层目录锁 | 单块目录和文件名 59 字节上限是课程简化；深层路径需逐层获取/释放锁，没有路径缓存；`inode_to_path` 反向逐层 `dentry_search_2` 也有线性扫描和步数上限 |
| 磁盘 I/O（`virtio_disk_rw`） | 每次块请求 3 个描述符，等待单个 buffer 的 `b->disk` 完成；队列长度 8，同步提交/等待 | 没有请求合并、批量提交、写回缓存或异步预读；`buffer_write` 同步写盘；等待时通过 `proc_sleep` 让出 CPU，但中断处理与描述符分配受 `disk.vdisk_lock` 保护 |
| 锁与多核扩展性 | 大多数共享结构使用全局自旋锁（`lk_buf_cache`、`lk_inode_cache`、`lk_file_table`、`disk.vdisk_lock`），仅 inode/buffer 数据使用私有睡眠锁 | 2 核下短临界区简单，但锁竞争随 CPU 数和 I/O 并发增加；无锁粒度调优、锁统计或 NUMA 感知；中断关闭区间需严格保持短小 |

**未来可复现的性能评估方案（尚未执行）**

1. 在固定 QEMU 参数（CPU 数、内存 128 MiB、fresh 镜像）下，使用内核/用户可读周期计数或主机侧固定启动方式，记录单次系统调用与批量操作耗时；每组至少多次重复，报告均值/中位数和波动，而不是单次结果。
2. 设计可区分的负载：空循环/`getpid` 对照；`fork`+`exit`+`wait` 的进程创建延迟；4 KiB 顺序/随机文件读写与 `lseek` 测试（分离 Buffer Cache 冷/热状态）；大文件直接/一级/二级索引切换点；大量目录项查找；双核并发页分配/文件 I/O 锁竞争。
3. 清楚区分 QEMU 模拟时间与真实硬件周期，记录实际使用的 QEMU/GCC 版本、编译选项、缓存预热状态、测试次数和原始日志，避免将不同环境的数字直接比较。

## 8. 编译、运行与复现

### 8.1 环境与依赖

当前验证环境为 Ubuntu 22.04.5、GCC 11.4.0、`riscv64-linux-gnu-gcc` 11.4.0、QEMU 5.1.0；其他现代 Linux 发行版上只要提供下列工具通常可构建，但未逐一验证：

- GNU Make；
- `gcc`（用于主机侧 `mkfs`）；
- `riscv64-linux-gnu-gcc`、`riscv64-linux-gnu-ld`、`riscv64-linux-gnu-objcopy`；
- `qemu-system-riscv64`；
- `xxd`（生成 `src/user/initcode.h`）；
- Git（获取源码）。

可用以下命令检查：

```sh
gcc --version
riscv64-linux-gnu-gcc --version
qemu-system-riscv64 --version
xxd -v
```

### 8.2 获取源码与构建

```sh
git clone https://gitee.com/hui242435/huikernel.git
cd huikernel
git checkout lab-9
```

`master` 是仓库默认展示分支，根目录 `README.md` 提供项目总览与演示入口；`lab-9` 是课程实验最终累积版本，保留原始实验指导书及 Lab9 提交材料。上述命令检出 `lab-9` 后构建；若只需阅读项目总览，直接查看 `master` 的 `README.md` 即可。

若使用已有工作副本，确认当前分支/提交包含 Lab1–Lab9 累积成果后执行：

```sh
make clean
make build
```

`make build` 会依次生成：

- `target/kernel/kernel-qemu.elf`：内核 ELF；
- `target/user/*.elf`：用户程序 ELF；
- `src/user/initcode.h`：嵌入内核的首进程裸二进制数组；
- `target/mkfs/disk.img`：包含根目录和所有用户测试 ELF 的磁盘镜像（由 `target/mkfs/mkfs` 生成）。
- `Makefile` 使用 `-Wall -Werror` 编译，构建失败时不会静默降低警告级别；`make clean` 会删除 `target/`、`src/user/initcode.h` 和 `.gdbinit`。

### 8.3 运行默认测试与退出 QEMU

```sh
make run
```

默认启动配置为 `qemu-system-riscv64 -machine virt -bios none -m 128M -smp 2 -nographic` 挂载 `target/mkfs/disk.img` 作为 VirtIO 块设备；等价的完整 QEMU 命令为：

```sh
qemu-system-riscv64 -machine virt -bios none \
  -kernel target/kernel/kernel-qemu.elf \
  -m 128M -smp 2 -nographic \
  -drive file=target/mkfs/disk.img,if=none,format=raw,id=x0 \
  -device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0
```

仓库默认 `src/user/initcode.c` 启动 `./test_1 test_1 111 222 333`：

1. 等待出现 `INPUT: ` 提示；
2. 输入 `ECNU9` 后回车；
3. 预期看到四个参数、`OUTPUT: ECNU9`、`ERROR: ECNU9` 与 `======== test sucess ========`。

`test_1` 结束后 `initcode` 并不退出，而是保持在 `while(1)` 用户循环中；通过 QEMU `-nographic` 的转义键（先按 `Ctrl-A` 再按 `x`）退出，或在脚本中使用 `timeout` 结束，例如：

```sh
timeout 15s make -s run
```

注意该命令的退出码可能来自 `timeout`（`124`），不能据此判定内核失败；应查看串口输出是否包含预期结果且无 panic/assert。

### 8.4 切换 `test_2`、`test_3`、`test_4`

不要在正式仓库留下修改后的 `initcode.c`；推荐复制到临时目录或使用临时分支/独立副本，只修改临时副本的 `src/user/initcode.c`。`Makefile` 会把除 `initcode.c`、`syscall.c`、`help.c` 外的所有 `src/user/*.c` 编译为 ELF 并交给 `mkfs`，因此四个测试程序均已在镜像中。切换时修改 `path` 和 `argv`，例如：

```c
/* test_2：无额外参数 */
char path[] = "./test_2";
char *argv[] = {"test_2", 0};

/* test_3：无额外参数 */
char path[] = "./test_3";
char *argv[] = {"test_3", 0};

/* test_4：无额外参数，运行时按提示输入四次内容 */
char path[] = "./test_4";
char *argv[] = {"test_4", 0};
```

若替换默认 `initcode.c` 中的 4 参数声明，请同时删除不再使用的 `arg0`–`arg3` 局部变量（或在 `argv` 中保留实际引用），否则 `-Wall -Werror` 可能把未使用变量报告为构建错误。

然后必须清理并重建：

```sh
make clean
make build
make run
```

原因是 `Makefile` 虽然为 C 编译加入 `-MD`，但没有 `include` 生成的 `.d` 依赖文件；`$(ELFKernel)` 只依赖 `$(KernelOBJ)`，`proc.o` 没有显式依赖生成的 `src/user/initcode.h`。修改 `initcode.c` 时 `initcode.h` 会重建，但 `proc.o` 不会自动重编，内核可能仍嵌入旧 `initcode`；修改 `help.h` 等头文件还可能留下旧用户 `.o`/ELF/`disk.img`。因此切换测试或修改头文件后应执行 `make clean && make build`。测试结束后恢复临时修改并重新清理构建。

### 8.5 GDB 调试

`make debug` 会先构建，然后生成 `.gdbinit`（把模板中的端口替换为 `GDBPORT = uid % 5000 + 25000`），并以 `-S` 启动 QEMU、打开 GDB 端口：

```sh
make debug
```

在另一个终端启动 RISC-V 调试器（若使用 `gdb-multiarch`），在 Shell 中计算端口后用 `-ex` 显式设置架构并连接 QEMU：

```sh
PORT=$(expr "$(id -u)" % 5000 + 25000)

gdb-multiarch -nx target/kernel/kernel-qemu.elf \
  -ex "set architecture riscv:rv64" \
  -ex "target remote 127.0.0.1:${PORT}"
```

`Makefile` 的 `GDBPORT` 同样按 `uid % 5000 + 25000` 计算；`make debug` 生成的根目录 `.gdbinit` 由 `.gdbinit.tmpl-riscv` 替换 `:1234` 端口得到，模板包含 `set confirm off`、`set architecture riscv:rv64`、`target remote`（默认注释）以及 `symbol-file kernel-qemu` 等旧配置。`-nx` 用于避免自动加载可能存在的旧 `.gdbinit` 或用户初始化配置，改为在命令行显式加载 `target/kernel/kernel-qemu.elf`、设置架构并连接端口。

`Makefile` 在检测到 `qemu-system-riscv64` 支持 `-gdb` 时使用 `-gdb tcp::PORT`，否则回退到 `-s -p PORT`；本项目验证环境为 QEMU 5.1.0。仓库 `.vscode/launch.json` 中写有固定调试端口 26000，与按用户 ID 动态计算的 `GDBPORT` 可能不一致；如使用 VS Code 调试，请按当前用户计算出的 `GDBPORT` 调整端口，或在 GDB 命令行连接。调试结束后可在 GDB 中断开并终止 QEMU，再执行 `make clean` 清理构建产物。

### 8.6 清理

```sh
make clean
```

清理 `target/`、生成的 `src/user/initcode.h` 与 `.gdbinit`；不会删除源码、文档或原始测试日志。

## 9. 项目局限与后续发展

HuiKernel 是课程与竞赛用途的小型教学内核，与成熟通用操作系统之间存在明确差距：

- **调度与多核**：当前是固定时间片轮转 + 每 CPU 扫描游标的简单调度，`N_PROC=32`、`NCPU=2`，没有优先级、公平份额、实时调度、负载均衡或 CPU 亲和性；时钟粒度约 0.1 秒；锁多为全局自旋锁，没有锁统计、死锁检测或优先级继承。后续可考虑更细粒度时钟/调度策略、每 CPU 运行队列、按需 CPU 数配置与锁拆分。
- **内存管理**：物理内存固定 128 MiB，没有交换、内存回收、页缓存回收策略、巨型页、NUMA 或内存热插拔；`fork` 复制所有用户页，没有写时复制（COW）；用户缺页只支持栈扩展，没有通用按需分页、文件映射、`mprotect`、共享内存或 `mmap` 权限变更；物理页或 mmap 节点分配失败时内部实现按课程约定 panic，缺少全量失败回滚。后续可引入 COW fork、文件后备 mmap、页表项/ASID 优化和可恢复的分配错误路径。
- **文件系统**：目录只使用单个数据块、最多 64 个目录项，文件大小受 `uint32 size` 小于 4 GiB，`mkfs` 初始文件仅支持直接块；没有日志/写时复制/崩溃一致性、fsck、权限/用户/组模型、符号链接、时间戳、配额、目录扩展或大目录索引；`buffer_write` 同步写盘，没有写回缓存与批量 I/O。后续可扩展多块目录、日志或 COW 元数据、权限模型及崩溃恢复测试。
- **进程与用户生态**：进程模型为单线程、无信号、无共享内存、无 `clone`/线程组、无完整 POSIX 用户态；用户程序使用最小系统调用封装和无 libc 的 `help.c`，没有 shell、动态链接器或共享库；`exec` 只处理 `PT_LOAD` program header，最多 32 个参数、初始栈一页且参数受单页限制；首进程初始仅预打开标准流 fd 0/1/2，`fork` 会继承当前进程全部非空 `open_file[10]` 槽位；`sys_wait` 对非零退出码地址直接调用 `uvm_copyout`，未像 read/write 那样在系统调用层做逐页权限预检查，非法地址会触发底层断言，这一故障路径未纳入现有测试。后续可增加用户态基础库/Shell、信号与线程模型、参数/栈限制扩展和统一用户地址校验。
- **设备与硬件**：只适配 QEMU `virt` 的内存映射、PLIC、CLINT、16550A UART 与 VirtIO MMIO v1 块设备，依赖 `-bios none` 的 M-mode 启动约定，没有真实开发板、网络、显示、热插拔或多磁盘；`/dev/gpt0` 仅为课程固定问答演示。后续可按 SBI/OpenSBI 或真实板卡抽象硬件层，并将驱动接口与设备模型解耦。
- **测试与性能**：已有功能测试、定向边界测试和有限稳定性测试，但没有自动化 CI、随机故障注入、系统化并发压力测试和性能基准；`make run` 默认只运行 `test_1`，测试切换依赖临时修改 `initcode.c`。后续可补充脚本化测试矩阵、内核态资源统计/泄漏检查、锁竞争压力测试和 7.5 节所述性能基准。

## 10. 实验报告与过程性材料

### 10.1 实验报告

- [Lab1 报告：机器启动](docs/lab-1.md)
- [Lab2 报告：内存管理初步](docs/lab-2.md)
- [Lab3 报告：中断异常初步](docs/lab-3.md)
- [Lab4 报告：第一个用户进程的诞生](docs/lab-4.md)
- [Lab5 报告：系统调用流程建立 + 用户态虚拟内存管理](docs/lab-5.md)
- [Lab6 报告：单进程走向多进程——进程调度与生命周期](docs/lab-6.md)
- [Lab7 报告：文件系统之磁盘管理](docs/lab-7.md)
- [Lab8 报告：文件系统之数据组织与层次结构](docs/lab-8.md)
- [Lab9 报告：文件系统之文件管理与全系统整合](docs/lab-9.md)

### 10.2 Spec、反思、提示词与自主测试

| 实验 | 前置Spec 副本 | Spec 提交模板 | 协作摘要 | 反思 | 自主测试 |
| --- | --- | --- | --- | --- | --- |
| Lab4 | [前置Spec.md](docs/lab-4需提交文件/前置Spec.md) | [Spec提交模板.md](docs/lab-4需提交文件/Spec提交模板.md) | [prompts.md](docs/lab-4需提交文件/prompts.md) | [reflection.md](docs/lab-4需提交文件/reflection.md) | [self-test.md](docs/lab-4需提交文件/tests/self-test.md) |
| Lab5 | [前置Spec.md](docs/lab-5需提交文件/前置Spec.md) | [Spec提交模板.md](docs/lab-5需提交文件/Spec提交模板.md) | [prompts.md](docs/lab-5需提交文件/prompts.md) | [reflection.md](docs/lab-5需提交文件/reflection.md) | [self-test.md](docs/lab-5需提交文件/tests/self-test.md) |
| Lab6 | [前置Spec.md](docs/lab-6需提交文件/前置Spec.md) | [Spec提交模板.md](docs/lab-6需提交文件/Spec提交模板.md) | [prompts.md](docs/lab-6需提交文件/prompts.md) | [reflection.md](docs/lab-6需提交文件/reflection.md) | [self-test.md](docs/lab-6需提交文件/tests/self-test.md) |
| Lab7 | [前置Spec.md](docs/lab-7需提交文件/前置Spec.md) | [Spec提交模板.md](docs/lab-7需提交文件/Spec提交模板.md) | [prompts.md](docs/lab-7需提交文件/prompts.md) | [reflection.md](docs/lab-7需提交文件/reflection.md) | [self-test.md](docs/lab-7需提交文件/tests/self-test.md) |
| Lab8 | [前置Spec.md](docs/lab-8需提交文件/前置Spec.md) | [Spec提交模板.md](docs/lab-8需提交文件/Spec提交模板.md) | [prompts.md](docs/lab-8需提交文件/prompts.md) | [reflection.md](docs/lab-8需提交文件/reflection.md) | [self-test.md](docs/lab-8需提交文件/tests/self-test.md) |
| Lab9 | [前置Spec.md](docs/lab-9需提交文件/前置Spec.md) | [Spec提交模板.md](docs/lab-9需提交文件/Spec提交模板.md) | [prompts.md](docs/lab-9需提交文件/prompts.md) | [reflection.md](docs/lab-9需提交文件/reflection.md) | [self-test.md](docs/lab-9需提交文件/tests/self-test.md) |

课程通用材料：[根目录前置Spec.md](前置Spec.md)、[Spec-Coding说明.md](Spec-Coding说明.md)、[Spec提交模板.md](Spec提交模板.md)、[CLAUDE.md](CLAUDE.md)。

### 10.3 测试日志、截图与 AI 记录

- Lab8 纯串口日志：[test-1.log](docs/lab-8-test-logs/test-1.log)、[test-2.log](docs/lab-8-test-logs/test-2.log)、[test-3.log](docs/lab-8-test-logs/test-3.log)、[test-4.log](docs/lab-8-test-logs/test-4.log)、[self-test.log](docs/lab-8-test-logs/self-test.log)。
- Lab9 纯串口日志：[test-1.log](docs/lab-9-test-logs/test-1.log)、[test-2.log](docs/lab-9-test-logs/test-2.log)、[test-3.log](docs/lab-9-test-logs/test-3.log)、[test-4.log](docs/lab-9-test-logs/test-4.log)、[self-test.log](docs/lab-9-test-logs/self-test.log)。
- Lab9 官方截图与自主测试截图：[official-test-1.png](docs/lab-9需提交文件/tests/official-test-1.png)、[official-test-2.png](docs/lab-9需提交文件/tests/official-test-2.png)、[official-test-3.png](docs/lab-9需提交文件/tests/official-test-3.png)、[official-test-4.png](docs/lab-9需提交文件/tests/official-test-4.png)、[self-test.png](docs/lab-9需提交文件/tests/self-test.png)。
- Lab4–Lab8 的截图、测试说明与提交材料分别位于 `docs/lab-4需提交文件/tests/`–`docs/lab-8需提交文件/tests/`，各 Lab 的报告通过相对链接引用。
- AI 使用记录：[Lab1–Lab3 大模型使用情况说明](docs/ai-usage-lab1-3.md)、[Lab4–Lab9 AI 使用台账](docs/ai-usage.md)；代表性提示词摘要见各 Lab 的 `prompts.md`，问题反思见各 Lab 的 `reflection.md`。
- 源码来源与增量贡献说明：[docs/SOURCE-ATTRIBUTION.md](docs/SOURCE-ATTRIBUTION.md)。

### 10.4 原始实验指导材料

- [Lab9 原始实验指导书](https://gitee.com/hui242435/huikernel/blob/lab-9/README.md)
- [ECNU OSLab 2026 教师仓库](https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task)

原指导书已经完整保留在 `lab-9` 分支，无需在 `master` 重复复制；`master` 默认展示本项目的总结性 `README.md`。

## 11. 基础版本、来源与增量贡献

### 11.1 课程体系与教师仓库

本项目基于华东师范大学 ECNU OSLab 2026 课程实验体系开发。教师仓库为：

- <https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task>

教师仓库按实验阶段提供 `lab1`–`lab9` 分支，本项目在本地保留了 `lab-1`–`lab-9` 的阶段性开发历史（本地分支名带连字符）；`lab-9` 分支包含 Lab1–Lab9 的累积成果。教师方提供的内容包括但不限于：

- 各阶段 `README.md` 实验指导书、`前置Spec.md`、Spec 提交模板、编码说明与参考图片；
- 分阶段源码骨架、公共类型与接口声明、部分硬件相关初始化和辅助函数；文档中明确提到的教师提供内容包括 `src/kernel/fs/virtio.c` 的 VirtIO 驱动基础、`mkfs` 初始磁盘布局与工具，以及 `src/kernel/proc/exec.c` 中 `load_segment`、`prepare_heap`、`prepare_stack` 等 helper；具体逐文件边界以教师各 Lab 分支为准；
- 官方测试程序与预期结果（`src/user/test_1.c`–`test_4.c`、Lab4–Lab9 阶段的专题测试与提交模板）。

教师提供的实验指导书、测试、类型定义、骨架和工具仍属于其原有来源，不纳入本项目原创贡献。教师仓库根 `LICENSE` 与本项目根 `LICENSE` 均为 GPL-2.0 文本（字节级一致，见第 13 节）。

每个源码、头文件、汇编、链接脚本及构建文件的来源、分类、项目增量与修改日期，统一记录在 [docs/SOURCE-ATTRIBUTION.md](docs/SOURCE-ATTRIBUTION.md)。其中 `2026-12-24` 是本次来源与许可声明维护日期；无法添加文件内注释的教师官方测试、用户运行库和部分配置文件在来源清单中逐文件登记，并明确其与竞赛逐位置标注要求仍需协调的边界。

### 11.2 本项目完成的增量

在上述基础版本上，本项目完成了：

- **课程 TODO 与核心实现**：Lab1–Lab9 各阶段的启动/锁/输出、物理内存与页表、Trap/时钟/UART/PLIC、用户进程与系统调用、虚拟内存/堆栈/mmap、多进程调度与生命周期、磁盘/Buffer Cache/bitmap、inode/多级索引/目录/路径、文件对象/设备/ELF/22 个系统调用等实现与模块整合；
- **系统整合与调试**：把各阶段独立验证的代码接入最终 `lab-9` 全系统，处理 `fs_init` 的首进程可睡眠上下文、标准 fd/cwd 初始化、进程文件资源回收、ELF 装载与进程文件系统资源接口等跨模块问题；
- **健壮性与缺陷修复**：修复 `scause` 截断、调度中断状态、内核拷贝用户栈扩页、Buffer Cache 自死锁/耗尽、bitmap 错误传播、inode 并发删除竞争、超长路径与越界 inode 编号、目录逻辑偏移、全局/进程 file 表耗尽副作用、父子目录 `nlink`、ELF 入口权限、用户 read/write 缓冲区检查，以及教师 `mkfs` 的 32 位偏移溢出和 `block_read` 误用 `write` 等；
- **测试与文档**：执行官方测试与自主边界测试，保存 Lab8/Lab9 真实串口日志与截图，撰写 Lab1–Lab9 实验报告、Spec 提交材料、反思、AI 台账与本文档。

整理前功能基线 `668ba74` 相对教师骨架的代码差异统计为 38 个文件、+4,434/−734 行（`git diff --numstat other/lab9..668ba74 -- src Makefile common.mk`），包含本地恢复/合入教师骨架与后续修复，不能等同于个人独立编写行数。

本轮在 27 个教师提供的代码/构建文件头补充来源声明，并在 35 个基于教师框架修改或实现的源码与头文件头补充来源、修改记录和 GPL-2.0 声明；官方用户程序、部分配置文件和教师原样辅助实现按保护边界仅在清单登记或在局部注释中标明范围。当前工作树相对 `other/lab9` 的 `src/`、`Makefile`、`common.mk` 差异为 62 个文件、+5,404/−734 行（包含上述全部注释，不代表新增功能代码）；整理后源码为 71 个文件、10,498 行（较 `668ba74` 增加 952 行注释，另 `Makefile`/`common.mk` 增加 18 行）。逐文件分类、上游路径、修改日期和例外说明见 [docs/SOURCE-ATTRIBUTION.md](docs/SOURCE-ATTRIBUTION.md)。

### 11.3 与 xv6 等开源项目的关系

仓库源码中未发现除教师指导书对 `.gdbinit.tmpl-riscv` 的说明外的 xv6 直接复制声明、版权头或整文件拷贝证据；`Makefile`/`mkfs`/内核目录结构带有课程自定义封装，课程推荐阅读 xv6 不构成代码复制证据。若教师骨架中的部分硬件/驱动代码参考了 xv6 或其他公开材料，其来源、用途和许可以教师仓库说明及作者核对为准，不纳入本项目原创贡献。后续如引入第三方代码，应在对应位置补充来源与许可说明后再纳入发布。

## 12. AI 辅助开发说明

本项目的 AI 协作分工、记录完整性与可核验范围如下，分工依据仓库记录与作者说明整理。

**Claude Code + DeepSeek-V4.1-Flash。** 作为主要编程代理客户端与主要模型，承担绝大部分新增代码的生成与实现，以及骨架整合、重构、调试、测试执行和文档整理。`docs/ai-usage.md` 按稳定编号记录了 Lab4–Lab9 与项目文档维护过程中的工具、模型、场景、修改、验证与提交关联（包括 `AI-20261219-03` 至 `AI-20261224-04`）；`docs/ai-usage-lab1-3.md` 概括说明 Lab1–Lab3 多数代码由大模型辅助撰写或生成，未逐条记录每次模型与对话。

**ChatGPT。** 据作者提供的实际工作方式及 Lab8/Lab9 既有披露，ChatGPT 对话端参与开发流程规划、技术设计讨论、前置Spec 决策建议、提示词设计、远程代码审查、问题定位、修复建议和阶段性完整性检查。

**项目作者。** 负责开发任务组织、工作流程安排、教师仓库与作业仓库管理、上下文提供、AI 工具协调、方案选择与提交管理。

AI 成果与交互记录见 [`docs/ai-usage-lab1-3.md`](docs/ai-usage-lab1-3.md)、[`docs/ai-usage.md`](docs/ai-usage.md)、各 Lab 的 [`prompts.md`](docs/lab-9需提交文件/prompts.md) 与 [`reflection.md`](docs/lab-9需提交文件/reflection.md)。

## 13. 开源许可与致谢

### 13.1 开源许可

- **源代码**：本项目沿用教师仓库的 GNU General Public License v2.0（GPL-2.0），详见 [LICENSE](LICENSE)。
- **项目文档**：除另有说明外，本项目有权许可的原创文档内容采用[知识共享署名—相同方式共享 4.0 国际许可协议（CC BY-SA 4.0）](https://creativecommons.org/licenses/by-sa/4.0/deed.zh-hans)发布，具体适用范围、署名信息及例外情况详见 [LICENSE-DOCS.md](LICENSE-DOCS.md)。
- **第三方材料**：教师提供的实验指导书、实验题目、Spec 模板、参考图片、源代码、测试程序及其他第三方材料保留其原有版权与许可，不因本项目的文档授权声明而改变。

### 13.2 致谢

感谢华东师范大学 ECNU OSLab 2026 课程教师与助教提供的实验体系、阶段框架、指导材料与测试；感谢 RISC-V GNU 工具链、QEMU、GNU Make、`xxd` 等开源工具，以及所有为本项目开发、审查、测试和文档提供帮助的工具与交流。项目中使用的课程基础代码和实验材料归其原作者所有。
