# Lab4 前置 Spec（学生版，C 框架）

本文件供两人小组与 AI 共同使用。先读本分支 `README.md` 和课堂讲义，再读第 1、2 节；只填写第 3 节的 D1–D3，按第 6 节分阶段实现，按第 4、5 节验收。提交材料仍以 `Spec提交模板.md` 为准，不增加提交项。

## 1. 实验目标

在 lab3 的内核上创建并运行第一个用户态进程 `proczero`。用户程序通过 `ecall` 请求内核服务，内核输出 `proczero: hello world` 后安全返回用户态。还要确认用户态下的时钟中断与 UART 输入能够响应。

本实验只关注一个用户进程，不要求实现 `fork`、进程数组调度或完整文件系统。

**开始本实验前：**老师分支中的前序 TODO 不代表 Lab0–3 已经完成。先把本组已经验收通过的 Lab0–3 代码合入当前分支，并至少回归上一实验的关键测试；确认前序功能正常后，再把本文件交给 AI 处理 Lab4。不要让 AI 在一次对话中同时重做 Lab0–4。

## 2. 已有框架与不可改变的事实

下表中未以 `src/` 开头的源码路径，均相对本分支的 `src/kernel/`。

| 位置 | 作用 |
|---|---|
| `src/kernel/proc/proc.c` | 创建 `proczero`；`proc_make_first()` 是本实验的进程入口 |
| `src/kernel/trap/trampoline.S` | `user_vector` 保存用户寄存器；`user_return` 恢复寄存器并执行 `sret` |
| `src/kernel/trap/trap_user.c` | 处理从用户态进入内核的 trap，最后进入 `trap_user_return()` |
| `src/kernel/mem/kvm.c` | 内核页表需要映射 trampoline 和进程内核栈 |
| `proc_t` | PCB；至少含用户页表 `pgtbl`、trapframe 指针 `tf`、内核栈 `kstack`、内核上下文 `ctx` |

- 用户程序从 `USER_BASE` 处运行；用户栈向低地址增长，堆向高地址增长。`initcode.h` 数组来自 Makefile 对链接产物执行 `objcopy -O binary` 后的裸二进制，并非 ELF 文件；本实验直接复制镜像，不解析 ELF 头。
- `TRAMPOLINE` 在用户/内核页表中映射到同一跳板页；`TRAPFRAME` 保存用户寄存器与返回现场，同时保存 trampoline 进入内核所需的内核页表、内核栈、trap 入口等信息。
- RISC-V 系统调用号放在 `a7`，参数/返回值使用 `a0` 等参数寄存器。
- `ecall` 触发同步异常时，硬件保存的是该指令的地址；如何调整保存的返回 PC 是 D1 要解释的内容。

**阅读依据：**本文是 C 框架的实验增量说明，不是独立于项目的完整实现需求。让 AI 同时阅读本分支 README、头文件、相关源码和测试；骨架中的空函数或临时 `return 0` 不代表正确行为。除本文明确说明的更正外，若材料与真实接口冲突，先记录冲突并向助教确认，不自行改测试或改用其他项目的接口。

### 2.1 关键接口约定

以下是框架要求，不需要重新设计。PCB 是记录进程资源的控制块；trapframe 是保存用户寄存器现场的结构；trampoline 是切换用户态与内核态时执行的跳板代码。

| 接口/对象 | 调用前与调用后的约定 |
|---|---|
| `proc_pgtbl_init(uint64 trapframe)` | 输入已分配的 trapframe 物理页地址，返回含 `TRAPFRAME`、`TRAMPOLINE` 固定映射的用户页表；用户代码页和栈由首进程创建流程另外准备 |
| `proc_make_first()` | 为首进程准备用户代码/数据、用户栈、trapframe、内核栈和首次切换入口；此时尚不是多进程调度 |
| `trap_user_handler()` | 根据 trap 原因区分系统调用与中断；不能对所有原因采用同一种返回 PC 处理 |
| `trap_user_return()` | 准备用户返回现场及下一次进入内核所需信息；`stvec` 使用 `TRAMPOLINE + (user_vector - trampoline)`，返回入口使用 `TRAMPOLINE + (user_return - trampoline)`，以保证切换页表后仍能执行跳板；传入 `TRAPFRAME` 与用户页表的 SATP 值 |
| `TRAMPOLINE` / `TRAPFRAME` | 前者是代码页，后者是现场数据页；按框架使用 supervisor 权限，不能因为放在用户页表中就一律加 `PTE_U`；内核栈只需映射在内核页表 |
| `user_vector` / `sscratch` | 入口首先用 `csrrw a0, sscratch, a0` 取得 `TRAPFRAME` 基址并暂存用户 `a0`，之后才保存其他寄存器和原用户 `a0`；不能先覆盖尚未保存的用户寄存器 |
| `ctx` / trapframe | `swtch` 的 `ctx` 保存内核执行流所需的被调用者保存寄存器；U/S 往返使用 trapframe。进程在系统调用中仍是同一进程，只是运行在 S-mode |

### 2.2 先分清两条执行路径

这张图只标出首次进入和之后往返的区别；各节点的职责由你在 D2、D3 中解释。

```text
首次：创建首进程 → 首次上下文切换 → trap_user_return → 用户程序
之后：用户程序 → ecall/中断 → 用户 trap 处理 → 返回用户程序
          用户栈：用户程序使用；内核栈：进入内核后使用
```

本实验不实现 ELF 文件加载、fork 或调度器。`trampoline.S` 已有保存/恢复流程，先读懂它与 C 代码的连接，不重写寄存器布局。

## 3. 小组需要补全的 Spec 决策

只修改本节的六个“学生填写”区域，保留问题和其他章节。每题可用 3–6 条短句、小表或箭头图作答，不设字数下限；复杂问题按下面子问题分点写，不必凑成一大段。写清处理条件、结果和理由，并在第二个填写区选一个相关失败现象及验证方法；无需每个子问题另做一份测试。

### D1：`ecall` 返回位置

**问题：**

1. 如何从 trap 原因判断这是用户态 `ecall`？
2. 保存的用户 PC（`tf->user_to_kern_epc`）应在何时、怎样更新？解释不更新的后果。
3. 给出一个不能照搬这种 PC 更新规则的中断或异常情形。

**本组决策（学生填写）：**

> 1. 读 `scause`：最高位（bit 63）为 0（同步异常）且完整原因码为 8（即 `scause == 8`），即 U-mode `ecall`；不能截取低 4 位，避免如 24 等编号被误判。
> 2. 进入 `trap_user_handler` 后先把 `r_sepc()` 记入 `tf->user_to_kern_epc`；仅在这个 ecall 分支将其 `+4` 一次，`trap_user_return` 只把它写入 `sepc`，不再修改。不更新则 `sret` 返回同一条 `ecall`，反复触发同一系统调用。
> 3. 例如用户态时钟/UART 中断（`scause` 最高位为 1，完整原因码为 1/9）或页故障：必须按原 PC 继续或按异常处理，不能照搬 `+4`，否则会跳过用户指令或掩盖异常。

**理由、失败现象与验证方法（学生填写）：**

> 理由：`ecall` 是同步异常，`sepc` 指向该 4 字节指令，返回需越过它；中断/页故障应恢复原 PC。
> 失败现象：忘记 `+4` 时返回后重复执行同一 `ecall`，终端会不断打印 `proczero: hello world`；重复 `+4` 则可能跳过第二次调用或触发非法取指。
> 验证：官方测试一（`make clean && make run`）应恰好输出两行 `proczero: hello world` 后不再重复；可用连续多次 `SYS_helloworld` 的自主测试确认每次只前进一次。

### D2：U→S→U 的最小流程

**问题：**

1. 按顺序写出 `ecall`、`user_vector`、C handler、`trap_user_return`、`user_return`、`sret`。
2. 为每个节点写一句职责，并标明哪里保存、哪里恢复用户现场。
3. 举一个保存或恢复出错时可能观察到的现象。

**本组决策（学生填写）：**

> 顺序：`ecall` → `user_vector` → `trap_user_handler` → `trap_user_return` → `user_return` → `sret`。
> - `ecall`：`a7` 携带调用号；硬件保存 `sepc/scause/sstatus` 并跳 `stvec`，不保存通用寄存器、不换栈和页表。
> - `user_vector`：`csrrw a0, sscratch, a0` 取得 `TRAPFRAME` 并暂存用户 `a0`；将用户通用寄存器保存到 trapframe；载入内核栈顶、hartid、`trap_user_handler`、内核 `satp`，切内核页表后跳转（保存现场）。
> - `trap_user_handler`：记录 `sepc` 到 `tf->user_to_kern_epc`，把 `stvec` 改为 `kernel_vector`；按 `scause` 处理 ecall 或中断，最后调用 `trap_user_return`。
> - `trap_user_return`：填写下次进入内核的 `tf->user_to_kern_*` 字段；`stvec = TRAMPOLINE + (user_vector - trampoline)`，把保存的 PC 写入 `sepc`，设置返回 U-mode 的 `sstatus`，经高地址 `user_return` 传入 `TRAPFRAME` 与用户页表 SATP。
> - `user_return`：切用户页表；从 trapframe 恢复通用寄存器，最后 `csrrw a0, sscratch, a0` 恢复用户 `a0` 并让 `sscratch` 保存 `TRAPFRAME`（恢复现场）。
> - `sret`：按 `sepc` 与 `sstatus` 回到 U-mode 继续执行。
> 首次进入不经过 `ecall`/`user_vector`：`proc_make_first → swtch → trap_user_return → user_return → sret → 用户 main`。

**理由、失败现象与验证方法（学生填写）：**

> 理由：用户 trap 先在高地址跳板保存现场，进入 C 代码前必须切到进程内核栈和内核页表；`trapframe` 保存用户往返现场，`context` 只用于 `swtch` 切换内核执行流。
> 失败现象：若 `user_vector` 未保存或 `user_return` 未恢复 `a7`，第二次系统调用可能取到错误调用号，只输出一行或无输出。
> 验证：官方测试一输出两行后保持用户循环，可验证两次 U→S→U 往返；官方测试二观察时钟标记和 UART 回显后仍能返回用户循环。

### D3：首进程可运行条件

**问题：**

1. 从 `proc_make_first()` 的字段或映射中任选三个。
2. 每项用“值或来源 → 用途 → 缺失后的故障”描述。
3. 选择其中一项，说出可用哪个官方测试观察它是否工作。

**本组决策（学生填写）：**

> 1. `proczero.pgtbl`：`proc_pgtbl_init(trapframe)` 返回的用户页表根 → 供内核返回用户态时构造并写入用户页表 SATP 值，为用户程序提供地址空间。 → 缺失/无效时切换页表后取指页错误，无法输出。
> 2. `tf->user_to_kern_epc`：`USER_BASE`（0x1000，用户 `main` 入口） → `trap_user_return` 将其写入 `sepc`，`sret` 进入用户程序 → 未设置或错误时返回后取指异常，看不到 hello world。
> 3. 用户代码/数据页映射：申请一个清零后的用户物理页，确认 initcode_len <= PGSIZE，将 initcode_len 字节的裸二进制镜像复制到该页，再映射到 USER_BASE，权限包含 PTE_R | PTE_W | PTE_X | PTE_U → 供用户程序取指和访问数据 → 缺失映射、无 X 或无 U 权限时，用户入口可能立即触发取指页故障。
> 用官方测试一观察：若这三项正常，`sret` 能进入用户 `main` 并完成两次 `ecall`，输出两行 `proczero: hello world`；缺失对应项时无输出并出现页错误/异常。

**理由、失败现象与验证方法（学生填写）：**

> 理由：这三项分别保证用户地址空间可用、首条用户指令地址正确、用户入口页可执行且用户可访问；任一缺失都无法完成首次进入。
> 失败现象：例如 `USER_BASE` 映射缺失或无 `PTE_U`/`PTE_X`，`sret` 返回用户入口后立即取指页错误，终端没有 `proczero: hello world`。
> 验证：官方测试一 `make clean && make run`，预期恰好两行 `proczero: hello world` 后保持用户循环不重复；这证明首进程入口与用户地址空间工作正常。

不要写逐行实现方案，也不要让 AI 一次性“完成 Lab4”。先写清上述决策，再让 AI 根据整份 Spec 修改对应 TODO，并逐项审查它是否遵守了这些事实。

## 4. 官方测试与提交证据

1. **系统调用**：按 README 替换 `src/user/initcode.c` 后构建运行，截图须显示两行 `proczero: hello world`，随后保持用户循环，不应重复输出。
2. **用户态时钟与 UART**：按 README 的交互测试运行，截图须显示时钟相关现象和至少一次含回车或退格的 UART 回显。

另设计一项自主测试，例如连续触发多次 `SYS_helloworld`，说明它验证 D1 或 D2 的哪条行为。

## 5. AI 审查清单

- AI 是否把用户 trap 和内核 trap 混为同一个入口？
- 返回用户态前，`stvec`、内核栈、内核页表和 handler 所需信息是否已准备？
- trampoline 与 trapframe 的映射、权限和用途是否符合本框架既有实现，且没有把 trapframe 当作普通应用数据随意复用？
- `ecall` 是否只前进一次，而非对所有 trap 都盲目前进？

## 6. AI 实施与调试

### 6.1 按依赖分阶段实现

开始编码前，让 AI 列出本阶段要修改的 TODO、调用依赖和测试入口，并解释如何遵守本组 D1–D3。AI 可以读取整个当前分支来检查依赖；修改范围以当前阶段为主，确需联动的文件应说明原因。不要只给孤立函数，也不要让 AI 一次重做全部前序实验。

| 阶段 | 本轮实现与依赖 | 检查点 |
|---|---|---|
| 1. 首次进入 | 联合检查首进程资源、内核/用户页表映射、首次切换和 `trap_user_return`；这些是同一条启动路径 | 能进入用户程序；这是中间检查，不代替官方测试 |
| 2. 系统调用往返 | 接通用户 trap、`SYS_helloworld` 与返回路径；继续使用本分支原有调用约定 | README 的系统调用测试，显示 `proczero: hello world` |
| 3. 用户态中断 | 在用户 trap 中接通时钟与 UART 中断处理，不改前序硬件约定 | README 的时钟/UART 交互测试，再回归系统调用 |

| 现象 | 先查什么 |
|---|---|
| 重复打印同一系统调用 | 保存 PC 的更新次数，以及是否只在对应分支更新 |
| 第一次返回用户态就异常 | 首进程页表、入口 PC、用户栈和跳板映射 |
| 进入 C handler 后崩溃 | trapframe 的内核栈/页表/入口字段及内核栈映射 |

### 6.2 测试失败后怎样修订

先记录失败命令、关键输出和预期结果，再区分原因：

- 环境或构建错误：先检查工具链、路径和测试切换，不为此修改 D1–D3。
- 前序实验回归或依赖未完成：先修复前序功能或补齐当前阶段的调用依赖。
- D1–D3 与 README/框架事实冲突或遗漏关键条件：先修改对应决策，再让 AI 调整实现。
- D1–D3 正确但代码没有遵守：让 AI 修代码，不把正确的 Spec 改成迁就错误实现的说法。

暂时无法判断时，让 AI 对照“决策原文、相关代码、失败输出”提出可验证的原因，一次验证一个。保留测试与断言；按 README 切换测试程序、参数或指定调试配置是允许的，删断言、改预期输出或伪造结果不是验收。

已有提交模板要求的协作摘要与反思即可记录这些判断，不另交长篇日志。
