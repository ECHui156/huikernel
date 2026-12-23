# Lab9 前置 Spec（学生版，C 框架）

本文件供两人小组与 AI 共同使用。先读本分支 `README.md` 和课堂讲义，再读第 1、2 节；只填写第 3 节的 D1–D3，按第 6 节分阶段实现，按第 4、5 节验收。提交材料仍以 `Spec提交模板.md` 为准，不增加提交项。

## 1. 实验目标

在已有进程、内存和文件系统之上建立用户可见的文件操作，并实现 `exec` 装载 ELF 程序。你将用 AI 完成当前分支 TODO，但必须先明确：file 与 inode 的不同生命周期、路径/链接操作何时改变资源归属、`exec` 如何以“先建新地址空间、再替换旧地址空间”的方式避免进程半更新。

本实验规模较大。按第 6 节完成“前序与接口准备 → 路径与设备 → 文件与进程资源 → exec 与用户入口 → 全部系统调用联调”。不要以一个提示词要求 AI 一次完成全部工作；前几个阶段不具备独立运行全部官方测试的条件。

**开始本实验前：**老师分支仍保留前序实验的空函数。先把本组已经验收通过的 Lab8 代码合入当前分支并回归 Lab8 关键测试；确认 inode、dentry 和路径解析正常后，再让 AI 只处理 Lab9 新增任务。Lab9 不应成为一次性重做 Lab4–8 的综合补交。

**继承接口提醒：**合入前序代码时，定义与声明必须一起保留；尤其 Lab5 已把 `uvm_mmap` 的定义和 `mem/method.h` 声明同步改为 `uint64`，不要被当前分支保留的旧 `void` 骨架覆盖。同时保留 Lab5 起记录的不可收缩初始堆顶（如 `heap_base`）：它依据实际镜像与保留映射建立，不能仅凭可变 `heap_top` 推断；fork 继承该边界。成功 exec 时应依据新镜像重新建立该边界，失败时保留旧值。

## 2. 已有框架与不可改变的事实

下表中未以 `src/` 开头的源码路径，均相对本分支的 `src/kernel/`。

| 文件 | 接口/对象 |
|---|---|
| `fs/fs.c` | `file_init/alloc/open/close/read/write/lseek/dup/get_stat` |
| `fs/device.c` | `/dev/stdin`、`stdout`、`stderr`、`zero`、`null`、`gpt0` 的初始化、权限与读写分发 |
| `fs/dentry.c` | 路径创建、硬链接、解除链接、绝对/相对路径辅助函数 |
| `proc/proc.c` | `open_file`、`cwd` 的初始化、fork 继承与释放 |
| `proc/exec.c` | `proc_exec(path, argv)`；`load_segment`、`prepare_heap`、`prepare_stack` 已提供 |
| `syscall/sysfunc.c` | `exec/open/close/read/write/lseek/dup/fstat/get_dentries/mkdir/chdir/link/unlink` |
| `mem/pmem.c`、`mem/uvm.c` | `pmem_stat`；让 `uvm_heap_grow` 使用已有的页面权限参数 `flag`，供 ELF segment 装载 |
| `lib/console.c`、`lib/uart.c`、`lib/print.c` | 按 README 接通行缓冲控制台及其读写路径，不改变用户态文件语义 |

- `file_t` 是带读写权限、偏移量和引用数的运行时对象；`inode_t` 是全局共享且可持久化的文件/目录/设备元数据。两者不是同一个对象。当前 `fs/type.h` 中可写字段拼作 `writbale`，实现时须与真实字段名一致。
- 每个进程有打开文件表 `open_file` 和当前工作目录 `cwd`；fork 后应继承使用权，进程释放时应对应释放。
- 硬链接为同一 inode 新增一条目录项并增加 `nlink`；解除链接删除目录项并减少 `nlink`。最后一次链接被解除并不等于仍有打开引用的 file 可以立刻失效。
- `proc_exec` 必须先构造新的页表和 trapframe，成功完成 ELF、参数和栈准备后才替换旧进程资源；`prepare_heap` 与 `prepare_stack` 已给出。
- 测试流程为 `initcode.c → fork + exec + wait → src/user/test_1.c ... test_4.c`；旧 README 指定通过修改 path 和 argv 选择测试。

**阅读依据：**本文是 C 框架的实验增量说明，不是独立于项目的完整实现需求。让 AI 同时阅读本分支 README、头文件、相关源码和测试；骨架中的空函数或临时 `return 0` 不代表正确行为。除本文明确说明的更正外，若材料与真实接口冲突，先记录冲突并向助教确认，不自行改测试或改用其他项目的接口。

### 2.1 关键接口约定

fd 是进程文件表的下标；file 是一次打开的运行时对象；inode 是文件身份与元数据。ELF 是本实验加载的可执行文件格式。

| 接口/对象 | 输入、输出与责任 |
|---|---|
| `file_open(path, mode)` | 成功返回 file，失败返回 `NULL`；取得 file 后还需分配进程 fd，fd 分配失败时释放刚取得的引用 |
| `file_read` / `file_write` | 返回实际传输字节数；区分用户缓冲区与内核缓冲区，按文件/目录/设备类型分发 |
| `file_lseek` | 返回新的 offset，按本框架对不合理位置做“尽力而为”的移动，不直接套用宿主 Linux 的实现规则 |
| `proc_exec(path, argv)` | 内核函数成功返回 `argc`、失败返回 `-1`；成功后用户态从新程序入口运行，不回到旧程序 exec 后面的指令 |
| `prepare_heap` / `prepare_stack` | 已给 helper，失败使用无符号返回值中的 `-1`，应按返回类型比较；`prepare_heap` 内部会调用 `load_segment`，无需外层再加载一次 |
| `uvm_destroy_pgtbl` | 会处理其中映射的私有 trapframe；exec 清理时按资源是否已交给页表区分归属，避免再次 `pmem_free` 同一页 |
| ELF segment 权限 | 已给出的 `prepare_heap` 会把 program header 的 READ/WRITE/EXEC flags 转换为 PTE_R/PTE_W/PTE_X，再交给 `uvm_heap_grow`；实现后者时须使用传入的 `flag`，不能把所有段固定成只读可执行 |

`proc_exec` 只需处理已有接口能报告的失败；不重写三个 helper 来恢复其内部 `panic/assert`。`uvm_heap_grow` 的声明和定义已经带有 `flag` 参数，应实现其权限处理；如确需调整其他接口，先核对所有调用处。

### 2.2 先区分三种对象

这张图说明对象的层次；D1 再解释 dup/fork/close 怎样改变引用、哪些状态共享。

```text
进程的 open_file[fd] → file_t（offset、权限、ref）→ inode_t
进程的 cwd ------------------------------------→ 目录 inode
目录中的 dentry（名称、inode_num）--------------→ inode 的磁盘身份
```

Lab9 是已有模块的联调，不要求实现完整 POSIX、日志文件系统或新的 ELF 装载器。四组官方测试仍全部保留，不额外增加整套压力测试。

### 2.3 共享 offset 的同步约定

独立 `open` 通常创建不同的 `file_t`；`dup` 和 fork 共享同一 `file_t`，因此共享 offset。权限在 file 发布后不再修改，`ref` 与资源池分配由 `lk_file_table` 保护。

普通文件与目录可复用已有 inode 睡眠锁：同一临界区覆盖“读取 offset → 数据操作 → 按实际传输量更新 offset”；`file_lseek` 和 `file_get_stat` 对 offset 的访问也遵守同一协议。所有调用路径应一致，避免在已持有 inode 锁时再次获取它。不得持有全局 file table 自旋锁跨越睡眠锁等待或磁盘 I/O。

设备接口按设备类型分发，不依赖普通文件的 offset；阻塞的 stdin 读不能一直占着 inode 锁。本实验不要求新建一套 file 锁框架，可采用上述已有锁协议。

## 3. 小组需要补全的 Spec 决策

只修改本节的六个“学生填写”区域，保留问题和其他章节。每题可用 3–6 条短句、小表或箭头图作答，不设字数下限；复杂问题按下面子问题分点写，不必凑成一大段。写清处理条件、结果和理由，并在第二个填写区选一个相关失败现象及验证方法；无需每个子问题另做一份测试。

### D1：file、inode 与进程的资源关系

**问题：**

1. 分别说明 fd、file、inode 的作用；区分 file 引用、inode 引用和 `nlink`。
2. 用一个小表说明 open、dup、close、fork、进程资源回收时获取或释放什么；另说明 cwd 的引用如何配对。
3. 给出一个关闭某 fd 后仍不能释放共享对象的例子，并说明 offset 是否共享。说明共享时如何遵守第 2.3 节的同步约定。

**本组决策（学生填写）：**

fd 是进程内 open_file 的下标。file 记录一次打开的权限和 offset，file.ref 统计共享它的引用。inode 表示文件身份和元数据，inode.ref 统计内存引用，nlink 统计磁盘目录项链接。

| 操作 | 资源变化 |
|---|---|
| open | 新建独立 file，持有一个 inode 引用，分配 fd。独立打开时 offset 各自维护。 |
| dup | 通过 `file_dup` 引用原 file，共享 offset，不增加 inode 引用。 |
| close | 清空 fd，调用 `file_close`，最后一个引用释放时调用 `inode_put`。 |
| fork | 对有效 fd 调用 `file_dup`，对 cwd 调用 `inode_dup`。 |
| proc_free | 逐个关闭有效 fd，对 cwd 调用 `inode_put`，清空对应指针。 |

首进程持有根目录引用。chdir 先取得并确认新目录，再替换 cwd、释放旧引用。以上引用操作本身不改变 nlink。

**资源归属、失败结果与验证方法（学生填写）：**

- open 或 dup 取得 file 引用后若无空闲 fd，调用 file_close 退回本次引用并返回 -1。
- lk_file_table 保护分配和引用计数，等待睡眠锁或执行 I/O 前释放。使用 inode 睡眠锁保护“读取 offset → 数据操作 → 按实际字节数更新 offset”，lseek、fstat 遵守相同约定。阻塞读 stdin 时不持 inode 锁。
- 打开内容为 AB 的文件，令 b = dup(a)，用 a 读出 A 后关闭 a。此时 b 应能读出 B，验证引用生命周期及 offset 共享。

### D2：路径、目录项与链接

**问题：**

1. 解释创建路径时为什么要分成“父目录 + 最后名称”，并区分绝对路径、相对路径的起点。
2. 写出 link/unlink 对 dentry、`nlink` 的影响，解释为什么链接数归零不一定立即删除数据。
3. 选择重名、父目录不存在或非法操作的一种情况，说明失败时不能留下什么半成品。

**本组决策（学生填写）：**

- 绝对路径从根目录出发，相对路径从当前进程 cwd 出发。新文件尚不存在，用 path_to_parent_inode 取得父目录和最后一级名称，锁住父目录后查重、插入目录项。
- link 禁止硬链接目录。锁住原 inode，将 nlink 加一并写回，解锁后再为新名称建立指向同一 inode 号的目录项，失败则回滚计数。
- unlink 成功删除指定目录项后，才将目标 nlink 减一并写回。即使链接数归零，已打开的 file 仍持有 inode 引用，最后一次 inode_put 才负责回收数据。

**边界、失败结果与验证方法（学生填写）：**

- 若新名称已存在，返回 -1，不得覆盖原目录项。若已预增 nlink，在目标 inode 锁下减回并用 inode_rw(ip, true) 写回。各路径先解锁，再释放临时引用。
- 创建内容不同的 a、b，记录两者的 inode_num 和 nlink。执行 link("a", "b") 应失败，重新打开并通过 fstat 确认两项均未改变，b 仍能读出原内容。

### D3：`exec` 的提交式替换

**问题：**

1. 把“新页表/trapframe、打开 ELF、header 校验、helper 准备段和栈、提交新状态、释放旧资源”排成有序步骤。
2. 标出提交点，说明提交前失败时保留什么、清理什么。
3. 给出一个框架能返回失败的例子。无需重写 helper，也无需设计它们内部 panic 的恢复方案。

**本组决策（学生填写）：**

1. 用 pmem_alloc(false) 分配并清零新 trapframe，通过 proc_pgtbl_init 建立新页表，暂不修改当前进程。
2. 通过 path_to_inode 取得 ELF 的 inode 并加锁，确认是普通文件，读全文件头，检查 ELF_MAGIC、程序头表项大小和表范围。
3. 调用 prepare_heap 按段权限装载，随后解锁并释放 ELF inode。再用 prepare_stack 放入参数并取得 new_sp、argc。两者均以 (uint64)-1 判失败。
4. 新 trapframe 设置 user_to_kern_epc = eh.entry、sp = a1 = new_sp、a0 = argc。提交新状态后释放旧资源，返回 argc，从新入口执行。

**提交点、回滚结果与验证方法（学生填写）：**

- 提交点在段、栈和寄存器全部准备成功后。保存旧页表和 mmap 链表，切换页表及 trapframe，将 heap_base 和 heap_top 均设为 prepare_heap 返回值，设置 ustack_npage = 1、mmap = NULL，更新进程名，再销毁旧页表并回收旧 mmap 节点。
- 提交前失败返回 -1，旧页表、寄存器上下文、堆栈和 mmap 保持可用。按持有情况解锁并释放 inode。已映射的新 trapframe 随 uvm_destroy_pgtbl 回收，未映射时才单独释放。
- 用 exec 执行一个不足 ELF 头长度的普通文件，应返回 -1，旧程序能继续打印并读写原有变量。重复调用后检查可用页数不应持续下降。

## 4. 官方测试与提交证据

按旧 README 修改 `src/user/initcode.c` 的 `path` 和 `argv`，依次运行 `test_1.c` 至 `test_4.c`：

1. `official-test-1.png`：`exec` 后的 `argc/argv` 传递与程序退出。
2. `official-test-2.png`：普通文件的 create/open/dup/read/write/lseek/fstat/get_dentries。
3. `official-test-3.png`：相对路径、mkdir/chdir、硬链接与 unlink。
4. `official-test-4.png`：`/dev` 目录与 zero/null/gpt0 等设备读写。

核对截图中的实际结果，而非仅凭 `test sucess` 横幅验收：`initcode` 只有在 wait 返回目标子进程 pid 且退出状态为 0 时才显示成功；`test_3` 还应读回完整的 `hello world!`。`read` 返回原始字节和实际长度，不会自动追加字符串终止符；字符串打印前由调用者在容量内补 `\0`。

自主测试应覆盖一个资源/边界：重复 `dup/close`、fork 后共享 offset、相对路径切换、硬链接后 unlink，或 `exec` 失败路径。写清它验证 D1/D2/D3 的哪项及预期现象；仍只选一项，不增加提交文件。

## 5. AI 审查清单

- 是否混淆 `file_t.ref`、inode `ref` 与 `nlink`，或在仍有打开 file 时删除 inode？
- dup/fork 共享 offset 时，数据读写、lseek 和 fstat 是否采用一致的睡眠锁协议，且没有持有全局自旋锁等待 I/O？
- `open_file` 与 `cwd` 是否在 proczero、fork、free 三条路径都成对初始化/继承/释放？
- 路径创建、硬链接、unlink 是否先处理父目录、dentry 和 `nlink`，并避免重名或不存在父目录？
- 设备文件是否通过 `device_open_check` 与读写分发处理，而不是当作普通磁盘数据文件？
- `exec` 是否先成功构造新资源再替换旧资源；失败路径是否会把旧进程变成半初始化状态？
- 进程内核栈只有 4KB；`sys_exec`、`sys_print_cwd` 等系统调用是否避免在栈上放置整页数组，并成对释放临时内核页？
- ELF 数据段是否按 program header 获得写权限，而不是所有段都固定映射成 `R|X`？

## 6. AI 实施与调试

### 6.1 按依赖分阶段实现

开始编码前，让 AI 列出本阶段要修改的 TODO、调用依赖和测试入口，并解释如何遵守本组 D1–D3。AI 可以读取整个当前分支来检查依赖；修改范围以当前阶段为主，确需联动的文件应说明原因。不要只给孤立函数，也不要让 AI 一次重做全部前序实验。

| 阶段 | 本轮实现与依赖 | 检查点 |
|---|---|---|
| 0. 前序与接口准备 | 回归 Lab8；完成 README 的 pmem_stat、uvm_heap_grow 对已有 `flag` 参数的使用及 console/uart/print 适配，读懂 mkfs 和用户测试生成流程 | 编译检查与前序回归；尚不能据此宣称 Lab9 测试通过 |
| 1. 路径与设备基础 | 完成父目录查找、路径创建/链接/相对路径及设备表；fs_init 的初始化次序必须满足相互调用依赖 | 编译与针对性中间检查，不要求此时完整用户测试通过 |
| 2. 文件与进程资源 | 联合完成 file 接口、设备分发、首进程标准 fd/cwd、fork 继承和回收；file_open 依赖阶段 1 的路径能力 | 编译及引用/锁检查；记录尚未接通的 exec/系统调用 |
| 3. exec 与用户入口联调 | 组合已有 helper 完成 proc_exec，并接通 sys_exec 参数复制、系统调用分发及实际测试需要的输出/退出路径 | 完成这些依赖后再运行官方 test_1：argc/argv 与退出 |
| 4. 完整用户接口 | 接通剩余文件/目录/设备系统调用，并联调前三阶段 | 官方 test_2、test_3、test_4，最后回归 test_1 |

前几个阶段只有编译和中间检查，不是互相独立的完整实验。不要在 exec 和必要系统调用尚未接通时，把无法运行 `test_1` 误判为 Spec 失败；也不要写假的系统调用返回值来提前“通过”。

| 现象 | 先查什么 |
|---|---|
| exec 后能启动但 argv 错误 | 新栈、argc/argv、SP 及系统调用返回值写入新 trapframe 的路径 |
| close 一次导致其他 fd 失效 | dup/fork 的 file 引用与 inode 最后引用释放 |
| exec 失败后旧进程崩溃 | 是否提前提交 PCB、释放旧页表，或重复释放 trapframe |

### 6.2 测试失败后怎样修订

先记录失败命令、关键输出和预期结果，再区分原因：

- 环境或构建错误：先检查工具链、路径和测试切换，不为此修改 D1–D3。
- 前序实验回归或依赖未完成：先修复前序功能或补齐当前阶段的调用依赖。
- D1–D3 与 README/框架事实冲突或遗漏关键条件：先修改对应决策，再让 AI 调整实现。
- D1–D3 正确但代码没有遵守：让 AI 修代码，不把正确的 Spec 改成迁就错误实现的说法。

暂时无法判断时，让 AI 对照“决策原文、相关代码、失败输出”提出可验证的原因，一次验证一个。保留测试与断言；按 README 切换测试程序、参数或指定调试配置是允许的，删断言、改预期输出或伪造结果不是验收。

已有提交模板要求的协作摘要与反思即可记录这些判断，不另交长篇日志。
