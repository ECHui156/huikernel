# LAB-9 实验报告：文件系统之文件管理与全系统整合

## 1. 实验目标

Lab9 在已有的虚拟内存、进程调度与生命周期、磁盘块缓冲管理以及 Lab8 inode/dentry 文件系统之上，建立面向用户态程序的完整文件访问与程序执行能力，完成从“能解析路径”到“能运行用户程序并使用文件、目录和设备”的全系统整合。本实验的具体目标包括：

1. 明确 `file_t`、`inode_t`、`dentry_t` 三种对象的职责边界，理解每次独立 `open` 产生的运行时文件对象与全局共享 inode 元数据之间的区别，以及 `fd`、`file.ref`、`inode.ref`、`nlink` 四个计数量的不同含义。
2. 补齐目录项和路径能力：实现按 inode 编号反查目录项、有效目录项紧凑传输、相对路径与当前工作目录 `cwd`、`.`/`..`、连续斜杠、目录反向路径生成和目录逻辑偏移量。
3. 实现文件创建、硬链接、解除链接及资源回收：在创建/删除子目录时维护父子目录链接数，处理重名、非空目录、非法名称和已删除 `cwd` 等边界，保证失败回滚不留下半成品。
4. 将文件系统接入设备模型：建立 `device_table`，在 `/dev` 下自动创建并初始化 `stdin`、`stdout`、`stderr`、`zero`、`null`、`gpt0` 六个设备，处理打开权限检查、设备读写分发和阻塞输入时的锁释放。
5. 完成文件操作接口与系统调用：实现 `open/close/read/write/lseek/dup/fstat/get_dentries` 等文件操作，补齐 9～22 号系统调用，并加入用户路径、用户缓冲区与物理页边界的检查。
6. 实现 ELF 装载与 `exec` 提交式替换：在用户态 `initcode` 中完成 `fork → exec → wait` 流程，使新程序获得独立地址空间、参数栈和正确权限的代码/数据段；在 `exec` 成功前不破坏旧进程状态，失败时保留旧进程继续运行。
7. 适配行缓冲控制台：衔接 UART 中断、`console` 行缓冲编辑、睡眠唤醒和 `print` 输出，支持 `test_1` 的终端输入输出和 `test_4` 的 `gpt0` 交互。
8. 通过四项官方测试与一项自主测试，验证 `test_1`～`test_4` 的关键数据、退出状态、标准流、目录链接计数、设备行为，以及进程文件描述符表耗尽时的失败回滚与资源复用。

本实验仍是教学用小型单核/双核 RISC-V 内核，不追求完整 POSIX 语义、日志文件系统或生产级并发正确性；例如目录仅使用单数据块（最多 64 个目录项），`mmap` 只提供匿名页映射，设备模型也是简化接口。

## 2. 实验环境

以下信息由本机实际命令获取，而非凭报告模板填写：

| 项目 | 实际配置 |
| --- | --- |
| 主机操作系统 | Ubuntu 22.04.5 LTS（Linux 6.8.0-149-generic，x86_64） |
| 主机编译器 | `gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0`，用于编译 `mkfs` |
| RISC-V 交叉编译器 | `riscv64-linux-gnu-gcc (Ubuntu 11.4.0-1ubuntu1~22.04) 11.4.0` |
| QEMU | `qemu-system-riscv64` 5.1.0 |
| 目标机配置 | 默认 Makefile：`CPUNUM = 2`（双核），`-m 128M` |
| 编译参数 | `common.mk`：`-Wall -Werror -O -fno-omit-frame-pointer -ggdb -gdwarf-2 -MD -mcmodel=medany -ffreestanding -fno-common -nostdlib -mno-relax -I.` 等，全部告警按错误处理 |
| 链接参数 | `LDFLAGS = -z max-page-size=4096`；内核链接脚本 `src/loader/kernel.ld`，用户链接脚本 `src/loader/user.ld` |
| 构建与运行 | `make -s clean`、`make -s build`、`make -s run`；`make run` 依赖 `build`，QEMU 参数为 `-machine virt -bios none -kernel target/kernel/kernel-qemu.elf -m 128M -smp 2 -nographic`，VirtIO 块设备接 `target/mkfs/disk.img` |
| 磁盘镜像 | 由 Lab9 `mkfs` 生成的全新 `target/mkfs/disk.img`，逻辑大小 `5,373,079,552` 字节（约 5 GiB） |
| 关键容量参数 | `N_BUFFER = 32 * 512 = 16384`（64 MiB 数据页上限）、`N_INODE = 64`（内存 inode 缓存）、`N_FILE = 128`（全局 `file_table`）、`N_PROC = 32`、`N_OPEN_FILE_PER_PROC = 10`、`N_DEVICE = 16`、`ELF_MAXARGS = 32`、`ELF_MAXARG_LEN = 128` |
| 测试日志 | `docs/lab-9-test-logs/test-1.log`～`test-4.log`、`docs/lab-9-test-logs/self-test.log` |
| 测试截图 | `docs/lab-9需提交文件/tests/official-test-1.png`～`official-test-4.png`、`docs/lab-9需提交文件/tests/self-test.png` |

正式构建与测试均在独立临时副本中执行：功能基线为 `32bdf52`，官方测试与自主测试分别从 `git archive HEAD` 解包出的临时副本运行，每次通过 `make clean` 清除 `target/` 与 `src/user/initcode.h` 后重新构建，确保内核 ELF、用户 ELF、`initcode.h` 和 `disk.img` 都是全新产物。官方测试切换只改临时副本 `src/user/initcode.c` 的 path/argv，正式仓库的测试入口和官方测试源码没有被改写。

## 3. 实验内容与代码变更

### 3.1 主要文件和职责

下表区分“教师提供的 Lab9 框架/类型”“前序实验已有实现”与“本组在 Lab9 新增/修改的实现”。从合并教师骨架提交 `a8ca084` 到功能修复提交 `32bdf52`，内核正式源码变化集中在 10 个文件（另有文档、日志和截图）。

| 文件 | 来源与 Lab9 作用 |
| --- | --- |
| `src/kernel/fs/type.h` | 教师提供 Lab9 类型：补充 `file_t`（含字段 `writbale`）、`file_stat_t`、`device_t`、`N_FILE`、`N_DEVICE`、打开模式和 `FILE_LSEEK_*` 常量等；本组按真实定义使用，未擅自改写字段名或磁盘结构 |
| `src/kernel/fs/dentry.c` | 教师提供函数骨架/注释；本组实现 `dentry_search_2`、`dentry_transmit_from`/`dentry_transmit`、`dentry_logical_size`、扩展 `__path_to_inode`、`inode_to_path`、`path_create_inode`、`path_link`、`path_unlink`，并加入目录父 nlink 维护及修复 |
| `src/kernel/fs/device.c` | 教师提供骨架及部分设备回调；本组实现 `device_register`、`/dev` 与设备节点自动创建/校验、`device_init`、`device_open_check`、`device_read_data`/`device_write_data` |
| `src/kernel/fs/fs.c` | 保留 Lab7/Lab8 的 `buffer_init`、超级块读取与 `inode_init`；本组实现 `file_init/alloc/open/close/read/write/lseek/dup/get_stat`，`fs_init` 末尾接入 `file_init()` 与 `device_init()` |
| `src/kernel/fs/method.h` | 合并本地 buffer/bitmap/inode/dentry 声明与 Lab9 新函数声明（`dentry_transmit_from`、`dentry_logical_size` 等） |
| `src/kernel/mem/pmem.c` | 保留物理页链表管理；实现 `pmem_stat` 分别加锁读取内核区/用户区空闲页数 |
| `src/kernel/mem/uvm.c`、`mem/method.h` | 前序实验已有用户页表、堆/栈、`mmap`、拷贝与页表销毁；为 `uvm_heap_grow` 接入并使用 `int flag` 权限参数，确保 ELF 段权限按 program header 映射 |
| `src/kernel/proc/type.h` | 保留本地 `heap_base`、`arch/type.h`；教师版本补充 `N_OPEN_FILE_PER_PROC=10`、`PROC_NAME_LEN=16`、`cwd`、`open_file[10]` 及 ELF 头/程序头/参数限制定义 |
| `src/kernel/proc/proc.c` | 前序实验已有进程分配、调度、fork/exit/wait/sleep；本组加入首进程 `fs_init` 与标准 fd/cwd、fork 的 `open_file`/`cwd` 继承、`proc_wait`/`proc_free` 锁外资源回收，以及公开的 `proc_set_name` |
| `src/kernel/proc/exec.c`、`proc/method.h` | 教师提供 `load_segment`、`prepare_heap`、`prepare_stack` 与 panic/assert 约定；本组实现 `proc_exec` 的主控制逻辑、ELF 校验、入口权限检查、唯一提交点及旧资源回收，声明 `proc_set_name` |
| `src/kernel/syscall/syscall.c`、`syscall/sysfunc.c` | 本组核对并补齐系统调用表（1～22 号）与分发逻辑；实现 `sys_exec` 参数复制、9～22 号文件/目录/设备系统调用、安全检查、`alloc_fd`/`find_free_fd` 与失败回滚 |
| `src/kernel/lib/console.c`、`uart.c`、`print.c`、`lib/type.h`、`lib/method.h` | 教师 Lab9 提供行缓冲控制台实现和接口；合并时保留本地中断/打印锁逻辑，`print_init` 调用 `cons_init`，`uart_intr` 使用 `cons_edit` 并配对 `print_lock`/`print_unlock` |
| `src/kernel/trap/trap_user.c` | 前序实验已有用户陷阱与返回框架；本组核对 `scause == 8` 的 ecall 分支只前移旧 PC 4 字节，确认 `exec` 后 `trap_user_return` 使用当前进程的新 trapframe |
| `src/loader/kernel.ld`、`user.ld`、`Makefile` | 教师 Lab9 构建框架：内核链接脚本从根目录移入 `src/loader/`，新增用户 ELF/`initcode.h`/磁盘镜像构建规则；本组未修改正式构建脚本 |
| `src/mkfs/mkfs.c`、`mkfs.h` | 教师 Lab9 的简化镜像工具，本组合并时保留 Lab7 的 `off_t` 偏移修复；根目录预置 `.`/`..` 并将各测试 ELF 以 basename 写入根目录 |
| `src/user/*.c`、`*.h` | 教师提供的 `initcode.c`、`syscall.c`、`help.c`、`syscall_num.h` 和四个官方测试，本组保持原样，仅在临时副本中切换入口测试 |

### 3.2 阶段 0～4 开发过程

1. **阶段 0：前序与接口准备**：合并教师 Lab9 骨架时保留本地 Lab1～8 实现并清理旧骨架；实现 `pmem_stat`、核对 `uvm_heap_grow` 权限参数、`sys_brk` 与 `heap_base`、console/UART/print 适配、系统调用表长度和边界检查；用临时诊断构建和 `pmem_stat` 动态检查确认基础接口。
2. **阶段 1：路径、目录项与设备基础**：实现目录项紧凑传输、反查、路径相对/绝对解析、`inode_to_path`、创建/链接/删除路径、设备表与 `/dev` 初始化；修复已删除 `cwd` 仍可创建/链接及设备非法打开模式问题。
3. **阶段 2：文件管理与进程资源生命周期**：实现 `file_*` 全部接口、设备分发、首进程标准 fd/cwd、fork 继承、`wait` 的锁外资源回收；修复目录连续读取 offset 和全局 `file_table` 耗尽时 `file_open` 创建副作用。
4. **阶段 3：ELF 装载与 `exec`**：实现 `sys_exec` 旧页表参数复制、`proc_exec` 新地址空间构造与提交式替换、`SYS_exec/SYS_read/SYS_write` 注册与 trapframe 刷新；跑通 `test_1`；随后补充 ELF 入口权限和用户缓冲区权限检查。
5. **阶段 4：完整系统调用与联调**：补齐 `open/close/lseek/dup/fstat/get_dentries/mkdir/chdir/print_cwd/link/unlink`，完成四项官方测试和最终留证；随后修复目录父子 `nlink` 维护及进程 fd 表耗尽时 `sys_open` 创建副作用，回归全部官方测试并完成正式自主测试。

### 3.3 关键 Git 提交

以下提交均已通过 `git show` 核对实际存在及文件变化：

| 提交 | 主要内容和对应阶段 |
| --- | --- |
| `a8ca084` | 合入教师 Lab9 骨架并保留本地 Lab1～8 实现：分类恢复 21 个本地文件、保留 12 个新增文件、17 个教师版本文件、14 个本地+增量合并文件，移动 `kernel.ld` 至 `src/loader/` |
| `aebafe3` | 填写 Lab9 `前置Spec.md` 的 D1～D3 六处学生填写区域，并记录 Lab8 回归验证 |
| `e6b5a56` | 阶段 0–1：`pmem_stat`、系统调用表边界、路径/目录项/链接与设备基础、`fs_init` 接入 `file_init`/`device_init` |
| `2247c04` | 阶段 0–1 针对性修复：已删除 cwd 目录创建/硬链接与设备打开模式校验 |
| `c87e72c` | 阶段 2：文件管理、设备分发、进程 `cwd`/`open_file` 生命周期和锁安全的 wait 回收 |
| `7d9b052` | 阶段 2 针对性修复：目录连续读取 offset、`dentry_transmit_from`/逻辑大小、`file_open` 全局 file_table 耗尽资源顺序 |
| `962e73a` | 阶段 3：`proc_exec`、`sys_exec`、`sys_read/sys_write` 接通、trapframe 刷新与官方 `test_1` |
| `35612e3` | 阶段 3 健壮性修复：ELF 入口地址范围/可执行页面检查、`user_range_accessible` 及 `sys_read/sys_write` 用户缓冲区权限检查 |
| `8ffe6ac` | 阶段 4：补齐 10、11、14–22 共 11 个系统调用并注册全部分发表项，完成四项官方测试联调 |
| `32bdf52` | 阶段 4 后针对性修复：目录创建/删除维护父目录 `nlink`；`find_free_fd` 预检查避免进程 fd 表耗尽时 `sys_open` 创建文件副作用 |
| `b0d169e` | 保存四项官方测试日志、四张官方截图、自主测试日志/截图/`self-test.md` 及 AI 台账记录 |
| `40dff14` | 添加完整实验报告 `docs/lab-9.md` 并追加 AI 台账记录 |
| `ee00a63` | 整理正式 Spec 提交材料（模板、前置 Spec 副本、`prompts.md`、`reflection.md`）并追加 AI 台账记录 |

### 3.4 前置 Spec D1～D3 决策概览

- **D1（file、inode 与进程资源关系）**：fd 是进程 `open_file` 下标；`file` 保存权限与 offset，`file.ref` 统计共享引用；`inode.ref` 统计内存 inode 引用；`nlink` 统计磁盘目录项链接。`open` 新建独立 file 并持有一个 inode 引用；`dup` 通过 `file_dup` 共享 file/offset 而不增加 inode 引用；`fork` 对有效 fd 调用 `file_dup`、对 cwd 调用 `inode_dup`；`close` 清空槽位后 `file_close`，最后一个 file 引用释放后 `inode_put`；`proc_free` 清理标准路径；`lk_file_table` 仅保护短临界区引用，不跨睡眠锁和磁盘 I/O；读写/lseek/get_stat 用 inode 睡眠锁保护 offset 协议；阻塞 stdin 不持 inode 锁。
- **D2（路径、目录项与链接）**：绝对路径从根 inode 0 开始，相对路径从进程 cwd 开始；创建路径先经 `path_to_parent_inode` 取父目录与末级名称，锁父目录查重后插入目录项；link 禁止目录硬链接，先预增目标 `nlink` 并写回，目标父目录插入失败时锁回滚；unlink 仅在成功删除目录项后递减目标 `nlink` 并写回，打开引用可使文件在 `nlink=0` 后继续存活，最后由 `inode_put` 回收；失败不留下目录项或半初始化 inode。
- **D3（exec 提交式替换）**：先分配清零新 trapframe 并 `proc_pgtbl_init` 建新页表，不修改当前进程；通过 `path_to_inode` 获取 ELF 并校验普通文件、ELF header、magic、程序头表；`prepare_heap` 装载段并释放 inode 引用，`prepare_stack` 部署参数；两项失败均以 `(uint64)-1` 判断；全部就绪后唯一提交点设置新 tf、切换页表、堆/栈边界、清空 mmap 并更新名称，之后销毁旧页表与 mmap 描述；提交前失败销毁新页表（含已映射 trapframe）并保留旧进程。

## 4. 实验原理与总体架构

### 4.1 模块关系

用户程序通过 `ecall` 进入内核，`trap_user_handler` 根据完整 `scause` 分派至 `syscall()`；`syscall()` 以 `tf->a7` 作为系统调用号查表调用服务函数，并在服务返回后重新取得当前进程 trapframe 写回 `a0`。文件系统层把路径解析、目录项管理和 inode 数据访问分开：路径层通过目录数据块查找 inode 编号，inode 层把逻辑文件内容映射到磁盘数据块和索引块，底层经 Lab7 的 buffer cache、bitmap 和 VirtIO 驱动访问磁盘。进程层持有 `cwd` 与 `open_file` 归属，内存层提供页表切换、参数复制与堆栈映射，设备层把设备文件读写转发到控制台设备和虚拟设备回调。

```mermaid
flowchart TD
    U["用户程序 initcode / test_1..4"] -->|"ecall"| TR["trap_user_handler / trap_user_return<br/>trap_user.c"]
    TR --> SC["系统调用分发表与参数读取<br/>syscall.c"]
    SC --> SF["系统调用服务实现<br/>sysfunc.c"]
    SF --> FS["文件对象与文件操作<br/>fs.c"]
    SF --> PR["进程、cwd、open_file<br/>proc.c"]
    SF --> EX["ELF 装载与提交替换<br/>exec.c"]
    SF --> MEM["用户页表/拷贝/pmem<br/>uvm.c / pmem.c"]
    FS --> IN["inode cache 与多级索引<br/>inode.c"]
    FS --> DN["目录项与路径解析<br/>dentry.c"]
    FS --> DV["设备分发与权限检查<br/>device.c"]
    DN --> IN
    DV --> CO["行缓冲控制台<br/>console.c"]
    CO --> UA["UART 中断/输出与 print<br/>uart.c / print.c"]
    IN --> BC["buffer cache 与 bitmap<br/>buf.c / bitmap.c"]
    BC --> VI["VirtIO 块设备<br/>virtio.c"]
    BC --> DK["disk.img"]
    PR --> FS
    EX --> IN
```

### 4.2 文件访问调用链

以普通文件读取为例，完整调用链为：

```text
用户 sys_read(fd, len, addr)
  → syscall() 查表 → sys_read()
  → arg_fd() 校验进程 open_file[fd]
  → user_range_accessible(PTE_W) 检查用户目标缓冲区
  → file_read(file, len, addr, true)
    → inode_lock(file->ip)
    → type == INODE_TYPE_DATA
      → inode_read_data(ip, file->offset, len, user_addr, true)
        → locate_existing_block() 定位逻辑块（直接/一级/二级）
        → buffer_get() 读 block → uvm_copyout() 复制到用户页
      → file->offset += 实际字节数
    → inode_unlock()
  → 返回实际字节数；syscall() 将返回值写入 tf->a0
```

写入、目录枚举和设备读写的分支在这一框架上变化：目录读取在 inode 锁下调用 `dentry_transmit_from()` 并只更新该 file 的逻辑 offset；设备读写快照 major 后释放 inode 锁，转由 `device_read_data()`/`device_write_data()` 分发；`lseek`/`fstat` 与普通读写共用同一把 inode 睡眠锁，保证共享 offset 的读取、移动和快照一致。文件系统层不直接解引用用户指针：普通拷贝经 `uvm_copyin/uvm_copyout`（或已验证地址范围后的用户拷贝）完成，内核对象经内核页直接访问，内核栈只有 4KB，因此不在栈上放整页数组。

### 4.3 对象层次与生命周期

```text
proc_t.open_file[fd] ──→ file_t（readable/writbale/offset/ref）──→ inode_t
proc_t.cwd ───────────────────────────────────────────────────────→ 目录 inode
dentry_t（name, inode_num） ─────────────────────────────────────→ 磁盘 inode 编号
inode_t.disk_info.index[] ──→ 数据块/索引块（data bitmap）
inode_t.ref ── 内存缓存引用；inode_disk_t.nlink ── 磁盘目录链接数
```

`file.ref` 决定一个运行时 file 槽何时可复用，归零时释放其对 inode 的引用；`inode.ref` 决定内存 inode 缓存槽何时可复用；`nlink` 决定目录项全部消失后是否真正释放磁盘 inode 和数据块。三者不能混用：`dup` 只增加 `file.ref`，`link` 只增加 `nlink`，`inode_get`/`inode_dup` 增加 `inode.ref`。

## 5. 内存管理与控制台适配

### 5.1 `pmem_stat` 与物理页统计

`kern_region` 和 `user_region` 已在 Lab2 的 `pmem_init` 中建立，各自有独立自旋锁和空闲计数 `allocable`。Lab9 在已有物理内存管理机制上实现 `pmem_stat`，直接统计两个区域的 `allocable` 页数而不是扫描链表或换算字节数：

```c
void pmem_stat(uint32 *free_pages_in_kernel, uint32 *free_pages_in_user)
{
    uint32 kern_free;
    uint32 user_free;

    spinlock_acquire(&kern_region.lk);
    kern_free = kern_region.allocable;
    spinlock_release(&kern_region.lk);

    spinlock_acquire(&user_region.lk);
    user_free = user_region.allocable;
    spinlock_release(&user_region.lk);

    if (free_pages_in_kernel != NULL)
        *free_pages_in_kernel = kern_free;
    if (free_pages_in_user != NULL)
        *free_pages_in_user = user_free;
}
```

两次读取分别持锁、先复制到局部变量再输出，避免在持锁时打印或同时占用两把区域锁；判空输出指针使查询可只取部分结果。`gpt0` 的回答 `We have 909 free pages in kernel space, 31333 free pages in user space!` 即通过该接口取得。

### 5.2 堆权限、ELF 段权限与 `heap_base`

`uvm_heap_grow(pgtbl, cur_heap_top, len, flag)` 计算 `cur_heap_top + len`，检查回绕与不超过 `MMAP_BEGIN`，对每个新映射页使用 `flag | PTE_U`；这让普通堆扩展（`sys_brk` 传入 `PTE_R | PTE_W`）与 ELF 装载（`prepare_heap` 根据 program header 的 `ELF_PROG_FLAG_READ/WRITE/EXEC` 转换出 `PTE_R/PTE_W/PTE_X`）能共用同一映射函数，而不会把所有段固定成只读可执行。ELF 的代码/只读段得到 `R|X|U`，数据/`bss` 段得到 `R|W|U`，因此 `test_1` 的全局输入数组可写。

进程结构保留不可收缩的初始堆顶 `heap_base`：`proc_make_first` 把裸 `initcode` 放在 `USER_BASE` 一页后设 `heap_top = heap_base = USER_BASE + PGSIZE`；`proc_fork` 复制 `heap_base` 与 `heap_top`；`sys_brk` 拒绝低于 `heap_base` 或高于 `MMAP_BEGIN` 的新堆顶，避免普通 `brk` 回收掉程序镜像页；`exec` 成功后将 `heap_base` 和 `heap_top` 同时初始化为新 ELF `prepare_heap` 返回的段顶。失败 exec 不改这两个字段。

### 5.3 控制台、UART 与 print 协作

`uart_init` 配置 16550A UART，`uart_intr` 读取 IIR 判断中断来源：对接收数据可用/FIFO 超时逐个读取 RHR 并交给 `cons_edit(c)`；对发送队列空中断关闭 TX 中断以避免反复触发；读取字符与回显期间用 `print_lock()`/`print_unlock()` 保护，避免与 `printf` 的多核输出交错。`print_init` 在系统初始化时依次执行 `uart_init()`、`cons_init()` 和 `print_lk` 初始化，`printf` 也使用同一 `print_lk`。

`console_t` 含输入环形缓冲 `buf[128]`、`read_idx`、`writ_idx`、`edit_idx` 和自旋锁 `lk`。`cons_edit` 支持 Ctrl-U 消行、Backspace/Ctrl-H/`0x7f` 删除当前行，普通字符回显并写入缓冲，把 `\r` 转成 `\n`；只有在遇到换行或编辑缓冲满时才推进 `writ_idx` 并 `proc_wakeup(&cons.read_idx)`，实现行缓冲。`cons_read` 在 `read_idx == writ_idx` 时调用 `proc_sleep(&cons.read_idx, &cons.lk)`：该调用在睡眠前释放 `cons.lk`，醒来后重新获取，因此阻塞等待不占着控制台自旋锁，也避免其他核无法处理 UART 中断。`cons_write` 每次最多复制 64 字节到内核临时缓冲，再逐字节输出；`device_stderr_write` 在调用 `cons_write` 前固定输出 `ERROR: ` 前缀。

## 6. 目录项与路径管理

### 6.1 目录项查找与紧凑传输

Lab8 已有单数据块目录前提：目录 inode 的 `disk_info.index[0]` 指向目录数据块，`ip->disk_info.size` 表示该块中已使用到的物理槽位边界；槽位有效条件永远是 `entries[i].name[0] != '\0'`，不能用 `inode_num == 0` 判空，因为根 inode 编号就是 0。`dentry_search_2(ip, inode_num, name)` 在调用者持有 `ip->slk`、类型为目录的前提下扫描 `DENTRY_PER_BLOCK = 64` 个槽位，跳过空槽，匹配 inode 编号后把名称有界复制到 `name`（最多 `MAXLEN_FILENAME-1` 字节并补 NUL），返回名称长度或 `(uint32)-1`；缓冲区 `buffer_get`/`buffer_put` 成对释放。

Lab9 新增 `dentry_transmit_from(ip, offset, dst, len, is_user_dst)` 解决“有效目录项按逻辑流传输”的问题。`offset` 必须是 `sizeof(dentry_t)` 的整数倍，`skip = offset / sizeof(dentry_t)` 表示跳过前 `skip` 个**有效**目录项；扫描时先跳过 `name[0]=='\0'` 的空槽且空槽不消耗 `skip`，随后按剩余长度复制完整 `dentry_t` 到用户缓冲（`uvm_copyout`）或内核缓冲（`memmove`），空间不足以容纳一个完整项即停止，返回实际复制的字节数。原接口 `dentry_transmit(ip, dst, len, is_user_dst)` 保留为 `dentry_transmit_from(ip, 0, ...)` 的包装，从而兼容旧调用语义（每次从头枚举）。

以下为 `dentry_transmit_from` 关键循环节选（省略函数开头的断言、参数检查、`myproc()` 与 `buffer_get` 等前置步骤，关键传输逻辑与源码一致）：

```c
uint32 dentry_transmit_from(inode_t *ip, uint32 offset, uint64 dst,
                            uint32 len, bool is_user_dst)
{
    /* 断言：持有 ip->slk、类型为目录；检查 dst/len/offset 对齐 */
    ...
    uint32 skip = offset / (uint32)sizeof(dentry_t);
    uint32 copied = 0;
    for (uint32 i = 0; i < DENTRY_PER_BLOCK; i++) {
        if (entries[i].name[0] == '\0')
            continue;
        if (skip > 0) {
            skip--;
            continue;
        }
        if ((uint32)sizeof(dentry_t) > len - copied)
            break;
        if (is_user_dst)
            uvm_copyout(p->pgtbl, dst + copied,
                        (uint64)&entries[i], (uint32)sizeof(dentry_t));
        else
            memmove((void *)(dst + copied), &entries[i],
                    (uint32)sizeof(dentry_t));
        copied += (uint32)sizeof(dentry_t);
    }
    buffer_put(buf);
    return copied;
}
```

### 6.2 目录逻辑偏移量与物理 `size`

目录的 `ip->disk_info.size` 是目录块的物理占用长度（包含中间已删除空洞）；而用户通过 `read`/`lseek`/`get_dentries` 看见的是有效目录项组成的逻辑字节流。为此 `dentry_logical_size(ip)` 在 inode 锁下扫描整个块，统计 `name[0] != '\0'` 的有效项数并返回 `count * sizeof(dentry_t)`。`file_read` 的目录分支调用 `dentry_transmit_from(ip, file->offset, ...)` 并按实际复制字节推进 `file->offset`；`file_lseek` 对目录以 `dentry_logical_size(ip)` 作为上界，并对候选偏移按 `sizeof(dentry_t)` 向下取整。这样连续读取同一目录不会重复从第一项开始，删除中间槽位后不会暴露空槽，`lseek` 回到逻辑起点也能重新枚举最新目录内容；`test_3` 在同一 root fd 上 unlink 前后两次 `get_dentries` 均看到最新结果。

### 6.3 相对路径、`.`/`..` 与组件检查

`__path_to_inode(path, name, find_parent_inode)` 支持绝对路径与相对路径：

- 路径非空检查后，首字符 `/` 从 `inode_get(ROOT_INODE)` 取得根引用；否则通过 `myproc()` 取当前进程，若 `cwd == NULL` 返回失败，否则 `inode_dup(p->cwd)` 取得 cwd 引用，因此调用者最终都持有一个需释放的当前 inode 引用。
- 每次解析分量前先跳过连续 `/` 并扫描原始分量到下一个 `/` 或 `\0`，若原始分量长度 `>= MAXLEN_FILENAME`（60）立即 `inode_put(cur)` 返回 `NULL`，避免教师 `get_element` 用 `MIN(len, 59)` 截断后误匹配同前缀短名称。
- `get_element` 跳过前置和后续连续斜杠并提取分量；若返回 `NULL`（路径到达末尾），普通查找返回当前 inode（根路径 `/` 返回根 inode 0），父目录查找返回失败。
- 父目录模式 `find_parent_inode == true` 且当前分量是最后一个普通名称（`*rest == '\0'`）时，当前 inode 即父目录，名称已写入 `name`；先锁当前 inode 确认是目录，保留引用返回父目录。
- 普通逐层查找：锁当前目录，若分量是 `.` 则保持当前 inode 引用不变、解锁后继续下一分量；若为 `..` 则在当前目录查名为 `..` 的 dentry，否则查普通分量；检查查得编号不等于 `INVALID_INODE_NUM` 且小于 `sb.total_inodes`，再 `inode_get(next)`，解锁并 `inode_put(cur)` 后切换到下一 inode。每一步只持有当前目录睡眠锁，避免跨层同时持锁。

### 6.4 `inode_to_path` 反向填充

`inode_to_path(ip, path, len)` 先 `inode_dup(ip)` 保持调用者引用不变。若目标是根 inode，则校验其为目录并令 `len >= 2`，在 `path[len-2] = '/'`、`path[len-1] = '\0'`，返回偏移 `len-2`；调用者用 `path + offset` 得到绝对路径 `/`。对非根目录，从缓冲区末尾放置 NUL 并循环：
1. 锁定当前 inode 确认目录，读取其 `..` 目录项编号，解锁；
2. 校验父编号有效且不等于自身，`inode_get(parent)` 并 `inode_put(cur)`，切换到父 inode；
3. 锁父目录，通过 `dentry_search_2(parent, child_num, name)` 反查子目录名，检查名称长度和缓冲区剩余空间，向前写入 `/` 与名称；
4. 父为根 inode 时解锁释放并返回 `start` 偏移；否则继续向上。过程中有 `max_steps` 步数上限、长度余量检查和失效引用释放，失败返回 `(uint32)-1`。`sys_print_cwd` 使用一页 `pmem_alloc(true)` 缓冲区调用该函数并打印 `path + offset`，不在 4KB 内核栈上分配整页数组。

## 7. 文件创建、硬链接与资源回收

### 7.1 路径创建流程与父目录 `nlink`

`path_create_inode(path, type, major, minor)` 通过 `path_to_parent_inode(path, name)` 取得父目录引用与末级名称，先调用 `component_name_valid(name)` 拒绝空名、`.`、`..`、含 `/` 或长度超限名称。随后在父目录睡眠锁下检查：父必须是目录且 `nlink > 0`（已从目录树删除但仍被 cwd 引用的目录不能再创建子项）；名称在父目录中不得已存在；若创建目录还需检查父 `nlink < 0x7fff` 防止有符号 short 溢出。

在锁内调用 `inode_create(type, major, minor)` 创建子 inode（初始 `nlink=1`、`size=0`、`valid_info=true` 并写回磁盘），再锁子 inode：若为目录，先在子目录中创建 `.`（指向自身编号）和 `..`（指向父编号）目录项；然后调用 `dentry_create(parent, child->inode_num, name)` 把新名称插入父目录。只有该插入成功返回（返回值 0 也是成功，不能用返回值是否为 0 判断）后，才对目录创建执行：

```c
if (type == INODE_TYPE_DIR) {
    parent->disk_info.nlink++;
    inode_rw(parent, true);
}
```

随后解锁子、父目录并 `inode_put(parent)`，返回持有引用的子 inode。若前面任一步在父目录插入之前失败，进入 `fail_child`：删除已创建的 `..`/`.` 目录项（若有），把子 inode `nlink` 置 0 并 `inode_rw(child, true)`，解锁释放子 inode 和父目录，返回 `NULL`。父目录 `nlink` 在实际插入成功后才递增，因此失败分支无需回滚父计数。普通文件和设备文件创建不会触发父目录 `nlink` 增减。

本项目目录链接计数约定与常见 Unix 的“新目录 nlink=2”不同，而是：

- 新目录自身初始 `nlink = 1`（仅由创建时的 `inode_create` 初始化，不为 `.` 额外增加）；
- 每新增一个直接子目录，父目录 `nlink` 加 1，表示子目录 `..` 对父目录的引用；
- 每删除一个直接子目录，父目录 `nlink` 减 1；
- 普通文件、设备文件和普通硬链接的创建/删除不改变父目录 `nlink`。

因此 mkfs 根目录初始 `nlink=1`；`fs_init` 末尾 `device_init()` 首次创建 `/dev` 目录使根目录变为 `nlink=2`；重复 `device_init()` 发现 `/dev` 与六个设备节点已存在，只校验不重创建，故根目录保持 2，设备节点类型为 `INODE_TYPE_DIVICE` 也不改变父目录 `nlink`。这一约定直接解释了官方 `test_2` 中 `file root: type = dir, inum = 0, nlink = 2, size = 448, offset = 0`：根目录有 `.`、`..`、`test_1`～`test_4`、`dev` 共 7 项，`7 * 64 = 448` 字节；根目录只有一个直接子目录 `/dev`，故 `nlink = 1 + 1 = 2`。

### 7.2 硬链接 `path_link`

`path_link(old_path, new_path)` 先解析源路径得到源 inode 引用，再通过 `path_to_parent_inode(new_path, name)` 得到目标父目录引用并校验末级名称合法。锁源 inode 后拒绝目录（只允许普通文件/设备等非目录类型硬链接）、拒绝 `nlink <= 0` 或 `>= 0x7fff`，随后预增 `src->disk_info.nlink++` 并 `inode_rw(src, true)` 写回，记录 `src_num` 后解锁源。然后锁目标父目录，只有在父目录类型为目录、`nlink > 0` 且名称不重复时才 `dentry_create(parent, src_num, name)`；`linked` 为真表示成功。若插入失败（包括目标父目录已删除或重名），重新锁源 inode，若 `nlink > 0` 则递减并 `inode_rw(src, true)` 回滚；最后释放父目录和源引用，成功返回 0，失败返回 `(uint32)-1`。锁序始终避免同时以相反顺序嵌套源和目标父锁：插入阶段仅持父目录锁，源锁已先释放，回滚阶段重新单独获取源锁。

### 7.3 解除链接 `path_unlink`

`path_unlink(path)` 解析父目录和末级名称，要求名称合法（拒绝空名、`.`、`..` 和含 `/` 名称），锁父目录确认类型为目录，并在父目录中查目标编号；若目标不存在、越界、为根 inode 或与父 inode 相同（即 `..`）则拒绝。随后按“父目录先于目标”的锁序 `inode_get(target)` 后锁目标 inode，计算 `bool is_dir = (target->disk_info.type == INODE_TYPE_DIR)`：

- 若是目录，先调用 `directory_is_empty_locked(target)` 扫描目标目录块，忽略 `name[0]=='\0'` 空槽和 `.`/`..`，只要存在其他有效项就拒绝删除；
- 若目标 `nlink <= 0` 拒绝；
- 若是目录且父目录 `nlink < 2`，说明父目录链接计数异常，拒绝删除以防减法下溢。

只有所有检查通过才调用 `dentry_delete(parent, name)`；仅当其返回的目标 inode 编号与预期一致时，执行 `target->disk_info.nlink--` 并写回；若目标是目录，再 `parent->disk_info.nlink--` 并写回。任何失败或拒绝分支都不修改目录项或 nlink。最后依次解锁目标、父目录并 `inode_put(target)`、`inode_put(parent)`；不直接调用 `inode_delete`，若目标 `nlink` 降为 0 且此时恰好是最后一个 inode 引用，`inode_put` 才触发磁盘 inode 和数据块释放。若仍有打开 file 或 cwd 引用，inode 保留在内存并保持有效数据，直到最后一次 `inode_put`；这正是“链接数为 0 不等于数据立即消失”的实现机制。

### 7.4 已删除 `cwd` 与失败边界

删除当前工作目录后，进程 cwd 仍持有一个 inode 引用，此时相对路径可能仍解析到 `nlink == 0` 的目录。本项目在 `path_create_inode` 的父目录检查与 `path_link` 的目标父目录条件中加入 `parent->disk_info.nlink > 0`，拒绝在已删除父目录内创建文件/目录或新硬链接，避免产生无法通过路径访问的孤立项；同时 `path_unlink` 的目录父 nlink 下溢防护、空目录判定、根目录/`.`/`..` 禁止和重名检查都在目录项修改前完成，保证失败不留下半成品。

## 8. 文件对象与文件操作

### 8.1 fd、`file_t`、`inode_t` 与计数关系

| 概念 | 定义位置与容量 | 职责与生命周期 |
| --- | --- | --- |
| fd | `proc_t.open_file[N_OPEN_FILE_PER_PROC]`，`N_OPEN_FILE_PER_PROC = 10` | 进程内下标，0/1/2 初始为标准流；进程释放时逐个 `file_close` |
| file 对象 | `file_t file_table[N_FILE]`，`N_FILE = 128`，`fs.c` | 一次独立 `open` 的运行时对象，含 `ip/readable/writbale/offset/ref`；`file_alloc` 在 `lk_file_table` 下寻找 `ref==0` 槽并设 `ref=1` |
| `file.ref` | `file_t.ref`，`lk_file_table` 保护 | 共享同一 file 的引用数：独立 open 为 1，`dup`/`fork` 递增，`file_close` 递减并在归零时清空槽、`inode_put` |
| `inode.ref` | `inode_t.ref`，`lk_inode_cache` 保护 | 内存 inode 对象引用数；`inode_get`/`inode_dup` 递增，`inode_put` 递减并在归零时使缓存槽有效位失效，可被复用 |
| `nlink` | `inode_disk_t.nlink`，inode 睡眠锁保护并持久化 | 磁盘目录链接数；`link` 增、`unlink` 减；仅在最后 inode 引用释放且 `nlink==0` 时删除磁盘 inode 与数据块 |

独立 open 创建不同的 `file_t`，即使路径指向同一 inode 也拥有各自 offset；`dup` 与 `fork` 通过 `file_dup` 共享同一个 `file_t`，因此共享 offset 且 `file.ref` 增加。权限字段 `readable`/`writbale` 在 file 发布后不再修改，`ref` 与槽位分配由 `lk_file_table` 保护；涉及磁盘或睡眠锁的操作前必须释放该自旋锁。

### 8.2 文件接口实现

- **`file_open(path, mode)`**：先校验路径非空及打开模式合法（只允许 `FILE_OPEN_CREATE | FILE_OPEN_READ | FILE_OPEN_WRITE` 位，拒绝未知位和既不读也不写的模式），然后**先** `file_alloc()` 预留全局 file 槽（全局 128 槽满时在解析路径前就返回 `NULL`，避免全局表耗尽造成创建副作用）。之后 `path_to_inode(path)`；不存在且带 `CREATE` 时 `path_create_inode(path, INODE_TYPE_DATA, ...)`；锁 inode 检查类型与权限：目录拒绝写打开，设备调用 `device_open_check(major, mode)`，其他类型拒绝；解锁后绑定 `ip`、`readable`、`writbale`、`offset=0` 返回。失败路径 `inode_put(ip)`（若有）并 `file_close(file)` 退回预分配引用。
- **`file_close(file)`**：在 `lk_file_table` 下断言 `ref > 0` 并递减；若归零，保存 `ip` 并 `memset` 清空整个 `file_t` 槽，释放自旋锁后 `inode_put(ip)`。
- **`file_dup(file)`**：在 `lk_file_table` 下检查 `ref > 0` 并递增，返回同一 file 指针，不复制 offset，不重复增加 inode 引用。
- **`file_read` / `file_write`**：检查 file/ip 和可读/可写权限，len/dst/src 零值直接返回 0；对普通文件在 inode 睡眠锁内调用 `inode_read_data`/`inode_write_data` 并仅按实际传输字节推进 `file->offset`；对目录调用 `dentry_transmit_from` 并更新 offset，禁止目录写入；对设备先在锁内快照 `major`、立即解锁，再调用 `device_read_data`/`device_write_data`，不修改设备 file offset。权限不足或类型不支持返回 0。
- **`file_lseek`**：拒绝未知 `lseek_flag`，在 inode 睡眠锁下用 `uint64` 计算 SET/ADD/SUB 候选值，SUB 在 `lseek_offset > offset` 时夹到 0，候选超过文件上界时夹到上界（目录上界为有效目录项逻辑大小，普通文件为 `disk_info.size`），目录结果再按 `sizeof(dentry_t)` 向下对齐；写回并返回新 offset，失败返回 `(uint32)-1`。这种“尽力而为”夹取满足教学框架约定，而非 Linux `lseek` 的越界错误语义。
- **`file_get_stat`**：校验参数后在 inode 锁内读取 `type/nlink/size/inode_num` 与当前 `file->offset` 到局部 `file_stat_t` 快照，解锁后再 `uvm_copyout` 写入用户地址，避免持锁复制用户内存；`sys_fstat` 在调用前已验证用户缓冲区写权限。

### 8.3 共享 offset 的同步与引用变化示例

同一 file 被多个 fd 共享时，读写、`lseek`、`fstat` 都在同一 inode 睡眠锁内完成“读取 offset → 操作 → 按实际字节更新 offset”或读取快照，避免丢失更新；`lk_file_table` 不跨越睡眠锁等待或磁盘 I/O。独立 open 的 offset 隔离，`dup`/fork 共享 offset。

以下为阶段 2 内核级测试实际验证的 `file.ref` 变化序列（`AI-20261223-13`，日志输出 `REF_SEQ 1 2 4`、`REF_SEQ 2`、`REF_SEQ 0`），不属于正式自主测试：父进程对一个普通文件执行一次独立 `open` 得到 fd3（`file.ref=1`），随后 `dup(fd3)` 得到 fd4（共享同一 file，`file.ref=2`，inode 引用未增加），再 `fork()` 产生一个子进程；子进程继承两个 fd，对每个有效 fd 调用 `file_dup`，`file.ref` 变为 4；测试模拟子进程进入 ZOMBIE 后由父进程 `wait()` 回收，`proc_wait` 对子进程两个 fd 分别 `file_close`，`file.ref` 降为 2；父进程最后关闭 fd3、fd4，`file.ref` 依次降为 1、0，归零时清空 file 槽并 `inode_put`。前提是没有第三个进程/其他 fd 再引用同一 file，且每次关闭均通过正常 `sys_close`/`proc_wait` 路径释放：

| 阶段 | 动作 | `file.ref` |
| --- | --- | --- |
| 初始 | 父进程 `open` 得到 fd3 | 1 |
| 复制 | 父进程 `dup(fd3)` 得到 fd4 | 2 |
| 继承 | 父进程 `fork()` 子进程继承 fd3/fd4 | 4 |
| 子进程回收 | 父进程 `wait()` 回收子进程，两次 `file_close` | 2 |
| 父关闭 | 父进程关闭 fd3、fd4，两次 `file_close` | 1 → 0 |

全局 `file_table` 与进程 `open_file` 表是两层不同容量：全局表耗尽由 `file_open` 的 `file_alloc()` 预分配防止在路径解析/创建前失败；进程表耗尽由 `sys_open` 在调用 `file_open` 前使用 `find_free_fd` 预检查防止 `OPEN_CREATE` 创建磁盘文件（详见第 14 节问题 4、8 与第 16 节自主测试）。

## 9. 设备文件管理

设备文件使用 inode 的 `type = INODE_TYPE_DIVICE`（项目中该宏拼写为 `DIVICE`），主要使用主设备号 `major`，次设备号统一 `INODE_MINOR_DEFAULT=1`。全局数组 `device_t device_table[N_DEVICE]`（16 项）按主设备号注册，每项保存名称及读/写回调：

| 主设备号/节点 | 类型 | 回调行为 |
| --- | --- | --- |
| 2 `/dev/stdin` | 只读 | `device_stdin_read` → `cons_read`，阻塞读取一行 |
| 3 `/dev/stdout` | 只写 | `device_stdout_write` → `cons_write` |
| 4 `/dev/stderr` | 只写 | `device_stderr_write` 先 `printf("ERROR: ")` 再 `cons_write` |
| 5 `/dev/zero` | 只读 | `device_zero_read` 用临时内核页零流按块复制，返回写入字节数 |
| 6 `/dev/null` | 可读可写 | 读返回 0，写返回 len |
| 7 `/dev/gpt0` | 只写 | 最多接受 127 字节，按预设问题输出回应或 `Sorry, I can not understand it.` |

`device_init()` 在 `fs_init()` 末尾调用：先 `memset(device_table, 0, ...)` 并用 `device_register(index, name, read, write)` 写入六个设备（校验 index/name，有界复制名称并补 NUL）；然后 `device_ensure_dev_dir()` 查找 `/dev`，不存在时调用 `path_create_inode("/dev", INODE_TYPE_DIR, ...)` 创建并 `inode_put`，存在时锁 inode 校验类型为目录；`device_ensure_node(path, major)` 对六个节点逐一查找，不存在时以 `INODE_TYPE_DIVICE` 和对应 major 创建，存在时锁 inode 校验类型、major、minor 均匹配，不重复创建目录项或增加链接数。因此重复调用 `device_init()` 是幂等的，首次创建 `/dev` 只会自然令根目录 `nlink` 从 1 增加到 2。

`device_open_check(major, open_mode)` 依次检查：major 必须在 `(INODE_MAJOR_DEFAULT, N_DEVICE)` 范围内且对应 `device_table[major].name[0] != '\0'`；打开模式只允许 `FILE_OPEN_READ | FILE_OPEN_WRITE | FILE_OPEN_CREATE` 位，拒绝未知位以及既不含 READ 也不含 WRITE 的模式；若请求读则设备必须有 `read` 回调，若请求写必须有 `write` 回调。`device_read_data`/`device_write_data` 分别以 `FILE_OPEN_READ`/`FILE_OPEN_WRITE` 复查权限后转发到回调。设备回调根据 `is_user_dst`/`is_user_src` 选择 `uvm_copyout`/`uvm_copyin` 与内核 `memmove`，不直接依赖用户地址映射；设备文件读取不更新普通文件 offset，因此 `/dev/zero` 可连续返回零流。

阻塞读取的锁边界在 `file_read` 的设备分支中体现：先 `inode_lock(ip)` 读取 major，然后立即 `inode_unlock(ip)` 再调用 `device_read_data`；`cons_read` 只持有 `cons.lk` 并在缓冲为空时通过 `proc_sleep(&cons.read_idx, &cons.lk)` 释放它。因此等待 stdin 输入期间不占 inode 睡眠锁，其他线程/进程仍能访问该设备 inode 元数据，也不会阻塞整个文件系统。`device_stderr_write` 的 `ERROR: ` 前缀是正常设备行为，`test_1` 中的 `ERROR: ECNU9` 与自主测试中的 `ERROR: stderr_ready` 都属于预期演示，不是内核错误。

## 10. 进程与文件系统资源生命周期

### 10.1 初始化、首进程与标准流

`proc_init()` 初始化 `pid_lk`、`wait_lk`、`global_pid=1`、调度起点和所有 `proc_list` 槽位：每个 PCB 的 `p->lk`、状态 `UNUSED`、父子/退出码/睡眠字段、页表/堆顶/`heap_base`/`ustack_npage`/`mmap`/`tf`/`kstack`/上下文、`cwd = NULL` 以及 `open_file[0..9] = NULL` 都清零。`proc_alloc()` 复用 UNUSED 槽位并加锁返回，重新初始化上述资源字段，分配新 pid，清空 `cwd` 和 `open_file`，用 `pmem_alloc(false)` 获取清零 trapframe，设置内核栈 `KSTACK(i)` 与 `ctx.ra = proc_return`、`ctx.sp = kstack + PGSIZE`；状态由调用者在资源齐全后置为 RUNNABLE。

首进程 `proczero` 由 `proc_make_first()` 创建：建立独立页表、映射用户栈一页、把嵌入的 `initcode` 复制到 `USER_BASE` 页并设 `heap_top=heap_base=USER_BASE+PGSIZE`、tf 入口为 `USER_BASE`、用户栈顶 `TRAPFRAME`，然后发布 RUNNABLE。调度器首次切入后 `proc_return()` 检查当前锁并释放 `p->lk`，对 pid 1 调用 `fs_init()` 完成文件系统/设备初始化，再调用 `proc_init_first_files(p)`：取得根目录 inode 引用赋给 `p->cwd`，依次以 `FILE_OPEN_READ` 打开 `/dev/stdin`、以 `FILE_OPEN_WRITE` 打开 `/dev/stdout` 与 `/dev/stderr` 放入 fd 0、1、2；任一打开失败时关闭已打开的标准 file、释放 cwd 并 panic。随后 `trap_user_return()` 通过跳板返回 U-mode，`initcode` 即拥有 cwd 根目录与标准输入输出。

### 10.2 fork 继承

`proc_fork()` 使用 `wait_lk` 保护父子关系与 wait 扫描，先锁 `wait_lk` 再 `proc_alloc()` 取得子进程及子进程锁。子进程设置父指针并复制父名称；通过 `proc_pgtbl_init` 建立独立用户页表和 trapframe 映射，`uvm_copy_pgtbl(parent->pgtbl, child->pgtbl, parent->heap_top, parent->ustack_npage, parent->mmap)` 逐页复制用户代码/数据/堆、已分配用户栈页和全部 mmap 页面并保留各页 PTE 权限；复制 `heap_top`、`heap_base`、`ustack_npage`，`proc_copy_mmap` 深拷贝 mmap 描述链表（不重复映射物理页）。`memmove(child->tf, parent->tf, sizeof(trapframe_t))` 继承用户寄存器现场后把 `child->tf->a0 = 0` 作为 fork 返回值。资源继承阶段：父 `cwd` 非空时 `inode_dup(parent->cwd)` 放入子 `cwd`；逐槽检查父 `open_file[i]`，非空则 `file_dup` 放入子同一下标，空槽保持 NULL。所有资源就绪后才将子状态置 RUNNABLE，释放子锁和 `wait_lk` 返回子 pid。这个过程保证子进程与父进程共享 file 对象（共享 offset 与 file.ref）但拥有独立地址空间和 cwd 引用。

### 10.3 exit、wait 与锁外资源回收

`proc_exit(exit_code)` 断言非 `proczero`，按 `wait_lk → p->lk` 顺序加锁，设置 `exit_code` 和 `ZOMBIE`，调用 `proc_reparent(p)` 将所有以当前进程为父的子进程改认 `proczero` 为父（若有僵尸子进程则唤醒 `proczero`），然后若父进程存在则锁父进程并 `proc_try_wakeup(parent)`；释放 `wait_lk` 后保持当前 `p->lk` 调用 `proc_sched()` 切出 CPU，不再返回用户态。

`proc_wait(user_addr)` 在 `wait_lk` 下扫描所有子进程（每次只临时获取子进程锁 `c->lk`）。若发现某个子进程处于 ZOMBIE：

1. 在持 `wait_lk` 和 `c->lk` 时保存 `pid`、`exit_code`；
2. 用局部数组 `file_t *files[N_OPEN_FILE_PER_PROC]` 逐个保存 `c->open_file[j]` 并把子进程槽位清为 NULL；取出 `cwd` 并把 `c->cwd = NULL`；
3. 调用 `proc_free(c)`：在仍持锁状态下断言 `cwd/open_file` 已清空，调用 `uvm_destroy_pgtbl(c->pgtbl)` 销毁子地址空间（其中 trapframe 由页表路径释放，物理页和页表页回收），遍历释放子 mmap 描述节点，清空子 PCB 字段并最后把状态置回 UNUSED，防止其他核提前复用；
4. 依次释放 `c->lk` 与 `wait_lk`；
5. 解锁后才执行 `uvm_copyout(parent->pgtbl, user_addr, &exit_code, ...)`（`user_addr==0` 时忽略），然后逐槽 `file_close(files[j])`（非空），最后 `inode_put(cwd)`，返回子 pid。

这种“锁内摘取/清空 PCB 与子资源、解锁后执行可能睡眠或磁盘 I/O 的 `file_close`/`inode_put`/`uvm_copyout`”设计避免了三类问题：

- **自旋锁下睡眠/磁盘 I/O**：`file_close` 最后引用释放会调用 `inode_put`，可能获取 inode 睡眠锁并在 `nlink==0` 时删 inode/释放数据块；在 `wait_lk`/`c->lk` 自旋锁下执行会违反锁规则并造成调度问题。因此必须在解锁后执行，并且释放前不再访问子 PCB 字段，避免 PCB 被重新分配造成 use-after-free。
- **引用泄漏**：子进程所有有效 fd 和 cwd 都在清空 PCB 前复制到局部变量，随后一一 `file_close`/`inode_put`；即使多个 fd 共享同一 file，也按每个 fd 分别释放一次引用，最后把 inode 引用归零。
- **锁顺序一致性**：全局遵循 `wait_lk → 子进程锁`；`proc_exit` 中 `wait_lk → p->lk → 目标进程锁`；`proc_sleep` 在持条件锁时获取 `p->lk`、登记睡眠对象后释放条件锁再切换，唤醒后重新获取条件锁。`proc_sleep`/`proc_wakeup` 也让控制台等模块能在自旋锁保护下安全睡眠与唤醒。

## 11. ELF 装载与 `exec` 提交式替换

### 11.1 ELF 格式与教师 helper

用户测试 ELF 是 RISC-V 64 位小端可执行文件，`elf_header_t` 含 `magic = ELF_MAGIC (0x464C457F)`、类型/机器/版本、入口 `entry`、程序头表偏移 `ph_off`、表项大小 `ph_ent_size`、表项数 `ph_ent_num` 等；每个 `program_header_t` 含 `type`、`flags`（`ELF_PROG_FLAG_READ/WRITE/EXEC`）、文件偏移 `off`、虚拟地址 `va`、`file_size`、`mem_size` 等。教师已提供三个 helper：

- `load_segment(ip, pgtbl, seg_start, va_start, len)`：断言 `va_start` 页对齐，按页 `vm_getpte` 查目标页物理地址，用 `inode_read_data` 把 inode 中 `[seg_start, seg_start+len)` 逐页读入；只读 `file_size` 部分，`mem_size` 中超出部分依赖 `pmem_alloc` 清零。
- `prepare_heap(new_pgtbl, ip, eh)`：遍历 program header 表，跳过非 `ELF_PROG_LOAD`；检查 `mem_size >= file_size`、`va + mem_size` 不溢出、`va` 页对齐；把 flags 转为 `PTE_R/PTE_W/PTE_X` 后调用 `uvm_heap_grow(new_pgtbl, old_heap_top, ph.va + ph.mem_size - old_heap_top, perm)`（该函数内部带 `PTE_U`），要求返回值等于 `ph.va + ph.mem_size`；随后调用 `load_segment`。helper 读失败返回 `(uint64)-1`，内部不一致可能 panic/assert，本组保持 helper 原语义，不重写其 panic 处理。
- `prepare_stack(new_pgtbl, argv, &argc)`：分配并映射 `TRAPFRAME - PGSIZE` 一页用户栈（`PTE_R|PTE_W|PTE_U`），从栈顶 `TRAPFRAME` 向下按 16 字节对齐放置每个参数 NUL 结尾字符串，记录 `sp_list[argc` 地址，并在下方对齐放置以 NULL 结尾的 `uint64` 指针数组；空间不足或参数超过 `ELF_MAXARGS` 返回 `(uint64)-1`，成功返回 `sp` 和 `argc`。`argv` 指向内核地址，`uvm_copyout` 将字符串与指针数组复制到新页表。

### 11.2 `sys_exec` 从旧地址空间安全复制参数

`sys_exec` 必须在新页表建立前从**旧用户页表**复制所有输入，因为一旦 `proc_exec` 提交新地址空间后旧用户地址就失效。实现要点：

1. `arg_uint64(0/1)` 读取 `path` 与 `argv` 用户地址，空指针直接失败；`char path[STR_MAXLEN + 1]`（128 字节）放在内核栈，用 `copy_user_string(old_pgtbl, path_addr, path, sizeof(path))` 按字节安全复制。
2. `copy_user_string` 先清零目标缓冲区，再对每个字节调用 `user_range_readable`（该函数通过 `vm_getpte` 检查地址范围、无溢出、逐页 `PTE_V`、叶子、`PTE_U` 与 `PTE_R`）后才 `uvm_copyin` 一字节，只有容量内读到 NUL 才成功；避免 `uvm_copyin_str` 达到上限不保证终止后误用 `strlen`，也避免非法用户地址触发 `uvm_copyin` 的 assert。
3. 参数总缓冲用 `pmem_alloc(true)` 申请一页内核内存 `argbuf`，切成 `ELF_MAXARGS = 32` 个 `ELF_MAXARG_LEN = PGSIZE / 32 = 128` 字节槽位；内核栈只放小型 `char *kargv[ELF_MAXARGS + 1]`（33 个指针）和 `path` 数组，不在 4 KB 内核栈上放整页数据。
4. 用 `copy_user_u64` 逐个读取 8 字节用户指针，最多读 32 个：遇到 NULL 结束并记录 `argc`；每个非空指针指向的字符串用 `copy_user_string(..., slot, ELF_MAXARG_LEN)` 复制，容量内无 NUL 或指针不可读均失败；若 32 个都非空，则额外读取第 33 个指针（索引 32）并要求其为 NULL，防止越界写入槽位或漏检未终止数组。
5. 任一失败路径或 `proc_exec` 返回后（无论成功或失败）都 `pmem_free(argbuf, true)` 释放临时内核页；`kargv` 中 NULL 结尾后调用 `proc_exec(path, kargv)`；成功后 `proc_exec` 返回 `argc`，sys_exec 返回该值，失败返回 `(uint64)-1`。提交后不再访问任何旧用户地址。

### 11.3 `proc_exec` 新资源构造与唯一提交点

`proc_exec(path, argv)` 主控制逻辑如下：

1. 分配清零 `new_tf = pmem_alloc(false)`，调用 `proc_pgtbl_init((uint64)new_tf)` 建立新顶级页表并映射 `TRAPFRAME → new_tf` 与 `TRAMPOLINE → trampoline`；从此刻起 `new_tf` 由该新页表拥有，失败回收时必须由 `uvm_destroy_pgtbl(new_pgtbl)` 释放，不能单独 `pmem_free(new_tf)`，否则重复释放。
2. `path_to_inode(path)` 取得 ELF inode 引用并加 `inode_lock`；检查 `disk_info.type == INODE_TYPE_DATA`、`ip->disk_info.size >= sizeof(elf_header_t)` 且 `inode_read_data` 读满头部、`magic == ELF_MAGIC`、`ph_ent_size == sizeof(program_header_t)`、`ph_ent_num != 0`，用 `uint64` 计算 `ph_bytes = ph_ent_num * sizeof(program_header_t)` 并检查 `ph_off <= size` 且 `ph_bytes <= size - ph_off` 防止算术溢出和读越界。若非法，解锁 `inode_put` 后跳转 `fail_pgtbl`。
3. 持 inode 锁调用教师 `prepare_heap(new_pgtbl, ip, &eh)`（其中已调用 `load_segment`，不重复调用）；通过 `inode_unlock(ip)` 和 `inode_put(ip)` 释放 ELF 引用后判断 `new_heap_top == (uint64)-1`，失败走 `fail_pgtbl`。
4. 检查 `new_heap_top > USER_BASE`，入口地址 `eh.entry` 必须在 `[USER_BASE, new_heap_top)` 且 `< VA_MAX`；再用 `vm_getpte(new_pgtbl, eh.entry, false)` 不创建映射地查询入口页 PTE，要求 PTE 非 NULL、`PTE_V`、叶子节点、`PTE_U`、`PTE_X`（不要求可写，避免把数据页或缺少执行权限/用户权限的页当作入口）。失败跳 `fail_pgtbl` 保留旧进程。
5. 调用 `prepare_stack(new_pgtbl, argv, &argc)`，返回值 `new_sp == (uint64)-1` 失败跳 `fail_pgtbl`。
6. **唯一提交点**：所有可能失败步骤已结束后，在 `new_tf` 中设置 `user_to_kern_epc = eh.entry`、`sp = new_sp`、`a1 = new_sp`（argv 数组起点）、`a0 = argc`；保存 `old_pgtbl = p->pgtbl`、`old_mmap = p->mmap`，一次性替换 `p->pgtbl = new_pgtbl`、`p->tf = new_tf`、`p->heap_top = p->heap_base = new_heap_top`、`p->ustack_npage = 1`、`p->mmap = NULL`；从 path 最后一个 `/` 后提取 basename，用公开的 `proc_set_name` 有界写入 `p->name[PROC_NAME_LEN=16]` 并保证 NUL。pid、父子关系、cwd、全部已打开 fd 保持不变。
7. 提交后 `uvm_destroy_pgtbl(old_pgtbl)` 销毁旧页表（包含释放旧唯一 trapframe 页、用户段/栈/旧 mmap 页面并递归释放页表页），随后遍历 `old_mmap` 链表，先保存 `next` 再 `mmap_region_free(m)` 归还描述节点，不重复释放已由旧页表释放的物理页；返回 `argc`。

失败路径 `fail_pgtbl` 只执行 `uvm_destroy_pgtbl(new_pgtbl)` 并返回 `-1`，旧页表、旧 tf、旧堆栈、旧 mmap 与旧进程寄存器现场均未修改；`sys_exec` 返回 `(uint64)-1`，`syscall()` 把 `-1` 写回旧 tf 的 `a0`，旧程序继续执行。

```mermaid
flowchart TD
    A["sys_exec：旧页表复制 path、argv 指针数组、参数串<br/>临时 argbuf 一页，失败均释放"] --> B["proc_exec：分配新 tf，proc_pgtbl_init 建新页表"]
    B --> C{"path_to_inode 成功?"}
    C -->|"否"| F["fail_pgtbl：销毁新页表，返回 -1<br/>旧进程不动"]
    C -->|"是"| D["inode_lock 检查普通文件、ELF header、程序头表范围"]
    D --> E{"校验合法?"}
    E -->|"否"| G["解锁并 inode_put 后转失败"]
    G --> F
    E -->|"是"| H["prepare_heap 装载各段（内部 load_segment）"]
    H --> I["解锁并 inode_put ELF inode"]
    I --> J{"prepare_heap 成功?"}
    J -->|"否"| F
    J -->|"是"| K["检查入口地址范围及 PTE V/U/X"]
    K --> L{"入口合法?"}
    L -->|"否"| F
    L -->|"是"| M["prepare_stack 写入参数串与指针数组"]
    M --> N{"stack 成功?"}
    N -->|"否"| F
    N -->|"是"| O["唯一提交点：设置新 tf epc/sp/a1/a0<br/>切换 pgtbl、tf、heap_base、heap_top、ustack_npage、mmap、name"]
    O --> P["uvm_destroy_pgtbl 销毁旧页表<br/>按 next 释放旧 mmap 描述节点"]
    P --> Q["返回 argc；syscall 重新取得当前 tf 写入 a0"]
```

### 11.4 trapframe 归属与 `syscall` 分发刷新

`proc_pgtbl_init(trapframe)` 把 trapframe 页映射在用户页表 `TRAPFRAME` 虚拟页（仅 S-mode 使用，映射权限 `PTE_R|PTE_W` 不含 `PTE_U`），`uvm_destroy_pgtbl` 先解除 `TRAPFRAME` 映射并 `freeit=true` 释放 trapframe 物理页，再解除共享 `TRAMPOLINE`（`freeit=false`）并递归销毁页表。这样新 tf 从 `proc_pgtbl_init` 起就归新页表所有；提交前失败由 `fail_pgtbl` 释放一次，成功提交后旧 tf 随旧页表释放一次。`syscall()` 不能在调用服务函数前缓存 `p->tf` 并在返回后写该旧指针，因为 `exec` 成功后当前进程的 `p->tf` 已替换；分发末尾关键代码如下（节选）：

```c
uint64 ret = syscalls[sys_num]();
p = myproc();
p->tf->a0 = ret;
```

`trap_user_handler()` 只在 `scause == 8`（U-mode ecall）分支执行 `tf->user_to_kern_epc += 4`，该旧 pc 仅用于普通系统调用返回；`exec` 成功后新 tf 的 `user_to_kern_epc` 已是新 ELF 入口，`trap_user_return()` 每次重新通过 `myproc()->tf` 取得当前 trapframe，设置 `user_to_kern_satp/sp/trapvector/hartid`、设置 `sstatus` 与 `w_sepc(tf->user_to_kern_epc)`，通过高地址 `user_return` 切到 `MAKE_SATP(p->pgtbl)` 返回用户态，因此无需也不应使用旧 tf 或修改新入口。

## 12. 系统调用与用户态程序运行

### 12.1 22 个系统调用概览

| 编号 | 用户接口 | 参数（用户态声明） | 内核返回约定 |
| --- | --- | --- | --- |
| 1 | `sys_brk` | `uint64 new_heap_top`（0 查询） | 新堆顶 / `(uint64)-1` |
| 2 | `sys_mmap` | `uint64 start, uint32 len` | 映射起始地址 / `(uint64)-1` |
| 3 | `sys_munmap` | `uint64 start, uint32 len` | 0 / `(uint64)-1` |
| 4 | `sys_fork` | 无 | 子 pid / `-1` |
| 5 | `sys_wait` | `uint32 *exit_state` | 子 pid / `-1` |
| 6 | `sys_exit` | `uint32 exit_state` | 不返回 |
| 7 | `sys_sleep` | `uint32 ntick`（内核按 uint64 读） | 0 |
| 8 | `sys_getpid` | 无 | 当前 pid |
| 9 | `sys_exec` | `char *path, char **argv` | argc / `(uint64)-1` |
| 10 | `sys_open` | `char *path, uint32 open_mode` | fd / `(uint64)-1` |
| 11 | `sys_close` | `uint32 fd` | 0 / `(uint64)-1` |
| 12 | `sys_read` | `uint32 fd, uint32 len, void *addr` | 实际字节数 / 0 |
| 13 | `sys_write` | `uint32 fd, uint32 len, void *addr` | 实际字节数 / 0 |
| 14 | `sys_lseek` | `uint32 fd, uint32 offset, uint32 flag` | 新 offset / `(uint64)-1` |
| 15 | `sys_dup` | `uint32 fd` | 新 fd / `(uint64)-1` |
| 16 | `sys_fstat` | `uint32 fd, file_stat_t *stat` | 0 / `(uint64)-1` |
| 17 | `sys_get_dentries` | `uint32 fd, dentry_t *buf, uint32 buf_len` | 目录字节数 / `(uint64)-1` |
| 18 | `sys_mkdir` | `char *path` | 0 / `(uint64)-1` |
| 19 | `sys_chdir` | `char *new_path` | 0 / `(uint64)-1` |
| 20 | `sys_print_cwd` | 无 | 0 / `(uint64)-1` |
| 21 | `sys_link` | `char *old_path, char *new_path` | 0 / `(uint64)-1` |
| 22 | `sys_unlink` | `char *path` | 0 / `(uint64)-1` |

系统调用号在 `src/kernel/syscall/type.h` 与 `src/user/syscall_num.h` 一致；`syscall.c` 中 `syscalls[SYS_MAX_NUM + 1]`（23 项）完整注册 1～22，无 NULL 项；`syscall()` 先校验 `tf->a7` 在 `[0, SYS_MAX_NUM]` 内且表项非 NULL，否则打印 `unknown syscall` 并 panic，再调用对应服务函数。注意 `sys_get_dentries`、`sys_read`/`sys_write` 的参数顺序不同：`read/write` 为 `(fd, len, addr)`，`get_dentries` 为 `(fd, addr, buf_len)`，用户 wrapper 与内核 `arg_*` 读取均按实际顺序编号，避免将地址截断为 32 位。

### 12.2 9～22 号实现要点

- **`sys_open`**：用 `copy_user_arg_string` 读取有界路径，读取 `open_mode` 后先用 `myproc()` 的 `find_free_fd()` 预检查进程 fd 槽；有空闲才调用 `file_open(path, mode)`，随后 `alloc_fd(file)`；若二次分配失败仍 `file_close(file)` 回滚。返回最低空闲 fd 或 `-1`。
- **`sys_close`**：`arg_fd(0, &fd, &file)` 同时验证范围和 `open_file[fd] != NULL`，随后 `p->open_file[fd] = NULL`，再 `file_close(file)`；无效 fd/重复关闭返回 `-1`，不影响其他槽。
- **`sys_lseek`**：`arg_fd` 验证 fd，读取 `uint32 offset/flag`，调用 `file_lseek`；把 `(uint32)-1` 显式转换为 `(uint64)-1`，成功返回新 offset。
- **`sys_dup`**：`arg_fd` 取源 file，`file_dup` 增加共享引用，`alloc_fd` 分配新槽；若 `alloc_fd` 返回 `(uint32)-1` 则 `file_close(new_file)` 抵消此次引用增加，保留原 fd；成功返回新 fd。
- **`sys_fstat`**：`arg_fd` + `arg_uint64` 读取 64 位用户地址，`user_range_accessible(p->pgtbl, addr, sizeof(file_stat_t), PTE_W)` 验证可写后调用 `file_get_stat`，失败返回 `(uint64)-1`。
- **`sys_get_dentries`**：`arg_fd` + `arg_uint64(1)` 地址 + `arg_uint32(2)` 长度；要求 file 可读，`buf_len != 0` 时校验 `PTE_W`；加 inode 锁要求 `INODE_TYPE_DIR`，调用 `dentry_transmit(ip, addr, buf_len, true)` 从头收集完整有效项，解锁返回实际字节数；错误返回 `-1`，`buf_len==0` 返回 0。每次不依赖 file->offset，故同一 root fd 在删除前后枚举都能看到最新目录。
- **`sys_mkdir`**：有界复制路径后调用 `path_create_inode(path, INODE_TYPE_DIR, INODE_MAJOR_DEFAULT, INODE_MINOR_DEFAULT)`，成功对返回的目录 inode 执行 `inode_put` 释放临时引用并返回 0，失败返回 `-1`。
- **`sys_chdir`**：复制路径，`path_to_inode` 取得新引用，锁目标确认是目录后解锁；再替换 `p->cwd = target`，最后 `inode_put(old)`；路径不存在或目标非目录时释放新引用/直接失败，原 cwd 保持不变。
- **`sys_print_cwd`**：`pmem_alloc(true)` 申请一页内核缓冲，调用 `inode_to_path(p->cwd, path, PGSIZE)`，先判断 `(uint32)-1` 及偏移范围，再用固定格式 `printf("current work directory = %s\n", path + offset)` 输出；空 cwd、路径转换失败、打印完成所有出口都 `pmem_free` 释放该页，避免 4KB 内核栈放整页数组。
- **`sys_link` / `sys_unlink`**：分别独立有界复制两条/单条路径（保证 NUL），调用 `path_link`/`path_unlink`，将 uint32 的 0/-1 显式转换为 `0`/`(uint64)-1`。

### 12.3 用户字符串与用户缓冲区检查

`syscall.c` 保留教师 `arg_str`（基于 `uvm_copyin_str`）供接口兼容；本组新增的路径/exec 参数使用 `sysfunc.c` 内的安全复制函数，`sys_read/sys_write/sys_fstat/sys_get_dentries` 使用统一的用户地址区间检查：

```c
static bool user_range_accessible(pgtbl_t pgtbl, uint64 addr, uint64 len,
                                  int required_perm)
{
    if (pgtbl == NULL || len == 0 || addr >= VA_MAX || len > VA_MAX - addr)
        return false;
    uint64 end = addr + len;
    if (end < addr)
        return false;
    uint64 need = (uint64)required_perm;
    for (uint64 va = ALIGN_DOWN(addr, PGSIZE); va < end; va += PGSIZE) {
        pte_t *pte = vm_getpte(pgtbl, va, false);
        if (pte == NULL || (*pte & PTE_V) == 0 || PTE_CHECK(*pte) ||
            (*pte & PTE_U) == 0 || (*pte & need) != need)
            return false;
    }
    return true;
}
```

判定条件是 `addr < VA_MAX`、`len <= VA_MAX - addr` 防加法溢出，再按页检查 PTE 存在、有效、叶子、具有 `PTE_U` 及 `required_perm` 全部权限。`user_range_readable()` 是其 `PTE_R` 包装，供 `sys_exec` 的参数复制使用；`sys_read` 检查目标缓冲 `PTE_W`，`sys_write` 检查源缓冲 `PTE_R`，`sys_fstat` 检查 `file_stat_t` 输出缓冲 `PTE_W`，`sys_get_dentries` 在非零长度时检查输出缓冲 `PTE_W`。`len == 0` 的 read/write 直接返回 0；非法 fd、非法地址或权限不足按接口返回 0（read/write）或 `-1`（fstat/get_dentries），校验在调用底层文件/设备操作之前，因此不推进文件 offset、不触发 `uvm_copyin/out` 的 assert/panic，也不执行实际 I/O。底层 `uvm_copyin`/`uvm_copyout` 仍保留原有逐页拷贝和合法栈扩展语义。

### 12.4 从 `ecall` 到 `initcode → fork → exec → test → exit → wait`

用户程序在 U-mode 执行 `ecall`（a7=调用号，a0～a5=参数），`user_vector` 把通用寄存器保存到 `sscratch` 指向的 trapframe，切换到内核栈、tp 和内核页表后进入 `trap_user_handler`。handler 断言来自 U-mode 且中断关闭，记录 `sepc` 到 `user_to_kern_epc`，切换 `stvec` 为内核入口，识别完整 `scause`：

- 中断（时钟/UART）调用对应 handler，不修改保存 pc；
- `scause==8` 时先将旧 pc 前移 4 字节再调用 `syscall()`，服务函数的返回值写入当前 `p->tf->a0`；若期间执行了 `exec`，`syscall()` 重新获取的 `p->tf` 是新 tf，随后 `trap_user_return` 也从新 tf 取入口和寄存器；
- load/store page fault（13/15）尝试 `uvm_ustack_grow` 扩展合法用户栈，成功保持原 pc 重试，失败打印并 panic；其他异常打印后 panic。

典型测试流程：内核创建 `proczero` 运行嵌入的 `initcode`；`initcode` 调用 `SYS_fork` 产生子进程，子进程打印测试入口并按 `path/argv` 调用 `SYS_exec` 进入 `test_1`～`test_4`；测试程序运行、读写文件/设备或交互，最后 `SYS_exit(0)` 进入 `proc_exit` 成为 ZOMBIE；父 `initcode` 早已阻塞在 `SYS_wait`，被唤醒后由 `proc_wait` 回收子进程并按退出码判断：pid 匹配且 `exit_state==0` 时输出 `======== test sucess ========`，否则输出 `======== test fail   ========`；之后 `initcode` 进入 `while(1)` 自旋，因此测试脚本在读取成功横幅后主动退出 QEMU。

## 13. 用户程序构建与文件系统镜像生成

### 13.1 链接脚本与用户 ELF

- **`src/loader/kernel.ld`**：内核基址 `0x80000000`；`.text` 之后把 `trampsec` 放在页对齐的 1 页内并断言 `_trampoline` 占满且不超过 `0x1000` 字节，定义 `KERNEL_DATA`；随后是 `.rodata/.data/.bss`，`ALIGN(4096)` 后定义 `ALLOC_BEGIN`，`ALLOC_END = 0x80000000 + 128M`。Lab9 合并时把原根目录 `kernel.ld` 移动到 `src/loader/kernel.ld` 并更新 Makefile 路径。
- **`src/loader/user.ld`**：`OUTPUT_ARCH(riscv)`、`ENTRY(main)`，基址 `. = 0x1000`；`.text` 起始于 `USER_BASE=0x1000`，`.rodata` 结束后按 `0x1000` 对齐，因此数据/`bss` 段通常从 `0x2000` 开始且与代码/只读段页分离，便于不同段拥有不同 PTE 权限（实测 `test_1` ELF 的 LOAD `R E` 在 `0x1000`、LOAD `RW` 在 `0x2000`）。`.data`/`.bss` 内部按 16 字节对齐。

### 13.2 `initcode.h` 与 `mkfs`

Makefile 将用户源分为：`initcode.c`（特殊启动程序）、`syscall.c`/`help.c`（通用库）、其它 `*.c`（测试程序如 `test_1.c`～`test_4.c`）。普通用户 ELF 由 `ld -T src/loader/user.ld test_%.o initcode?`（实际为 `$(LD) $(LDFLAGS) -T $(USER_LD) $< $(USER_LIB_OBJ) -o $@`）链接而来。`initcode.c` 不直接做成普通 ELF，而是：

```text
initcode.o
  → ld -N -e main -Ttext 0 -o target/user/initcode.out
  → objcopy -S -O binary target/user/initcode
  → xxd -i ... > src/user/initcode.h
```

`proc.c` 包含该生成头文件，使用 `target_user_initcode` 与 `target_user_initcode_len` 在 `proc_make_first` 中复制到用户页。`mkfs` 由主机 `gcc -Werror -Wall` 编译，读取每个 `target/user/*.elf`，以 basename 第一个 `.` 前的名称（如 `test_1.elf` → `test_1`）创建根目录项并写入文件内容；根目录初始只有 `.`、`..` 两项，`./dev` 与六个设备节点在首次启动 `fs_init` 时由内核动态创建。`mkfs` 采用简化结构：每个文件只启用直接索引 `index[0..9]`（最多 10 块、40960 字节），不启用间接索引；`block_rw` 使用 `off_t` 计算偏移以正确访问约 5 GiB 镜像。

### 13.3 为什么切换测试需要干净构建

Makefile 虽然为 C 编译加入 `-MD`，但没有显式 `-include` 并使用生成的 `.d` 依赖文件；`proc.c` 依赖的是生成的 `src/user/initcode.h`，而 Makefile 没有把 `initcode.h` 列为 `proc.o` 的显式依赖。如果只改 `src/user/initcode.c` 而不 `make clean`，可能沿用旧的 `proc.o`（其中嵌入了旧 initcode 二进制）或旧的 `disk.img`/用户 ELF，导致“切换了 path 却仍运行上一测试”或复用了上一次测试修改过的磁盘内容。因此官方测试与自主测试均执行 `make clean && make build`（先重新生成 `initcode.h`、全部目标文件和全新 `disk.img`），再 `make run`；正式仓库每次测试后恢复 `initcode.c` 原始内容。

## 14. 实验问题与解决过程

以下 8 个问题均来自实际开发记录；已区分实际运行观察到的问题、静态代码审查发现的问题和预防性完善，不把所有问题都描述为“运行官方测试失败时发现”。

### 14.1 已删除 `cwd` 目录内仍可创建文件及硬链接（阶段 1 静态审查与定向测试）

**问题表现**：目录被 `unlink` 后若仍是进程 `cwd`，`nlink` 降为 0 但 inode 因 cwd 引用仍在内存；此前在已删除 cwd 中通过相对路径创建文件/子目录或用 `path_link` 建立硬链接会成功，形成无法通过正常根路径访问的孤立目录项，并可能继续修改磁盘链接计数。

**原因**：`path_create_inode` 只检查父 inode 是目录，没有检查 `nlink > 0`；`path_link` 的目标父目录检查只要求目录类型，未检查父目录是否已无链接。

**修复**：提交 `2247c04` 在 `path_create_inode` 父目录锁内增加 `parent->disk_info.nlink <= 0` 拒绝；`path_link` 在目标父锁条件中加入 `parent->disk_info.nlink > 0`，若失败继续使用已有回滚流程对源 inode 递减 nlink 并写回。

**验证**：临时副本内核级 QEMU 测试验证删除 cwd 目录后 `path_create_inode` 创建 `hidden` 文件与 `sub` 目录均返回 `NULL`、`path_link` 返回失败且源 inode nlink 两次重载均为 1，清理后 inode/data bitmap 哈希与初始完全一致。属于静态审查/边界验证发现，不是官方测试失败。

### 14.2 设备非法打开模式校验不足（阶段 1 静态审查与矩阵测试）

**问题表现**：初始 `device_open_check` 对打开模式校验不完整，可能接受 0、仅 `FILE_OPEN_CREATE` 或包含未知标志位的模式，导致设备打开语义不严谨。

**原因**：只检查了 major 范围和回调存在性，缺少允许位掩码与“至少具有读或写之一”的检查。

**修复**：提交 `2247c04` 在 `device_open_check` 中定义 `allowed = FILE_OPEN_READ | FILE_OPEN_WRITE | FILE_OPEN_CREATE`，拒绝 `open_mode & ~allowed` 非零、拒绝既非 READ 也非 WRITE 的模式，再按回调存在性校验读/写。

**验证**：临时 QEMU 测试覆盖 11 组模式矩阵（含非法 major/未注册 major、未知位、仅 CREATE、只读/只写/读写组合及 `CREATE|READ` 等合法组合），全部符合预期；属于预防性/静态检查修复。

### 14.3 目录连续读取忽略 offset（阶段 2 后的代码复查与边界测试）

**问题表现**：目录 `file_read` 直接调用旧 `dentry_transmit`（总是从第一个有效项开始），忽略 `file->offset`，连续读取同一目录会重复返回第一项；`file_lseek` 对目录使用物理 `disk_info.size`，中间存在删除空洞时会得到不一致边界。

**原因**：Lab8 的 `dentry_transmit` 设计为一次完整枚举接口，未提供从逻辑偏移开始传输的能力，且物理 `size` 包含空洞槽位。

**修复**：提交 `7d9b052` 在 `dentry.c` 新增 `dentry_transmit_from`（按有效项跳过 `offset / sizeof(dentry_t)` 项，空槽不消耗 skip）和 `dentry_logical_size`（有效项计数乘 `sizeof(dentry_t)`）；`file_read` 目录分支按 `file->offset` 从头之后的逻辑位置传输并实际字节推进 offset；`file_lseek` 目录使用逻辑大小并向下对齐；原 `dentry_transmit` 保留为 `offset=0` 包装以兼容旧调用。

**验证**：临时副本单核/双核 QEMU 边界测试验证空目录 `.`/`..`/EOF 连续读取、删除中间 `b` 后按 `.`,`..`,`a`,`c` 读取无空槽/无重复、目录 lseek SET/ADD/SUB 与夹取、对齐、共享 offset、独立 open 隔离及旧接口完整枚举兼容；不是官方测试失败发现。

### 14.4 全局 `file_table` 耗尽时 CREATE 仍有文件创建副作用（阶段 2 后的边界测试）

**问题表现**：阶段 2 早期 `file_open` 在全局 128 个 `file_table` 槽都耗尽时，若在查路径/创建文件之后才因 `file_alloc` 失败返回，则带 `OPEN_CREATE` 的打开可能已经创建磁盘 inode/目录项，返回失败但文件残留在文件系统。

**原因**：资源预分配顺序错误，把可失败的全局 file 槽申请放在可能产生磁盘副作用的路径创建之后。

**修复**：提交 `7d9b052` 调整 `file_open` 为“校验参数/模式 → `file_alloc()` 预留全局 file 槽 → `path_to_inode`/必要时 `path_create_inode` → inode 锁检查类型权限 → 绑定 file 字段”，统一 `fail` 出口对已取得 inode 引用 `inode_put`、对未绑定 file 槽 `file_close`。

**验证**：临时副本内核级测试填满 128 个 file 槽（active 3→128→3），验证 `/full_test` 不存在、root 逻辑大小不变、inode/data bitmap 数量与哈希前后一致，释放槽后能正常创建并清理；属于代码复查+边界测试修复，官方 `test_2` 正常路径不覆盖该耗尽场景。

### 14.5 ELF 入口地址缺少合法性检查（阶段 3 测试通过后的预防性完善）

**问题表现**：`test_1` 正常 ELF 已能运行，但若 ELF 头 `entry` 为未映射地址、位于只读数据页或缺少 `PTE_X`/`PTE_U` 的页面，原 `proc_exec` 在 `prepare_heap`/`prepare_stack` 后直接提交并跳转，可能导致用户页错误异常/panic，并且无法在提交前返回 `-1`。

**原因**：只校验 ELF 头和 program header 表，没有把入口地址与 `prepare_heap` 建立的堆加载区间及实际 PTE 权限关联。

**修复**：提交 `35612e3` 在 `prepare_heap` 成功后、`prepare_stack` 前检查 `new_heap_top > USER_BASE`、`eh.entry ∈ [USER_BASE, new_heap_top)` 且 `< VA_MAX`，再以 `vm_getpte(new_pgtbl, eh.entry, false)` 检查 PTE 非 NULL、`PTE_V`、叶子、`PTE_U`、`PTE_X`（不要求写权限）；失败跳 `fail_pgtbl` 由 `uvm_destroy_pgtbl` 回收新页表（含新 tf）并保留旧进程。不修改教师 helper。

**验证**：临时副本测试构造入口 `0x3000`（超出 `new_heap_top`）与 `0x2000`（数据页无执行权限）的坏入口 ELF，`exec` 均返回 `-1` 且旧程序继续执行；连续 16 轮两种失败共 32 次 exec 后预热 buffer cache 稳定在 `(914,31334)` 空闲页不持续下降。属于预防性健壮性修复，不是官方 test_1 运行失败。

### 14.6 用户缓冲区权限检查不足（阶段 3 预防性完善）

**问题表现**：`sys_read`/`sys_write` 最初只检查 fd 后直接进入 `file_read`/`file_write`；若用户传入只读页、未映射页、跨合法/未映射页或 `addr+len` 溢出，底层 `uvm_copyout`/`uvm_copyin` 的 assert 会使内核 panic，而不是按接口返回 0。

**原因**：用户地址合法性依赖底层拷贝函数断言，缺少 syscall 层可恢复的范围与权限预检查。

**修复**：提交 `35612e3` 将原 `user_range_readable` 重构为 `user_range_accessible(pgtbl, addr, len, required_perm)`，检查页表非空、`len != 0`、`addr < VA_MAX`、`len <= VA_MAX - addr` 及逐页 PTE 有效叶子/U/所需权限；保留 `user_range_readable` 作为 `PTE_R` 包装供 `sys_exec` 使用；`sys_read` 要求目标缓冲 `PTE_W`，`sys_write` 要求源缓冲 `PTE_R`，`len==0` 直接返回 0，校验在调用文件/设备读之前。后续 `sys_fstat`/`sys_get_dentries` 复用同一辅助函数。

**验证**：临时 QEMU 测试验证读只读代码页返回 0、写未映射页返回 0、跨映射页到未映射页读写返回 0、地址溢出范围返回 0、合法跨两页读写与零长度读写正确，失败读不阻塞 stdin、失败写无输出。属于预防性完善。

### 14.7 根目录 `nlink` 与教师参考结果不一致（官方 `test_2` 实际运行发现）

**问题表现**：阶段 4 首次运行官方 `test_2` 输出 `file root: type = dir, inum = 0, nlink = 1, size = 448, offset = 0`，而 `picture/test-2.png` 参考输出为 `nlink = 2`；其余 ABC.txt 大小/offset、读回数据与根目录枚举均正确。

**原因**：`path_create_inode` 创建目录时建立了子目录 `.`/`..` 目录项，但没有增加父目录 `nlink`；`path_unlink` 删除目录时也未减少父目录 `nlink`。mkfs 根目录初始 `nlink=1`，首次 `device_init` 创建 `/dev` 后应为 2。

**修复**：提交 `32bdf52` 按项目约定（子目录自身初始 nlink=1，每增加/删除一个直接子目录使父目录 nlink +1/-1）修改 `dentry.c`：`path_create_inode` 在父目录锁内检查目录类型时检查 `nlink >= 0x7fff` 上限，在 `dentry_create(parent, child, name)` 成功后、释放父锁前 `parent->disk_info.nlink++` 并 `inode_rw(parent, true)`；`path_unlink` 记录 `is_dir`，删除前若为目录且父 `nlink < 2` 则拒绝，仅在 `dentry_delete` 成功返回正确编号后递减目标 nlink（目录再递减父目录 nlink）并写回；失败分支不改 nlink，保持锁顺序和 `inode_put` 回收。未改 mkfs 初始链接数或 fstat 输出。

**验证**：临时内核级 QEMU 测试依次验证根 2→创建 `/a` 后根3/`a`1→创建 `/a/b` 后根3/`a`2/`b`1→创建/删除普通文件 `/a/file` 时 `/a` 仍2→删除 `/a/b` 后 `/a`1→删除 `/a` 后根2；重复 mkdir、缺失父目录、删除非空目录、删除 `.`/`..`/`/`、创建/删除同一父及根目录硬链接均不改变父目录 nlink；重复 `device_init()` 根仍2、`/dev` 仍1；bitmap 前后 `inode_used=12 inode_hash=0x4826f1f3c9db65d7 data_used=42 data_hash=0x88042e737a1e6168` 完全一致。修复后重新干净构建运行官方 `test_2` 输出 `nlink = 2` 与参考图一致。属于实际运行输出比对发现的问题。

### 14.8 进程 `open_file` 表耗尽时 `sys_open` 仍创建文件（阶段 4 代码复查与自主测试验证）

**问题表现**：阶段 2 已修复全局 `file_table` 耗尽时的创建副作用，但进程自己的 `open_file[10]` 表耗尽时仍有同类问题：当前 `sys_open` 顺序为 `file_open → alloc_fd`，若 `file_open(..., OPEN_CREATE)` 已成功创建 `/fd_full_test`，随后 `alloc_fd` 因 10 槽全满返回失败，虽然 `file_close` 回退运行时引用，磁盘上却留下新文件。

**原因**：全局 128 槽与进程 10 槽是两层独立资源限制；`file_open` 中的全局 `file_alloc` 预检查无法代替进程 fd 槽可用性检查。

**修复**：提交 `32bdf52` 在 `sysfunc.c` 新增静态 `find_free_fd(proc_t *p)`，只扫描进程 `open_file` 返回最低空闲下标、不修改表；`alloc_fd(file)` 复用它；`sys_open` 在完成路径复制和 open_mode 读取后、调用 `file_open` 之前检查 `find_free_fd(myproc()) == (uint32)-1` 则直接返回 `(uint64)-1`，保留后续二次分配失败时 `file_close(file)` 回滚；`sys_dup` 原有的 `file_dup → alloc_fd 失败 → file_close` 回滚不变。

**验证**：正式自主测试 `test_fd_full.c`（临时副本真实用户态运行，日志 `docs/lab-9-test-logs/self-test.log`）验证 fd 3～9 填满、16 次 dup 失败、满表 `OPEN_CREATE` 失败、释放 fd3 后只读打开仍失败说明路径未被创建（结合源码预检查确认无创建副作用）、再次 CREATE 复用 fd3、写入/lseek/读回与 fstat 校验、清理后再次 dup 复用 fd3 且 stdout/stderr 正常，共 15 条 PASS 与 `FD_FULL_TEST_PASS`；官方四项测试重新回归通过。属于源码复查发现并由用户态自主测试验证的问题。

## 15. 四项官方测试及结果分析

测试均在基线 `32bdf52` 的独立临时副本中，使用默认 `CPUNUM=2`、默认 Makefile 与完整 `-Werror`，每项分别执行 `make -s clean`、`make -s build`（每次生成全新 `disk.img`）与 `make -s run`；真实纯串口输出保存在 `docs/lab-9-test-logs/test-1.log`～`test-4.log`，截图由对应真实日志渲染生成。

### 15.1 官方测试 1：`exec` 参数与标准输入输出

**测试目的**：验证 `initcode → fork → exec("./test_1", {"test_1","111","222","333"})` 参数传递、标准输入输出设备、`stderr` 前缀以及子进程退出后父进程 `wait` 回收。

**测试过程**：临时副本 `initcode.c` 保持原始 `path="./test_1"` 和四参数 argv；启动 QEMU 后捕获 `run ./test_1 ...` 和 `test start`，等待 `INPUT: ` 提示后通过 pexpect 发送 `ECNU9\r`，等待子进程读取 stdin、回显 stdout、写入 stderr 并 `sys_exit(0)`。

**关键实际输出**（完整见 `test-1.log`）：

```text
run ./test_1 test_1 111 222 333
======== test start  ========
get 4 argument:
arg 0 = test_1
arg 1 = 111
arg 2 = 222
arg 3 = 333
INPUT: ECNU9
OUTPUT: ECNU9
ERROR: ECNU9
======== test sucess ========
```

**预期与实际对照**：`argc=4` 与四个 argv 全部正确；`INPUT: ECNU9` 后 stdout 输出 `ECNU9`，stderr 因设备层固定前缀输出 `ERROR: ECNU9`；子进程退出码 0 使父进程 `wait` 返回目标 pid 并打印 `test sucess`。输出中没有 panic、assert 或异常退出；`ERROR:` 是正常 stderr 演示。

**结果分析**：该测试覆盖了 `sys_exec` 的路径/argv 参数复制、`prepare_stack` 的用户栈布局、`proc_exec` 的新入口与 `a0/a1/sp` 设置、标准 fd 在 `fork/exec` 中的继承、`sys_read/sys_write` 用户缓冲区检查、stdin 行缓冲唤醒以及 `exit/wait` 状态传递。

![官方测试 1](lab-9需提交文件/tests/official-test-1.png)

### 15.2 官方测试 2：普通文件与目录项操作

**测试目的**：验证 `open/close/dup/fstat/read/write/lseek/get_dentries` 的组合行为、`dup` 后描述符可用性及副本关闭后原描述符仍可用、目录枚举、跨块文件读写以及 `sys_open(..., OPEN_CREATE)` 创建普通文件。

**测试过程**：切换临时 `initcode.c` 为 `path="./test_2"`、`argv={"test_2", NULL}`，rebuilt 后运行。测试打开根目录、`dup` 后 `fstat` 并关闭副本，再创建 `/ABC.txt` 并循环写入 500 条格式化记录，`lseek SUB 50` 后读取 50 字节，最后在同一个 root fd 上 `get_dentries` 枚举根目录。

**关键实际输出**（完整见 `test-2.log`）：

```text
file root: type = dir, inum = 0, nlink = 2, size = 448, offset = 0
file ABC.txt: type = data, inum = 12, nlink = 1, size = 12390, offset = 12390
read data = 498:ABCDEFGHIJKLMNOPQRST 499:ABCDEFGHIJKLMNOPQRST 
directory root:
dentry 0: inum = 0, name = .
dentry 1: inum = 0, name = ..
dentry 2: inum = 1, name = test_1
dentry 3: inum = 2, name = test_2
dentry 4: inum = 3, name = test_3
dentry 5: inum = 4, name = test_4
dentry 6: inum = 5, name = dev
dentry 7: inum = 12, name = ABC.txt
======== test sucess ========
```

**12390 字节形成原因**：`fprintf(ABC_fd, "%d:%s ", i, ABC_str)` 每个记录后带一个空格，`ABC_str="ABCDEFGHIJKLMNOPQRST"` 为 20 字节：序号 0～9 共 10 条，每条 `1+1+20+1=23` 字节，共 230；序号 10～99 共 90 条，每条 `2+1+20+1=24` 字节，共 2160；序号 100～499 共 400 条，每条 `3+1+20+1=25` 字节，共 10000；合计 `230+2160+10000=12390`，与 `size=12390` 及写完 `offset=12390` 完全一致。`LSEEK_SUB 50` 后偏移为 `12390-50=12340`；最后 50 字节恰为第 498、499 条记录各 25 字节：`498:ABCDEFGHIJKLMNOPQRST ` 与 `499:ABCDEFGHIJKLMNOPQRST `，读回 50 字节后测试在用户缓冲区 `tmp[50]='\0'` 形成 `read data` 字符串；`read` 本身不补 NUL。根目录 `nlink=2` 来自 `/dev` 作为直接子目录；初始 7 个有效目录项（`.,..,test_1..test_4,dev`）占 `7*64=448` 字节；`ABC.txt` 为 inode 12（根 0、4 个测试 ELF 1～4、`dev` 5、六个设备节点 6～11）。dup 副本关闭后原 root fd 仍可 `get_dentries` 并看到新创建的 `ABC.txt`（inode 12）；`test sucess` 确认子进程退出 0 且父进程回收成功。

**结果分析**：该测试直接验证了 `dup` 后副本描述符可正常 `fstat`、关闭副本后原 root fd 仍可继续操作、普通文件跨块写入与回退读取（12390 字节跨越多个 4KB 数据块，`LSEEK_SUB 50` 从偏移 12340 读取最后 50 字节）、`fstat` 快照、目录逻辑枚举和 `sys_open` 带 `OPEN_CREATE` 的路径创建。官方 `test_2` 没有交替使用两个描述符读写以验证共享偏移量的联动，也没有覆盖 `lseek` 的 SET/ADD/SUB 完整边界与越界夹取等；这些共享 offset 与 `seek` 边界由实际执行过的阶段 2 内核级测试验证（`AI-20261223-13` 的 `FILE_API_PASS` 覆盖普通文件读写、`lseek` SET/ADD/SUB 与边界夹取、独立 open offset 隔离及 dup 共享 offset；`AI-20261223-14` 的 `STAGE2_FIX_TEST_PASS` 进一步覆盖目录逻辑大小、`lseek` 夹取/对齐与 dup 共享 offset），不归为官方 `test_2` 的覆盖范围。

![官方测试 2](lab-9需提交文件/tests/official-test-2.png)

### 15.3 官方测试 3：目录、相对路径与硬链接

**测试目的**：验证 `mkdir/chdir/print_cwd`、相对路径与 `..`、独立 `open` 同 inode 不同 offset、硬链接共享数据、`fstat` 链接数、`unlink` 目录项更新与目录枚举。

**测试过程**：切换临时 `initcode.c` 为 `test_3`，运行后依次创建 `new_workdir`、`2025_12_22`、`19:00` 并切换目录、`print_cwd`；创建 `hello.txt`，从根目录硬链接到 `/link.txt`，通过独立打开的 `fd2` 写入 `hello world!`，从 `fd1` 读回校验 12 字节；`fstat` 后关闭两 fd，返回根目录打开 `/` 并枚举；unlink `/link.txt` 和深层目录/文件后再次用同一 root fd 枚举。

**关键实际输出**（完整见 `test-3.log`）：

```text
current work directory = /
current work directory = /new_workdir
current work directory = /new_workdir/2025_12_22/19:00
read data = hello world!
file hello.txt: type = data, inum = 15, nlink = 2, size = 12, offset = 12
current work directory = /
directory root:
...
dentry 7: inum = 12, name = new_workdir
dentry 8: inum = 15, name = link.txt
directory root:
...
dentry 6: inum = 5, name = dev
======== test sucess ========
```

（上段省略了两次枚举中相同的 `.`, `..`, `test_1`～`test_4`, `dev` 行，完整输出见日志及截图。）第二次枚举包含 7 项且不再有 `new_workdir` 与 `link.txt`；`hello.txt` inode 15 来自初始 inode 0～11（根、四个测试 ELF、`dev`、六个设备节点），随后 `new_workdir=12`、`2025_12_22=13`、`19:00=14`、`hello=15`。

**预期与实际对照**：cwd 四行均正确；`hello world!` 12 字节完整读出，未因 `fd1/fd2` 独立 open 而错误共享 offset（`fd2` 写入后 `fd1` 从 0 读取成功）；`nlink=2` 反映 `hello.txt` 与 `link.txt` 两个目录项指向同一 inode 15；硬链接写入的数据经原路径可读；unlink 后目录项从枚举消失且第二次枚举看到最新状态；`sys_print_cwd` 的临时内核页释放正常。

**结果分析**：验证了相对路径解析（`.`/`..`/多级目录）、路径反向生成、父目录 `nlink` 维护、硬链接 `nlink` 增加及 unlink 回收；清理后目录结构恢复到初始根，子进程退出 0。注意测试示例中 `sys_link` 失败时只打印 `link fail` 而不退出，但实际日志中无此错误且 `nlink=2` 及 `link.txt` 存在证明链接成功。

![官方测试 3](lab-9需提交文件/tests/official-test-3.png)

### 15.4 官方测试 4：设备文件与交互

**测试目的**：验证 `/dev` 目录及六个设备节点、`zero` 零流、`null` 读写语义和 `gpt0` 彩蛋交互，并检查 `print_cwd` 之外设备分发、stdin 行缓冲及空闲页统计。

**测试过程**：切换 `initcode.c` 为 `test_4`，打开相对路径 `dev` 并枚举；`chdir("dev")` 后分别打开 `zero`（读 128 字节）、`null`（读写 32 个 `uint32` 长度即 128 字节）、`gpt0`（只写）；按 `Q1:`～`Q4:` 实际提示依次输入 `Hello`、`Guess who I am`、`How many free memory left`、`Good job`，由测试程序通过 `sys_write(fd2, len-1, str)` 去掉换行后写入 `gpt0`，内核 `gpt0` 回调输出预设回答。

**关键实际输出**（完整见 `test-4.log`）：

```text
directory dev:
dentry 0: inum = 5, name = .
dentry 1: inum = 0, name = ..
dentry 2: inum = 6, name = stdin
dentry 3: inum = 7, name = stdout
dentry 4: inum = 8, name = stderr
dentry 5: inum = 9, name = zero
dentry 6: inum = 10, name = null
dentry 7: inum = 11, name = gpt0
0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 
Q1: Hello
A1: Hi, I am gpt0!
Q2: Guess who I am
A2: Your procid is 2 and name is test_4.
Q3: How many free memory left
A3: We have 909 free pages in kernel space, 31333 free pages in user space!
Q4: Good job
A4: Thanks for your kind words!
======== test sucess ========
```

**预期与实际对照**：`/dev` 的首项 `.` 为 inode 5（`/dev` 自身），`..` 为根 inode 0；六个设备 inum 6～11 顺序与 `device_init` 注册/创建顺序一致；`zero` 读 128 字节打印 32 个 `0`（`uint32[32]` 全零）；`null` 写 128 返回 128、读返回 0，测试内部断言通过未提前退出；`gpt0` 四次问答分别输出问候、PID=2 且进程名为 `test_4`（exec basename 设置）、空闲页实际值及致谢。PID 与空闲页数随系统状态变化，`909/31333` 为本次真实运行值（参考图 `31352` 来自不同环境/构建，题目要求以实际输出为准）。

**结果分析**：设备 `type=INODE_TYPE_DIVICE`、主设备号与回调分发、打开模式检查、`cons_read` 行缓冲/阻塞释放锁、`gpt0` 用户/内核缓冲转换和 `pmem_stat` 均得到验证；子进程退出 0。

![官方测试 4](lab-9需提交文件/tests/official-test-4.png)

## 16. 自主测试及结果分析

### 16.1 测试设计

自主测试主题为“进程文件描述符表耗尽时的失败回滚与资源复用验证”，对应 D1 的文件对象/进程资源关系，测试文档见 `docs/lab-9需提交文件/tests/self-test.md`，完整源码与复现命令在其中第 8、9 节。测试在独立临时副本新增 `src/user/test_fd_full.c`，使用真实用户态系统调用完成 15 个 PASS 检查点：

1. 初始确认 `/fd_full_test` 不存在（只读 `sys_open` 返回 `(uint32)-1`），stdout/stderr 写入成功；
2. 循环 `sys_dup(STDOUT)` 填满进程 fd 表，预期依次获得 3～9 共 7 个 fd，检查无重复、无越界、顺序正确；通过 fstat 比较 fd1 与 dup fd 共享同一设备 inode；
3. 满表后连续 16 次 `sys_dup(STDOUT)` 全部返回 `(uint32)-1`，已有 fd 仍可 fstat/写入；
4. 满表时 `sys_open("/fd_full_test", OPEN_CREATE|OPEN_READ|OPEN_WRITE)` 返回失败；关闭最低 fd 3 后以 `OPEN_READ` 打开仍失败，说明失败的 CREATE 未留下可访问文件路径；
5. 再次带 CREATE 打开成功并复用最低空闲 fd3；写入 18 字节 `Lab9 fd reuse test`，`LSEEK_SET 0`，读回 18 字节逐字节核对；读缓冲区第 18 字节预置哨兵 `0xAA` 未被改写证明 read 不自动补 NUL；fstat 的 size/offset 均为 18；
6. 关闭文件、unlink 并确认路径不存在；关闭所有 dup fd；再次 dup 返回 fd3；最终 stdout/stderr 写入恢复。

若任一断言失败，`fail_step(step, expected, actual)` 向 stdout/stderr 输出失败步骤、预期值与实际值并 `sys_exit(1)`；全部真实条件通过后输出 15 条 `PASS` 与 `FD_FULL_TEST_PASS`，以退出码 0 结束并由父进程 `initcode` 回收打印 `test sucess`。

### 16.2 实际结果

`docs/lab-9-test-logs/self-test.log` 的真实输出（完整 39 行）包含：

```text
FD_FULL_TEST_START argc=1
stdout_ready
ERROR: stderr_ready
PASS initial_absent_and_stdio
PASS fd_fill count=7 first=3 last=9
fd_usable_ok
PASS existing_fd_usable
PASS dup_full_fail count=16 existing_fd_ok
PASS open_full_create_fail
PASS release_fd=3
PASS open_without_create_still_fails
PASS open_create_reused_fd=3
PASS write_len=18
PASS lseek_zero=0
PASS read_len=18_content_match
PASS cleanup_file_removed
PASS cleanup_dup_fds
PASS reuse_fd_after_cleanup=3
stdout_final_ok
ERROR: stderr_final_ok
PASS stdout_stderr_recovered
FD_FULL_TEST_PASS
======== test sucess ========
```

其中 `ERROR: stderr_ready` 与 `ERROR: stderr_final_ok` 是 `/dev/stderr` 设备层正常前缀，不是失败。测试构建时因临时测试 ELF 含调试段超过简化 `mkfs` 单文件 10 个直接块（40960 字节）上限，临时副本在默认构建后仅对临时测试 ELF strip 去调试段并用项目 mkfs 重建镜像；内核镜像、默认编译参数、`-Werror` 与测试逻辑不受影响，该处理已在 `self-test.md` 环境与复现部分明确记录。

### 16.3 结果分析

- **两层容量区分**：进程 `open_file` 容量是 `N_OPEN_FILE_PER_PROC=10`，标准 fd 0/1/2 已占用时恰好获得 7 个新 fd（3～9）；全局 `file_table` 容量是 `N_FILE=128`，本测试没有耗尽全局表，两层限制分别由 `sys_open` 的进程预检查和 `file_open` 的全局预分配保护。
- **`dup` 失败回滚**：源码中 `sys_dup` 先 `file_dup` 增加共享 file 引用，再 `alloc_fd`；失败调用 `file_close(new_file)` 抵消引用，原 fd 不变。用户态黑盒测试无法直接读取内核 `file_t.ref` 数值，因此报告不声称直接测得了 `file.ref` 或证明所有内部引用计数无泄漏，只用连续 16 次失败均返回 -1、已有 fd 的 fstat/写入仍正常、清理后 fd 可复用等可观察行为，与源码回滚路径相互印证；`file.ref`/`inode.ref`/`nlink` 的区别见第 8 节。
- **无创建副作用的来源**：提交 `32bdf52` 在 `sys_open` 调用 `file_open` 前用 `find_free_fd` 检查进程 fd 槽，满表时不进入路径解析和 `path_create_inode`，因此释放 fd 后 `OPEN_READ` 仍返回 -1，说明未留下可访问路径；对比 `8ffe6ac` 的 `file_open → alloc_fd` 顺序，后者在满表带 CREATE 时会留下已创建的文件。
- **可观察的资源清理与恢复**：关闭新文件并 unlink 后只读打开 `/fd_full_test` 返回失败，表明该路径已不可访问；关闭全部 dup fd 后再次 dup 返回最低空闲 fd3，表明进程 fd 槽可以重新分配；stdout/stderr 最终写入成功，表明标准流仍可正常使用。以上均为用户态黑盒测试可直接证明的行为，不能直接证明内核 `file.ref`/`inode.ref`/`nlink` 的终值、磁盘 inode/data 位图或所有内部资源均无泄漏；这些内部状态需结合源码审查或内核级检查确认。

![自主测试截图](lab-9需提交文件/tests/self-test.png)

## 17. 实验总结与心得

1. **对象生命周期必须分开建模**：Lab9 把“一次打开”的运行时 file、内存缓存 inode 和磁盘目录项/链接数分开管理。`file.ref`、`inode.ref`、`nlink` 分别控制不同层次的复用与释放，只有在最后 file 引用释放时才 `inode_put`，只有在最后 inode 引用释放且 `nlink==0` 时才删除磁盘 inode 与数据块；混淆这些计数会导致 dup/close 过早失效或已删除文件仍泄漏数据块。
2. **失败路径和资源归属与正常路径同等重要**：`file_open` 预留全局 file 槽、`sys_open` 预检查进程 fd 槽、`sys_dup` 失败 `file_close`、`sys_exec` 先建新资源后提交以及 `path_link` 预增 nlink 失败回滚，都是围绕“失败不能留下半成品、失败不能破坏旧状态”设计。目录父子 nlink 维护也把递增放在目录项插入成功之后、减少放在目录项删除成功之后，避免失败路径额外回滚。
3. **自旋锁和睡眠锁的边界必须严格遵守**：`lk_file_table`、`lk_inode_cache`、进程锁与 `wait_lk` 都是自旋锁，只保护短临界区；涉及磁盘 I/O、buffer 睡眠锁、inode 睡眠锁的操作必须移出这些自旋锁。`proc_wait` 在锁内摘取子进程 fd/cwd 并清空 PCB，解锁后才执行 `file_close`/`inode_put`/`uvm_copyout`，同时避免 PCB 复用后的 use-after-free；`cons_read` 通过 `proc_sleep` 释放控制台自旋锁；设备读在调用阻塞回调前先释放 inode 锁。这些约束比单纯“能运行”更能决定内核是否稳定。
4. **提交式替换比就地修改更可控**：`exec` 先在独立新页表/trapframe 上完成 ELF 校验、段装载、入口权限检查和参数栈，全部成功后才一次性切换进程状态并销毁旧资源；失败时旧进程仍保留原页表、tf、堆、栈、mmap 与源码执行位置。新 trapframe 从建立映射起归新页表所有，避免失败路径重复释放；`syscall()` 在服务函数返回后重新取得当前 tf，是支持 exec 后返回值写入新现场的关键细节。
5. **用户态与内核态边界需要显式防御**：用户路径、argv 指针数组、字符串、读写缓冲区、fstat/get_dentries 输出缓冲和 `print_cwd` 临时内核页都需要边界与权限检查；不能依赖底层 `uvm_copyin/out` 的断言，也不能在内核栈放置整页数组。`user_range_accessible` 将地址溢出、逐页映射、`PTE_U`、读写权限统一到可复用检查，使非法输入返回错误而非 panic。
6. **从模块实现到全系统联调的复杂性**：官方测试虽然最后全部通过，但过程中实际发现并修复了已删除 cwd、设备模式、目录连续读、全局/进程 fd 表耗尽、ELF 入口、用户缓冲区和目录 nlink 等多个边界问题；其中一些不是官方测试直接断言覆盖的，需要以源码审查、内核级定向测试和用户态自主测试补充。测试通过横幅只能证明执行到退出分支，必须逐项核对真实数据（如 12390 字节构成、最后 50 字节、hello world!、设备响应、fd 复用等）。
7. **AI 辅助开发的有效方式**：Spec 决策（D1～D3）先行明确了资源归属和提交点；AI 在用户给出分阶段任务和“不得改官方测试/不得降低 `-Werror`/不得虚构结果”等约束下完成代码修改、诊断构建、临时测试和文档整理；人工通过阶段任务复核、测试结果和 Git 提交控制变更范围。后续修复也表明 AI 初始实现不能仅凭编译通过即视为正确，需要针对边界反复审查与验证。
8. **当前教学内核的合理局限**：本实验实现了单块目录（最多 64 项目录项）、简化的 `mkfs`（单文件直接块上限 10 块，超出需要临时 strip 调试段或改用其他打包方式）、无日志/崩溃一致性的磁盘更新、无写时复制/完整缺页调度、无多线程用户进程及完整 POSIX 信号/权限模型；`get_dentries`/`fstat` 等接口语义按课程框架简化，测试也未覆盖所有故障注入与并发压力场景，因此报告结论限定在已实现和已实际验证的范围之内。

## 18. AI 辅助工具使用与交互记录

### 18.1 工具、模型与披露边界

按仓库 `docs/ai-usage.md` 的 Lab9 记录，最近各轮可核实协作采用客户端 **Claude Code**，实际模型为 **DeepSeek-V4.1-Flash**（依据用户提供的实际模型配置与仓库记录；不以回答风格或代理别名推断模型）。记录 ID 覆盖 `AI-20261223-08`～`AI-20261223-23`，每轮均记录了版本范围、真实提示要点、AI 修改/建议、人工处置、实测命令与结果、关联提交（或未提交状态），未覆盖旧记录。

关于 ChatGPT：项目既有 Lab8 报告与提交材料中披露曾使用 ChatGPT 对话端辅助设计建议、源码审查、问题定位和修复方案讨论，但其具体模型/版本与 Lab9 逐条交互未在仓库中单独归档；本报告仅将其作为既有披露的辅助类别说明，不编造其在 Lab9 的具体产出，Lab9 可核实记录均归于 Claude Code/DeepSeek-V4.1-Flash。

### 18.2 分阶段 AI 协作摘要

| 记录 ID | 阶段/任务 | 主要产出 | 人工处置与验证 |
| --- | --- | --- | --- |
| `AI-20261223-08` | 合入教师 Lab9 骨架 | 分析教师 `other/lab9` 与本地 lab1～8 差异，分类保留/恢复/精确合并；移动 `kernel.ld`；保留本地实现和类型接口 | 用户要求先分析再执行；合并后默认构建因 TODO 空函数失败，诊断构建通过；提交 `a8ca084` |
| `AI-20261223-09` | Lab8 回归 | 在临时副本以多参数 mkfs 构造 Lab8 布局、运行四组 Lab8 官方测试并比对日志 | 临时回归输出与 Lab8 日志一致；未把阶段 0–2 未完成误判为 Lab9 通过 |
| `AI-20261223-10` | Lab9 阶段 0 | 实现 `pmem_stat`，修正系统调用表长度和边界检查；复核 `uvm_heap_grow`/`sys_brk`/console/print/mkfs/loader | 严格目标编译与诊断构建；临时 QEMU 输出 `PMEM_STAT_TEST initial=(919,31351)` 等；合并入 `e6b5a56` |
| `AI-20261223-11` | Lab9 阶段 1 | 实现 `dentry_search_2`/`dentry_transmit`/相对路径/`inode_to_path`/`path_create_inode`/`path_link`/`path_unlink`、设备表与 `/dev` 初始化、`fs_init` 接入 | 临时内核测试 `STAGE1_TEST_PASS`；默认构建仍受阶段 2 TODO 阻断；提交 `e6b5a56` |
| `AI-20261223-12` | 阶段 1 定向修复 | 已删除 cwd 目录拒绝创建/链接；`device_open_check` 完善允许位与至少读写权限要求 | 严格编译、临时 QEMU 矩阵与 bitmap 恢复测试输出 `STAGEFIX_TEST_PASS`；提交 `2247c04` |
| `AI-20261223-13` | Lab9 阶段 2 | 实现 `file_*` 文件操作、进程 `cwd`/`open_file` 生命周期、fork 继承与 `proc_wait` 锁外回收 | 临时 QEMU 测试 `FILE_API_PASS`/`PROCESS_RECLAIM_PASS` 等；提交 `c87e72c` |
| `AI-20261223-14` | 阶段 2 定向修复 | 新增 `dentry_transmit_from`/`dentry_logical_size` 修复目录 offset/lseek；调整 `file_open` 全局 file 槽预分配顺序 | 单/双核临时测试 `STAGE2_FIX_TEST_PASS`/`STAGE2_FIX_DUAL_PASS` 及 bitmap 对比；提交 `7d9b052` |
| `AI-20261223-15` | Lab9 阶段 3 | 实现 `sys_exec` 安全参数复制、`proc_exec` 提交替换、`SYS_exec/SYS_read/SYS_write` 分发与 trapframe 刷新 | 临时副本官方 `test_1` 通过，失败路径测试 `EXEC_FAIL_TEST_PASS`；提交 `962e73a` |
| `AI-20261223-16` | 阶段 3 健壮性修复 | 增加 ELF 入口范围与 PTE `V/U/X` 检查；重构 `user_range_accessible` 并检查 read/write 用户缓冲区权限 | 单/双核临时测试输出 `EXEC_BAD_ENTRY_FAIL_PASS`、`BUFFER_*_PASS`；提交 `35612e3` |
| `AI-20261223-17` | Lab9 阶段 4 | 实现 10、11、14–22 共 11 个系统调用、用户地址/路径检查与分发表注册；四项官方测试联调 | 默认严格构建成功；官方 `test_2→3→4→1` 全部通过并核对真实数据；提交 `8ffe6ac` |
| `AI-20261223-18` | 阶段 4 后定向修复 | 维护目录父子 nlink（创建/删除、上限/下溢检查、失败不改计数）；新增 `find_free_fd` 预检查避免进程 fd 表耗尽时 `sys_open` 创建副作用 | 临时 nlink/回滚/bitmap 测试与 fd 耗尽测试、四项官方测试回归；`TMP_NLINK_TEST_PASS`、`FD_FULL_TEST_PASS`；提交 `32bdf52` |
| `AI-20261223-19` | 官方测试留证 | 独立临时副本默认双核完整 `-Werror` 重跑四项官方测试，保存串口日志，以真实日志渲染 Lab8 样式截图 | 日志与四张 PNG 校验无 panic/assert/test fail，关键输出逐项核对；提交 `b0d169e` |
| `AI-20261223-20` | 正式自主测试 | 设计并运行 `test_fd_full.c`，保存 `self-test.log`、渲染 `self-test.png`、撰写 14 节 `self-test.md` 并分析引用计数/两层 fd 表极限 | 15 条 PASS、`FD_FULL_TEST_PASS`、`test sucess`；文档源码/日志与实际一致；提交 `b0d169e` |
| `AI-20261223-21` | 撰写实验报告 | 核对源码、Git 提交与测试日志，生成 18 节 `docs/lab-9.md` | 结构/事实/图片链接自检；提交 `40dff14` |
| `AI-20261223-22` | 整理正式 Spec 提交材料 | 生成 `前置Spec.md` 副本、`Spec提交模板.md`、`prompts.md`、`reflection.md` | 8 项必交文件与占位符/一致性检查；提交 `ee00a63` |
| `AI-20261223-23` | 最终纯文档修订 | 修正物理内存历史归属、官方 `test_2` 与阶段 2 测试范围区分、自主测试黑盒结论边界，并同步提交说明文档 | 仅文档核对与 `git diff --check`，未运行 QEMU；本轮待提交 |

### 18.3 AI 初始实现中的不足与修复闭环

AI 在阶段实现中交付了主体功能，但后续验证表明“编译通过/官方测试表面通过”不等于边界完整：阶段 1 初始实现遗漏已删除 cwd 与设备模式约束；阶段 2 初始 `file_read` 目录路径忽略 offset、全局 file 表耗尽创建顺序不当；阶段 3 初始 `proc_exec` 未检查入口权限、`sys_read/write` 在 syscall 层缺少可恢复用户缓冲区权限检查；阶段 4 后还发现目录父子 nlink 未维护及进程 fd 表耗尽时 `sys_open` 创建副作用。每次用户提出具体任务与修复范围后，AI 均先静态核对源码/差异，再实施最小修改，在临时副本以严格编译、内核级定向测试或真实用户态测试验证，并追加 `docs/ai-usage.md` 事实记录。人工审查/用户决策体现在阶段拆分、约束“不修改官方测试、不降低 `-Werror`、不伪造结果、不提前实现后续阶段”、核验关键输出及授权提交；本报告不虚构未记录的人工编码或审查细节。

详细原始提示、可见答复摘要、修改文件和验证命令见 `docs/ai-usage.md` 对应记录，主要提交关系已列于 3.3 节和 18.2 节。所有正式源码、测试日志、截图和本报告的数据均可由当前 Git 提交历史与仓库文件复核。
