# HuiKernel 源码来源与增量贡献说明

本说明用于记录 HuiKernel 的教师基线与项目增量来源，并配合 GNU GPL-2.0 第 2(a) 条及操作系统设计赛来源标注要求。整理日期为 **2026-12-24**；本轮仅补充来源/修改注释与合规文档，不改变内核功能、算法、接口、汇编指令、链接布局或构建行为。

## 1. 项目与基础版本

- 作业仓库：<https://gitee.com/hui242435/huikernel>
- 教师仓库：<https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task>
- 本次整理前项目提交：`668ba74`（`master`）
- 课程实验最终功能及测试基线：`32bdf52`（`lab-9` 功能代码与之一致）
- 教师 Lab9 参考提交：`a5b97aa`（`other/lab9`）
- 本地教师远程名称：`other`（如 `git remote -v` 所示；其他环境可按实际远程名称替换）

| 阶段 | 教师仓库分支与提交 | 作业仓库阶段分支与提交 |
| --- | --- | --- |
| Lab1 | `other/lab1`（`00f7ec8`） | `lab-1`（`72f252f`） |
| Lab2 | `other/lab2`（`bf1c193`） | `lab-2`（`1e1115a`） |
| Lab3 | `other/lab3`（`2d60a4e`） | `lab-3`（`65baa22`） |
| Lab4 | `other/lab4`（`6f69f29`） | `lab-4`（`c0f16eb`） |
| Lab5 | `other/lab5`（`e16f0af`） | `lab-5`（`919d115`） |
| Lab6 | `other/lab6`（`fcc09b9`） | `lab-6`（`c4c1ae6`） |
| Lab7 | `other/lab7`（`495cfc1`） | `lab-7`（`616142e`） |
| Lab8 | `other/lab8`（`715ca73`） | `lab-8`（`5dd827d`） |
| Lab9 | `other/lab9`（`a5b97aa`） | `lab-9`（`07a157b`） |

主要开发方法：在各阶段教师框架、接口定义、驱动基础与官方测试之上完成 TODO、功能实现、整合与缺陷修复；后续阶段合入教师骨架时保留本地已验证实现。教师提供的完整驱动、用户运行库、官方测试、实验指导书及其他课程材料不纳入本项目原创贡献。

## 2. 许可与来源原则

- 源代码沿用原有 **GNU GPL-2.0**，见 [LICENSE](../LICENSE)；不因本轮文件级声明改变源代码许可。
- 原创文档采用 **CC BY-SA 4.0**，见 [LICENSE-DOCS.md](../LICENSE-DOCS.md) 与 [README 第 13 节](../README.md#13-开源许可与致谢)。
- 教师提供的实验指导书、任务说明、Spec 模板、参考图片、源代码、测试程序及其他第三方材料保留原有版权与许可，本项目不对其重新授权。
- 文件修改日期依据本地 Git 提交历史（提交作者日期，按 `YYYY-MM-DD` 记录）；`2026-12-24` 是本轮来源与许可声明维护日期，不是原始功能开发日期。
- 代码差异行数包含恢复/合入教师骨架、接口适配、修复及本轮来源注释，不能直接等同于独立原创代码量，也不能据此推导 AI 与人工各自贡献的精确行数。
- AI 工具及模型使用情况见 [README](../README.md)、[docs/ai-usage.md](ai-usage.md)、[docs/ai-usage-lab1-3.md](ai-usage-lab1-3.md) 及各 Lab 的 `prompts.md`；本说明不重复完整对话。

## 3. 文件级来源与修改清单

调查范围：`src/kernel/`、`src/user/`、`src/mkfs/`、`src/loader/`、`Makefile`、`common.mk`，以及随工程提供的调试/忽略配置文件，共 **77** 个受版本控制文件。分类规则见任务约定：A=教师直接提供且未功能性修改；B=基于教师骨架完成 TODO/功能；C=基于教师完整实现做修复或接口适配；D=项目新增且未继承教师文件；E=其他第三方或混合来源；F=无法准确确认。

| 分类 | 数量 | 说明 |
| --- | ---: | --- |
| A | 41 | 27 个教师代码/构建文件仅补文件头来源声明；11 个 `src/user/*` 与 3 个配置文件保持原样、仅在清单登记 |
| B | 27 | 基于教师骨架完成 TODO、补功能或实现文件 |
| C | 8 | 基于教师已有实现/定义进行修复、扩展或接口适配 |
| D | 0 | 本次 77 个调查文件均可在教师 Lab9 树中定位到路径 |
| E | 1 | `.gdbinit.tmpl-riscv`：教师 Lab9 README 说明为 xv6 自带调试配置，项目未修改 |
| F | 0 | 当前范围内未发现无法确认教师基线或项目修改历史的文件；边界说明见第 7 节 |
| **合计** | **77** | 源码与构建文件 73 个、调试/忽略配置 4 个 |

说明：A 类中 `src/kernel/arch/method.h`、`src/kernel/arch/mod.h`、`src/kernel/boot/entry.S` 与 `other/lab9` 存在教师后续版本/换行差异，本仓库沿用教师 `lab1`（`00f7ec8`）版本，不是项目功能修改；其余 A 类代码/构建文件在加注释前与 `other/lab9` 一致。

### 3.1 启动与体系结构

| 当前文件 | 上游来源及路径 | 分类 | 项目主要增量 | 修改日期或提交依据 |
| --- | --- | :---: | --- | --- |
| [`src/kernel/boot/entry.S`](../src/kernel/boot/entry.S) | `src/kernel/boot/entry.S` @ `other/lab1`（`00f7ec8`） | A | 教师 Lab1 版本；未修改功能；2026-12-24 仅补充来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/kernel/boot/start.c`](../src/kernel/boot/start.c) | `src/kernel/boot/start.c` @ `other/lab9`（`a5b97aa`），`Lab1` 起阶段性框架 | B | 完成 Lab1 启动流程，实现 Lab3 Trap 委托、MPIE 使能与时钟初始化。 | 2026-09-28（72f252f）；2026-10-26（54b459f）；2026-10-27（fc1ddee）；2026-12-24（本次注释） |
| [`src/kernel/arch/method.h`](../src/kernel/arch/method.h) | `src/kernel/arch/method.h` @ `other/lab1`（`00f7ec8`） | A | 教师 Lab1 版本（与 lab9 的差异来自后续教师版本，不是本组功能修改）；未修改功能；2026-12-24 仅补充来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/kernel/arch/mod.h`](../src/kernel/arch/mod.h) | `src/kernel/arch/mod.h` @ `other/lab1`（`00f7ec8`） | A | 教师 Lab1 版本；未修改功能；2026-12-24 仅补充来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/kernel/arch/type.h`](../src/kernel/arch/type.h) | `src/kernel/arch/type.h` @ `other/lab9`（`a5b97aa`），`Lab1` 起阶段性框架 | C | 补充 MSTATUS_MPIE 定义并完成 Lab3 阶段格式适配。 | 2026-10-26（54b459f）；2026-10-27（fc1ddee）；2026-12-24（本次注释） |
| [`src/kernel/main.c`](../src/kernel/main.c) | `src/kernel/main.c` @ `other/lab9`（`a5b97aa`），`Lab1` 起阶段性框架 | C | 完成双核启动与各阶段初始化接入/顺序调整。 | 2026-09-28（72f252f）；2026-10-10（1aed52f、e152cf8）；2026-10-12（1e1115a）；2026-10-26（54b459f）；2026-10-27（fc1ddee）；2026-12-01（bc45efe）；2026-12-20（8f89725、12cc8d6）；2026-12-21（78adbaa、e893729）；2026-12-24（本次注释） |

### 3.2 锁和基础库

| 当前文件 | 上游来源及路径 | 分类 | 项目主要增量 | 修改日期或提交依据 |
| --- | --- | :---: | --- | --- |
| [`src/kernel/lock/spinlock.c`](../src/kernel/lock/spinlock.c) | `src/kernel/lock/spinlock.c` @ `other/lab9`（`a5b97aa`），`Lab1` 起阶段性框架 | B | 实现自旋锁、持有检查与嵌套关中断保护。 | 2026-09-28（72f252f）；2026-12-24（本次注释） |
| [`src/kernel/lock/sleeplock.c`](../src/kernel/lock/sleeplock.c) | `src/kernel/lock/sleeplock.c` @ `other/lab9`（`a5b97aa`），`Lab6` 起阶段性框架 | B | 实现睡眠锁初始化、持有判断、获取、释放与唤醒同步。 | 2026-12-20（8f89725）；2026-12-21（8e7232a、bdae08c）；2026-12-24（本次注释） |
| [`src/kernel/lock/method.h`](../src/kernel/lock/method.h) | `src/kernel/lock/method.h` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/kernel/lock/mod.h`](../src/kernel/lock/mod.h) | `src/kernel/lock/mod.h` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/kernel/lock/type.h`](../src/kernel/lock/type.h) | `src/kernel/lock/type.h` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/kernel/lib/cpu.c`](../src/kernel/lib/cpu.c) | `src/kernel/lib/cpu.c` @ `other/lab9`（`a5b97aa`），`Lab1` 起阶段性框架 | C | 新增 myproc，修复关中断保护下的当前进程读取。 | 2026-10-10（e152cf8）；2026-12-01（bc45efe）；2026-12-21（8e7232a）；2026-12-24（本次注释） |
| [`src/kernel/lib/console.c`](../src/kernel/lib/console.c) | `src/kernel/lib/console.c` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/kernel/lib/print.c`](../src/kernel/lib/print.c) | `src/kernel/lib/print.c` @ `other/lab9`（`a5b97aa`），`Lab1` 起阶段性框架 | B | 实现 printf/assert、输出锁与格式化修正。 | 2026-09-28（72f252f）；2026-11-10（65baa22）；2026-12-19（685a4eb）；2026-12-23（a8ca084）；2026-12-24（本次注释） |
| [`src/kernel/lib/uart.c`](../src/kernel/lib/uart.c) | `src/kernel/lib/uart.c` @ `other/lab9`（`a5b97aa`），`Lab1` 起阶段性框架 | C | 适配 UART 中断回显，修复中断源识别与输出串行化。 | 2026-10-10（e152cf8）；2026-10-27（fc1ddee）；2026-11-10（65baa22）；2026-12-23（a8ca084）；2026-12-24（本次注释） |
| [`src/kernel/lib/utils.c`](../src/kernel/lib/utils.c) | `src/kernel/lib/utils.c` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/kernel/lib/method.h`](../src/kernel/lib/method.h) | `src/kernel/lib/method.h` @ `other/lab9`（`a5b97aa`），`Lab1` 起阶段性框架 | B | 补充 print_lock/print_unlock、myproc 等接口声明。 | 2026-10-10（e152cf8）；2026-11-10（65baa22）；2026-12-01（bc45efe）；2026-12-22（3e24ea5）；2026-12-23（a8ca084）；2026-12-24（本次注释） |
| [`src/kernel/lib/mod.h`](../src/kernel/lib/mod.h) | `src/kernel/lib/mod.h` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/kernel/lib/type.h`](../src/kernel/lib/type.h) | `src/kernel/lib/type.h` @ `other/lab9`（`a5b97aa`），`Lab1` 起阶段性框架 | C | 修正 IER 收发中断位定义，补充对齐宏与 CPU 字段。 | 2026-10-10（e152cf8）；2026-10-27（fc1ddee）；2026-12-01（bc45efe）；2026-12-23（a8ca084）；2026-12-24（本次注释） |

### 3.3 内存管理

| 当前文件 | 上游来源及路径 | 分类 | 项目主要增量 | 修改日期或提交依据 |
| --- | --- | :---: | --- | --- |
| [`src/kernel/mem/pmem.c`](../src/kernel/mem/pmem.c) | `src/kernel/mem/pmem.c` @ `other/lab9`（`a5b97aa`），`Lab2` 起阶段性框架 | B | 实现物理页初始化、分配、释放与双区域 pmem_stat。 | 2026-10-10（1aed52f、e152cf8）；2026-12-23（e6b5a56、a8ca084）；2026-12-24（本次注释） |
| [`src/kernel/mem/kvm.c`](../src/kernel/mem/kvm.c) | `src/kernel/mem/kvm.c` @ `other/lab9`（`a5b97aa`），`Lab2` 起阶段性框架 | B | 实现内核页表、用户页表工具、trampoline/内核栈/VirtIO 映射。 | 2026-10-10（1aed52f、e152cf8）；2026-12-19（685a4eb）；2026-12-21（bdae08c）；2026-12-22（8d65597）；2026-12-24（本次注释） |
| [`src/kernel/mem/uvm.c`](../src/kernel/mem/uvm.c) | `src/kernel/mem/uvm.c` @ `other/lab9`（`a5b97aa`），`Lab5` 起阶段性框架 | B | 实现用户/内核拷贝、堆栈扩展、mmap/munmap、页表复制与递归销毁等。 | 2026-12-20（12cc8d6、9dfc2fe）；2026-12-22（de42acf）；2026-12-23（a8ca084）；2026-12-24（本次注释） |
| [`src/kernel/mem/mmap.c`](../src/kernel/mem/mmap.c) | `src/kernel/mem/mmap.c` @ `other/lab9`（`a5b97aa`），`Lab5` 起阶段性框架 | B | 实现 mmap 节点池初始化、分配与释放。 | 2026-12-20（12cc8d6、9dfc2fe）；2026-12-24（本次注释） |
| [`src/kernel/mem/method.h`](../src/kernel/mem/method.h) | `src/kernel/mem/method.h` @ `other/lab9`（`a5b97aa`），`Lab2` 起阶段性框架 | C | 声明用户内存接口并修正 uvm_mmap 返回类型。 | 2026-10-10（e152cf8）；2026-12-20（12cc8d6、9dfc2fe）；2026-12-23（a8ca084）；2026-12-24（本次注释） |
| [`src/kernel/mem/mod.h`](../src/kernel/mem/mod.h) | `src/kernel/mem/mod.h` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/kernel/mem/type.h`](../src/kernel/mem/type.h) | `src/kernel/mem/type.h` @ `other/lab9`（`a5b97aa`），`Lab2` 起阶段性框架 | B | 补充物理内存类型、地址布局与区域声明。 | 2026-10-10（1aed52f、e152cf8）；2026-12-01（bc45efe）；2026-12-20（9dfc2fe）；2026-12-24（本次注释） |

### 3.4 中断与异常

| 当前文件 | 上游来源及路径 | 分类 | 项目主要增量 | 修改日期或提交依据 |
| --- | --- | :---: | --- | --- |
| [`src/kernel/trap/trap.S`](../src/kernel/trap/trap.S) | `src/kernel/trap/trap.S` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/kernel/trap/trampoline.S`](../src/kernel/trap/trampoline.S) | `src/kernel/trap/trampoline.S` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/kernel/trap/trap_kernel.c`](../src/kernel/trap/trap_kernel.c) | `src/kernel/trap/trap_kernel.c` @ `other/lab9`（`a5b97aa`），`Lab3` 起阶段性框架 | B | 实现内核 Trap 分发、PLIC/时钟/VirtIO 中断与跨调度现场恢复。 | 2026-10-26（54b459f）；2026-10-27（fc1ddee）；2026-12-01（bc45efe）；2026-12-19（685a4eb）；2026-12-20（61b1f1d）；2026-12-21（bdae08c）；2026-12-22（8d65597）；2026-12-24（本次注释） |
| [`src/kernel/trap/trap_user.c`](../src/kernel/trap/trap_user.c) | `src/kernel/trap/trap_user.c` @ `other/lab9`（`a5b97aa`），`Lab4` 起阶段性框架 | B | 实现用户态 Trap/返回、系统调用分发与缺页栈扩展。 | 2026-12-01（bc45efe）；2026-12-19（685a4eb）；2026-12-20（12cc8d6、61b1f1d）；2026-12-24（本次注释） |
| [`src/kernel/trap/timer.c`](../src/kernel/trap/timer.c) | `src/kernel/trap/timer.c` @ `other/lab9`（`a5b97aa`），`Lab3` 起阶段性框架 | B | 实现 M-mode 时钟与 S-mode ticks、timer_wait 睡眠等待。 | 2026-10-26（54b459f）；2026-10-27（fc1ddee）；2026-12-20（8f89725）；2026-12-21（bdae08c）；2026-12-24（本次注释） |
| [`src/kernel/trap/plic.c`](../src/kernel/trap/plic.c) | `src/kernel/trap/plic.c` @ `other/lab9`（`a5b97aa`），`Lab3` 起阶段性框架 | C | 实现 PLIC UART 中断支持并扩展 VirtIO 中断。 | 2026-10-26（54b459f）；2026-12-22（8d65597）；2026-12-24（本次注释） |
| [`src/kernel/trap/method.h`](../src/kernel/trap/method.h) | `src/kernel/trap/method.h` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/kernel/trap/mod.h`](../src/kernel/trap/mod.h) | `src/kernel/trap/mod.h` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/kernel/trap/type.h`](../src/kernel/trap/type.h) | `src/kernel/trap/type.h` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |

### 3.5 进程管理

| 当前文件 | 上游来源及路径 | 分类 | 项目主要增量 | 修改日期或提交依据 |
| --- | --- | :---: | --- | --- |
| [`src/kernel/proc/proc.c`](../src/kernel/proc/proc.c) | `src/kernel/proc/proc.c` @ `other/lab9`（`a5b97aa`），`Lab4` 起阶段性框架 | B | 实现进程调度、生命周期、资源继承、文件资源与 exec 接口适配。 | 2026-12-01（bc45efe）；2026-12-19（685a4eb）；2026-12-20（8f89725、12cc8d6）；2026-12-21（8e7232a、bdae08c）；2026-12-22（8d65597）；2026-12-23（962e73a、c87e72c）；2026-12-24（本次注释） |
| [`src/kernel/proc/exec.c`](../src/kernel/proc/exec.c) | `src/kernel/proc/exec.c` @ `other/lab9`（`a5b97aa`），`Lab9` 起阶段性框架 | B | 实现 proc_exec 提交式 ELF 装载、入口范围/权限检查与提交替换；保留教师装载辅助函数。 | 2026-12-23（35612e3、962e73a、a8ca084）；2026-12-24（本次注释） |
| [`src/kernel/proc/swtch.S`](../src/kernel/proc/swtch.S) | `src/kernel/proc/swtch.S` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/kernel/proc/method.h`](../src/kernel/proc/method.h) | `src/kernel/proc/method.h` @ `other/lab9`（`a5b97aa`），`Lab4` 起阶段性框架 | B | 补充进程初始化及 proc_set_name 声明。 | 2026-12-01（bc45efe）；2026-12-20（8f89725）；2026-12-23（962e73a、a8ca084）；2026-12-24（本次注释） |
| [`src/kernel/proc/mod.h`](../src/kernel/proc/mod.h) | `src/kernel/proc/mod.h` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/kernel/proc/type.h`](../src/kernel/proc/type.h) | `src/kernel/proc/type.h` @ `other/lab9`（`a5b97aa`），`Lab4` 起阶段性框架 | B | 扩展进程 PCB、文件资源、堆基址与上下文相关字段。 | 2026-12-01（bc45efe）；2026-12-20（8f89725、12cc8d6、9dfc2fe）；2026-12-23（a8ca084）；2026-12-24（本次注释） |

### 3.6 系统调用

| 当前文件 | 上游来源及路径 | 分类 | 项目主要增量 | 修改日期或提交依据 |
| --- | --- | :---: | --- | --- |
| [`src/kernel/syscall/syscall.c`](../src/kernel/syscall/syscall.c) | `src/kernel/syscall/syscall.c` @ `other/lab9`（`a5b97aa`），`Lab5` 起阶段性框架 | B | 实现系统调用分发、参数读取、分发表与 tf 返回值刷新。 | 2026-12-20（8f89725、9dfc2fe）；2026-12-22（8d65597）；2026-12-23（8ffe6ac、962e73a、e6b5a56、a8ca084）；2026-12-24（本次注释） |
| [`src/kernel/syscall/sysfunc.c`](../src/kernel/syscall/sysfunc.c) | `src/kernel/syscall/sysfunc.c` @ `other/lab9`（`a5b97aa`），`Lab5` 起阶段性框架 | B | 实现 22 个系统调用服务、用户地址检查与失败回滚。 | 2026-12-20（8f89725、12cc8d6、9dfc2fe）；2026-12-21（78adbaa、bdae08c）；2026-12-22（feef6b0、de42acf、8d65597）；2026-12-23（32bdf52、8ffe6ac、35612e3、962e73a、a8ca084）；2026-12-24（本次注释） |
| [`src/kernel/syscall/method.h`](../src/kernel/syscall/method.h) | `src/kernel/syscall/method.h` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/kernel/syscall/mod.h`](../src/kernel/syscall/mod.h) | `src/kernel/syscall/mod.h` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/kernel/syscall/type.h`](../src/kernel/syscall/type.h) | `src/kernel/syscall/type.h` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |

### 3.7 文件系统

| 当前文件 | 上游来源及路径 | 分类 | 项目主要增量 | 修改日期或提交依据 |
| --- | --- | :---: | --- | --- |
| [`src/kernel/fs/fs.c`](../src/kernel/fs/fs.c) | `src/kernel/fs/fs.c` @ `other/lab9`（`a5b97aa`），`Lab7` 起阶段性框架 | B | 实现超级块读取校验、file 对象生命周期、设备分发及文件资源接口。 | 2026-12-21（78adbaa）；2026-12-22（8eb8a27、de42acf、8d65597）；2026-12-23（7d9b052、c87e72c、e6b5a56、a8ca084）；2026-12-24（本次注释） |
| [`src/kernel/fs/inode.c`](../src/kernel/fs/inode.c) | `src/kernel/fs/inode.c` @ `other/lab9`（`a5b97aa`），`Lab8` 起阶段性框架 | B | 实现 inode 缓存、间接索引、生命周期与数据读写，并修复并发删除/编号复用。 | 2026-12-22（8eb8a27、3e24ea5）；2026-12-23（4097cec）；2026-12-24（本次注释） |
| [`src/kernel/fs/dentry.c`](../src/kernel/fs/dentry.c) | `src/kernel/fs/dentry.c` @ `other/lab9`（`a5b97aa`），`Lab8` 起阶段性框架 | B | 实现目录项与路径解析、相对路径、硬链接、目录逻辑偏移及父子目录 nlink 等。 | 2026-12-22（2d1735c、3e24ea5）；2026-12-23（32bdf52、7d9b052、2247c04、e6b5a56、a8ca084、4097cec）；2026-12-24（本次注释） |
| [`src/kernel/fs/bitmap.c`](../src/kernel/fs/bitmap.c) | `src/kernel/fs/bitmap.c` @ `other/lab9`（`a5b97aa`），`Lab7` 起阶段性框架 | B | 实现 bitmap 跨块分配、释放、打印、三态错误传播与 buffer 失败路径。 | 2026-12-21（78adbaa）；2026-12-22（feef6b0、de42acf、8d65597）；2026-12-24（本次注释） |
| [`src/kernel/fs/buf.c`](../src/kernel/fs/buf.c) | `src/kernel/fs/buf.c` @ `other/lab9`（`a5b97aa`），`Lab7` 起阶段性框架 | B | 实现 Buffer Cache、active/inactive LRU、磁盘读写与耗尽/自死锁防护。 | 2026-12-21（78adbaa）；2026-12-22（feef6b0、de42acf、8d65597）；2026-12-24（本次注释） |
| [`src/kernel/fs/device.c`](../src/kernel/fs/device.c) | `src/kernel/fs/device.c` @ `other/lab9`（`a5b97aa`），`Lab9` 起阶段性框架 | B | 实现设备表初始化、/dev 节点、打开检查、读写分发及边界校验；保留教师设备回调。 | 2026-12-23（2247c04、e6b5a56、a8ca084）；2026-12-24（本次注释） |
| [`src/kernel/fs/virtio.c`](../src/kernel/fs/virtio.c) | `src/kernel/fs/virtio.c` @ `other/lab9`（`a5b97aa`） | A | 教师 Lab7 提供的 VirtIO 驱动基础；未修改功能；2026-12-24 仅补充来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/kernel/fs/method.h`](../src/kernel/fs/method.h) | `src/kernel/fs/method.h` @ `other/lab9`（`a5b97aa`），`Lab7` 起阶段性框架 | B | 补充 buffer/bitmap 失败接口、目录连续读与逻辑大小声明。 | 2026-12-21（78adbaa）；2026-12-22（3e24ea5、feef6b0、de42acf）；2026-12-23（7d9b052、a8ca084）；2026-12-24（本次注释） |
| [`src/kernel/fs/mod.h`](../src/kernel/fs/mod.h) | `src/kernel/fs/mod.h` @ `other/lab9`（`a5b97aa`），`Lab7` 起阶段性框架 | B | 补充内存与进程模块依赖头文件。 | 2026-12-21（78adbaa）；2026-12-22（8d65597）；2026-12-24（本次注释） |
| [`src/kernel/fs/type.h`](../src/kernel/fs/type.h) | `src/kernel/fs/type.h` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |

### 3.8 用户程序

| 当前文件 | 上游来源及路径 | 分类 | 项目主要增量 | 修改日期或提交依据 |
| --- | --- | :---: | --- | --- |
| [`src/user/help.c`](../src/user/help.c) | `src/user/help.c` @ `other/lab9`（`a5b97aa`） | A | 教师提供的用户运行库、启动入口或官方测试；本组保持原样；仅在清单登记（按课程保护要求未加文件内注释）。 | 未修改（仅清单登记） |
| [`src/user/help.h`](../src/user/help.h) | `src/user/help.h` @ `other/lab9`（`a5b97aa`） | A | 教师提供的用户运行库、启动入口或官方测试；本组保持原样；仅在清单登记（按课程保护要求未加文件内注释）。 | 未修改（仅清单登记） |
| [`src/user/initcode.c`](../src/user/initcode.c) | `src/user/initcode.c` @ `other/lab9`（`a5b97aa`） | A | 教师提供的用户运行库、启动入口或官方测试；本组保持原样；仅在清单登记（按课程保护要求未加文件内注释）。 | 未修改（仅清单登记） |
| [`src/user/sys.h`](../src/user/sys.h) | `src/user/sys.h` @ `other/lab9`（`a5b97aa`） | A | 教师提供的用户运行库、启动入口或官方测试；本组保持原样；仅在清单登记（按课程保护要求未加文件内注释）。 | 未修改（仅清单登记） |
| [`src/user/syscall.c`](../src/user/syscall.c) | `src/user/syscall.c` @ `other/lab9`（`a5b97aa`） | A | 教师提供的用户运行库、启动入口或官方测试；本组保持原样；仅在清单登记（按课程保护要求未加文件内注释）。 | 未修改（仅清单登记） |
| [`src/user/syscall_arch.h`](../src/user/syscall_arch.h) | `src/user/syscall_arch.h` @ `other/lab9`（`a5b97aa`） | A | 教师提供的用户运行库、启动入口或官方测试；本组保持原样；仅在清单登记（按课程保护要求未加文件内注释）。 | 未修改（仅清单登记） |
| [`src/user/syscall_num.h`](../src/user/syscall_num.h) | `src/user/syscall_num.h` @ `other/lab9`（`a5b97aa`） | A | 教师提供的用户运行库、启动入口或官方测试；本组保持原样；仅在清单登记（按课程保护要求未加文件内注释）。 | 未修改（仅清单登记） |
| [`src/user/test_1.c`](../src/user/test_1.c) | `src/user/test_1.c` @ `other/lab9`（`a5b97aa`） | A | 教师提供的用户运行库、启动入口或官方测试；本组保持原样；仅在清单登记（按课程保护要求未加文件内注释）。 | 未修改（仅清单登记） |
| [`src/user/test_2.c`](../src/user/test_2.c) | `src/user/test_2.c` @ `other/lab9`（`a5b97aa`） | A | 教师提供的用户运行库、启动入口或官方测试；本组保持原样；仅在清单登记（按课程保护要求未加文件内注释）。 | 未修改（仅清单登记） |
| [`src/user/test_3.c`](../src/user/test_3.c) | `src/user/test_3.c` @ `other/lab9`（`a5b97aa`） | A | 教师提供的用户运行库、启动入口或官方测试；本组保持原样；仅在清单登记（按课程保护要求未加文件内注释）。 | 未修改（仅清单登记） |
| [`src/user/test_4.c`](../src/user/test_4.c) | `src/user/test_4.c` @ `other/lab9`（`a5b97aa`） | A | 教师提供的用户运行库、启动入口或官方测试；本组保持原样；仅在清单登记（按课程保护要求未加文件内注释）。 | 未修改（仅清单登记） |

### 3.9 mkfs 与链接脚本

| 当前文件 | 上游来源及路径 | 分类 | 项目主要增量 | 修改日期或提交依据 |
| --- | --- | :---: | --- | --- |
| [`src/mkfs/mkfs.c`](../src/mkfs/mkfs.c) | `src/mkfs/mkfs.c` @ `other/lab9`（`a5b97aa`），`Lab7` 起阶段性框架 | C | 修复 32 位偏移溢出与 block_read 误用 write，保留教师镜像工具主体。 | 2026-12-21（78adbaa）；2026-12-22（3e24ea5、ceb3248、434d5f7）；2026-12-23（a8ca084）；2026-12-24（本次注释） |
| [`src/mkfs/mkfs.h`](../src/mkfs/mkfs.h) | `src/mkfs/mkfs.h` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/loader/kernel.ld`](../src/loader/kernel.ld) | `src/loader/kernel.ld` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`src/loader/user.ld`](../src/loader/user.ld) | `src/loader/user.ld` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |

### 3.10 构建配置及其他相关文件

| 当前文件 | 上游来源及路径 | 分类 | 项目主要增量 | 修改日期或提交依据 |
| --- | --- | :---: | --- | --- |
| [`Makefile`](../Makefile) | `Makefile` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`common.mk`](../common.mk) | `common.mk` @ `other/lab9`（`a5b97aa`） | A | 教师提供；未修改功能；2026-12-24 仅补充文件头来源声明。 | 2026-12-24（本次来源声明；无功能修改） |
| [`.gdbinit.tmpl-riscv`](../.gdbinit.tmpl-riscv) | `.gdbinit.tmpl-riscv` @ `other/lab9`（`a5b97aa`） | E | 教师仓库 README 说明其为 xv6 自带的调试配置；本项目未修改，仅清单登记。 | 未修改（仅清单登记） |
| [`registers.xml`](../registers.xml) | `registers.xml` @ `other/lab9`（`a5b97aa`） | A | 教师提供；本项目未修改功能；仅清单登记。 | 未修改（仅清单登记） |
| [`.vscode/launch.json`](../.vscode/launch.json) | `.vscode/launch.json` @ `other/lab9`（`a5b97aa`） | A | 教师提供；本项目未修改功能；仅清单登记。 | 未修改（仅清单登记） |
| [`.gitignore`](../.gitignore) | `.gitignore` @ `other/lab9`（`a5b97aa`） | A | 教师提供；本项目未修改功能；仅清单登记。 | 未修改（仅清单登记） |

## 4. 具有代表性的增量贡献

- **完整 `scause` 与异常表边界**：修正 `scause & 0xf` 截断，使用完整原因码并检查异常信息表下标（`61b1f1d`）。
- **多核调度轮转与中断状态**：每 CPU `sched_next` 轮转起点、调度切出保存/恢复 `origin`、`myproc` 关中断保护与 `wait_lk` 锁序修复（`bdae08c`、`8e7232a`）。
- **用户栈按需扩展与内核拷贝协作**：`uvm_ustack_grow`、`uvm_copy_pte` 及边界/失败路径修复（`12cc8d6`、`de42acf`）。
- **磁盘镜像工具修复**：`mkfs` 32 位偏移溢出与 `block_read` 误用 `write` 修复（`434d5f7`、`ceb3248`）。
- **Buffer Cache 与 bitmap**：同进程自死锁检测、耗尽返回 `NULL`、bitmap 三态错误传播（`de42acf`、`feef6b0`）。
- **inode 并发删除与编号复用**：处理删除窗口中的重复缓存判定、等待并复用槽位（`4097cec`）。
- **文件对象与 fd 耗尽副作用**：目录连续读偏移、全局 file 表预留及进程 fd 表 `find_free_fd` 预检查，避免 CREATE 失败残留文件（`7d9b052`、`32bdf52`）。
- **ELF 提交式替换与入口校验**：新 trapframe/新页表、唯一提交点、入口地址范围及 `PTE_U`/`PTE_X` 检查、用户缓冲区权限检查（`962e73a`、`35612e3`）。

## 5. 未修改的教师材料与第三方内容

- 教师完整提供的官方测试与用户运行库：`src/user/help.c`、`help.h`、`initcode.c`、`sys.h`、`syscall.c`、`syscall_arch.h`、`syscall_num.h`、`test_1.c`–`test_4.c`；按课程保护要求未在本轮添加文件内注释，仅在清单登记。
- 教师完整提供的驱动与辅助实现：`src/kernel/fs/virtio.c`、`src/kernel/lib/console.c`、`src/kernel/lib/utils.c`、`src/kernel/proc/exec.c` 中的 `load_segment`/`prepare_heap`/`prepare_stack`、`src/kernel/fs/device.c` 的六个设备回调、`src/kernel/fs/dentry.c` 的 `dentry_print`/`get_element`、`src/kernel/fs/inode.c` 的 `free_data_blocks` 外层遍历等。部分文件同时包含本组实现，已在文件头和局部注释中区分范围。
- 教师课程文档与材料：教师仓库及作业仓库 `lab-9` 保留的原始实验指导书、任务说明、Spec 模板、编码说明、参考图片、辅助资料与官方测试程序；相关文档不作为本项目原创内容重新授权，本轮未修改既有实验报告、Spec、reflection、prompts、日志和截图。
- `.gdbinit.tmpl-riscv` 在教师 Lab9 README 中被说明为 xv6 自带调试配置；项目中未发现其独立版权/许可头，未推测额外第三方作者或许可，仅保留教师提供版本与本清单说明。

## 6. AI 辅助开发说明

- **Claude Code + DeepSeek-V4.1-Flash**：承担绝大部分内核与用户态新增代码实现、骨架整合、重构、调试、测试执行、报告与文档整理；本轮承担文件级来源调查、Git 历史核对、来源注释补充、来源清单建立与验证。详细记录见 [docs/ai-usage.md](ai-usage.md)（包含本轮新增记录）及 [docs/ai-usage-lab1-3.md](ai-usage-lab1-3.md)。
- **ChatGPT 对话端**：据项目作者说明及既有 Lab8/Lab9 披露，用于开发流程规划、技术设计讨论、前置 Spec 决策建议、提示词设计、远程代码审查、问题定位、修复建议、阶段性完整性检查及本轮授权/许可要求分析；具体模型版本与逐条原始对话未完整归档，本清单不虚构未提供的对话。
- **项目作者（惠子谋）**：负责任务组织、开发流程与阶段划分、仓库/提交管理、上下文提供、AI 工具协调、方案选择与提交授权，并对本轮文件级来源标注范围及 2026-12-24 声明维护进行确认。

## 7. 来源核查边界

- 来源核对依据本地 Git 提交历史、`git log --follow`、`git blame`、教师 `other/lab1`–`other/lab9` 分支树及项目 `lab-1`–`lab-9`/`master` 历史；本地未保存的编辑过程或仓库外交流记录无法仅凭 Git 还原。
- 日期采用可核实的 Git 提交作者日期；多个提交同日时合并为同一日期，可能早于或不同于实际手工编辑时刻。`2026-12-24` 只表示本轮来源/修改声明维护。
- 教师 `lab1`–`lab9` 分支可能不包含教师仓库的全部历史或各文件最初上游来源；教师提供的课程模板自身若还有其他上游，本仓库没有独立证据时只标注教师仓库来源，不推测未知作者或额外许可。
- `src/user/*` 与 4 个调试/忽略配置文件按课程保护/非源码构建文件处理，未在文件内添加来源注释，仅在清单登记；这与竞赛“对应位置标注”要求之间的最终协调方式仍需按赛事正式细则确认，本清单不宣称已完成赛事官方合规认证或法律审查。

## 8. 本轮注释整理验证

- **注释外字节不变**：以 `668ba74` 的原始字节为基准，按实际插入位置逆向移除 62 个文件的文件头声明和 4 个混合来源文件的局部注释后，逐字节比较全部一致；未通过统一换行/编码归一化或全文件格式化掩盖差异。
- **构建**：在独立临时副本中分别对 `668ba74` 和整理后工作树执行 `make clean && make build`，两者均使用原工具链、`-Wall -Werror` 和原 Makefile/链接脚本，构建成功；正式仓库未被构建产物污染。
- **预处理比较**：用相同工具链参数对全部 C、头和预处理汇编文件做 `-E -P` 比较；除 `src/mkfs/mkfs.c` 因文件头增加 19 行使 libc `assert` 展开的文件名/行号诊断从 `204` 变为 `223` 外，其余预处理输出一致。该差异是注释导致的诊断行号变化，不涉及业务表达式、常量或宏行为；未插入 `#line` 或类似改变预处理语义的指令。
- **二进制与镜像比较**：同一路径顺序重建基线与整理后版本，生成的 `target/mkfs/disk.img` 字节一致；去除 DWARF 调试信息后的内核和用户 ELF 哈希一致，未剥离内核 ELF 的差异仅来自源码行号/调试信息。
- **QEMU 回归**：在包含整理后实际工作树修改的独立临时副本中运行默认 `test_1`、`test_2`、`test_3`、`test_4` 和既有 fd 耗尽自主测试 `test_fd_full.c`；五项均输出 `======== test sucess ========`、无 panic/assert，`.log` 内容去除启动前缀与 QEMU 退出提示后与 `docs/lab-9-test-logs/` 留证一致（`self-test` 含 `FD_FULL_TEST_PASS`）。正式仓库的 `src/user/initcode.c` 和官方测试源码未被改写。

---

本说明与仓库根目录 [LICENSE](../LICENSE)、[LICENSE-DOCS.md](../LICENSE-DOCS.md)、[README.md](../README.md) 配合使用；文件头声明与本清单不一致时，以对应 Git 提交、许可证原文及有权限权利人的说明为准。
