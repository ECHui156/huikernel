# Lab9 AI 协作摘要（prompts.md）

- **使用工具与实际模型**：Claude Code（客户端）；实际模型为 **DeepSeek-V4.1-Flash**。以下各节执行的代码实现、编译检查、临时 QEMU 测试和文档整理均对应 `docs/ai-usage.md` 中可核实的 Claude Code/DeepSeek 记录。
- **关于 ChatGPT 对话端的区分**：项目既有 Lab8 报告与提交材料中披露曾使用 ChatGPT 的对话端辅助进行设计建议、源码审查、问题定位和修复方案讨论；该对话端的具体模型、版本与逐条交互未在仓库中单独归档。`docs/ai-usage.md` 的 Lab9 记录（`AI-20261223-08`～`AI-20261223-23`）均记录 Claude Code/DeepSeek 的实际执行工作，没有单独标记 ChatGPT 的分析、提示词或代码审查条目。因此本文件将 ChatGPT 仅作为项目既有披露的辅助类别说明，不为 Lab9 各次代码修改编造 ChatGPT 的具体产出或逐字提示词；实际编码、测试与文档变更以 Claude Code/DeepSeek 台账为准。
- **摘要说明**：以下均为对实际协作任务的摘要，不是完整聊天记录，也不把教师提供的 README、类型定义、骨架函数和官方测试计为 AI 或本组原创实现。原文提示与可见答复摘录保存在 `docs/ai-usage.md` 对应记录中。

## 1. Lab9 骨架合并、前序接口保留及 D1～D3 设计

- **协作目标**：合入教师 Lab9 分支骨架时保留本地已验收的 Lab1～8 实现，识别 Lab9 新增接口与 TODO，回归 Lab8 关键实现，并核对用户填写的 Lab9 `前置Spec.md` D1～D3 与源码接口是否一致。
- **使用工具及模型**：Claude Code；DeepSeek-V4.1-Flash（`AI-20261223-08`、`AI-20261223-09`）。
- **提供的上下文**：`README.md`、`前置Spec.md`（用户填写的 D1～D3）、`other/lab8`/`other/lab9` 差异、本地 Lab1～8 基线 `5dd827d`、`src/kernel/fs/type.h`、`Makefile`、`src/mkfs/mkfs.c` 等。
- **关键提示摘要**：用户要求以 Git 合并专家方式先输出分类报告再执行，分类为纯新增、恢复本地、本地+精确增量合并、接受教师版本；真实提示摘录包括“先不要直接修改文件。先输出一份分析报告”和“按上述分类执行恢复与增量合并，并将本次对话记录在 ai-usage.md”。随后要求“先把本组已经验收通过的 Lab8 代码合入当前分支并回归 Lab8 关键测试；确认 inode、dentry 和路径解析正常”，并检查前置 Spec 六项填写。
- **AI 实现方案与实际修改**：分类保守保留 12 个纯新增文件、21 个本地恢复文件、17 个教师版本文件，对 14 个文件做精确增量合并：`fs/dentry.c` 补 Lab9 TODO 存根、`fs/fs.c` 补 `file_*` 存根、`fs/method.h`/`lib/method.h`/`lib/type.h` 补声明与 console 类型、`lib/print.c` 在 `print_init` 补 `cons_init()`、`lib/uart.c` 改用 `cons_edit`、`mem/pmem.c` 补 `pmem_stat` 存根、`mem/uvm.c` 为 `uvm_heap_grow` 增加 `int flag`、`proc/type.h` 补 `cwd`/`open_file`/ELF 类型、`syscall/{syscall,sysfunc}.c` 补新调用表与存根、`mkfs/mkfs.c` 采用多参数打包并保留本地 `off_t` 修复；将根目录 `kernel.ld` 移入 `src/loader/`。D1～D3 为用户填写内容，AI 对照源码静态核对，未改写用户决策。
- **对应 Spec 决策**：D1 的 file/inode/进程资源区分与 `heap_base` 继承；D2 的路径/链接边界；D3 的 `exec` 新资源先建、旧资源后释放；Step 0 接口复核（`uvm_mmap` 保持 `uint64`、`heap_base` 保留）。
- **审查发现的问题**：默认构建被教师 Lab9 TODO 空函数的 `-Werror=return-type`/`unused-function` 阻断，需区分未实现存根与真实接口错误；`mkfs` 已改为打包用户 ELF，Lab8 回归需临时恢复旧 mkfs 生成对应初始布局。
- **最终采纳或调整**：骨架按分类合并为 `a8ca084`；Lab8 回归在临时副本完成；用户填写的 D1～D3 保留并提交为 `aebafe3`，AI 仅记录核对结果和建议。
- **验证方法与真实结果**：临时诊断构建 `CC='riscv64-linux-gnu-gcc -Wno-error=return-type -Wno-error=unused-function'` 成功；四组 Lab8 官方测试日志与 `docs/lab-8-test-logs/test-1.log`～`test-4.log` 逐字节一致；正式源码未留下测试代码。
- **对应提交与记录编号**：提交 `a8ca084`、`aebafe3`；记录 `AI-20261223-08`、`AI-20261223-09`。

## 2. 路径、目录及硬链接实现与已删除 cwd 修复

- **协作目标**：完成 Lab9 阶段 1 的目录项反查/紧凑枚举、相对路径、反向路径、创建/链接/删除和 `/dev` 设备基础；修复阶段 1 完成后审查发现的已删除 cwd 仍可创建资源及设备打开模式校验不足。
- **使用工具及模型**：Claude Code；DeepSeek-V4.1-Flash（`AI-20261223-11`、`AI-20261223-12`；阶段 0 的 `pmem_stat` 等记录为 `AI-20261223-10`）。
- **提供的上下文**：`README.md`、前置 Spec D2、`fs/type.h`、`fs/dentry.c`/`device.c`/`fs.c` 骨架、Lab8 已有 dentry/path 实现及 Git 历史。
- **关键提示摘要**：用户要求只完成阶段 1：“完成父目录查找、路径创建/链接/相对路径及设备表；`fs_init` 初始化次序满足依赖”“保留已有正确实现及用户改动”；后续要求修复“已删除但被 cwd 引用的目录仍能创建文件/硬链接”和 `device_open_check` 对 0、仅 CREATE 或未知位校验不完整。
- **AI 实现方案与实际修改**：`dentry.c` 实现 `dentry_search_2`（`name[0]` 判空、根 inode 0 不误跳过、有界复制、失败 `(uint32)-1`）、`dentry_transmit`（有效项紧凑复制、区分用户/内核）、扩展 `__path_to_inode`（绝对/相对 cwd、`.`/`..`、连续斜杠、原始分量长度 `>=60` 检查、逐层引用释放）、`inode_to_path`（从尾部反向填充并返回偏移）、`path_create_inode`（父目录锁内查重、目录创建 `.`/`..`、失败回滚子 inode nlink=0）、`path_link`（禁止目录、预增 nlink 写回、失败回滚）、`path_unlink`（禁止根/`.`/`..`、空目录检查、完成删除后再减 nlink）。`device.c` 实现 `device_register`、`/dev` 与六个节点幂等创建/校验、`device_open_check`/`device_read_data`/`device_write_data`；`fs_init` 顺序调用 `inode_init`、`file_init`、`device_init`。定向修复在 `path_create_inode` 父目录检查 `nlink <= 0` 拒绝、`path_link` 目标父锁检查 `nlink > 0` 并走原回滚，`device_open_check` 增加 `allowed` 掩码和至少 READ/WRITE 要求。
- **对应 Spec 决策**：D2 的父目录+末级名称、link 预增与失败回滚、unlink 成功后才减 nlink、非空目录与非法名称拒绝、已打开引用保留 inode。
- **审查发现的问题**：已删除 cwd 的 inode 因 cwd 引用仍存活但 `nlink=0`，原检查只看目录类型会留下孤立目录项；设备打开模式 0/CREATE-only/未知位会被错误接受。
- **最终采纳或调整**：按最小范围修改 `dentry.c`/`device.c`；未修改教师 helper，未提前实现阶段 2。
- **验证方法与真实结果**：严格编译 `dentry.o`；诊断构建通过；临时内核 QEMU 输出 `STAGE1_TEST_PASS`；定向修复测试输出 `STAGEFIX_TEST_PASS`，并验证设备 11 组模式矩阵、已删除 cwd 创建返回 NULL、硬链接回滚写回以及 inode/data bitmap 前后哈希完全一致。
- **对应提交与记录编号**：提交 `e6b5a56`（阶段 0–1）、`2247c04`（定向修复）；记录 `AI-20261223-10`、`AI-20261223-11`、`AI-20261223-12`。

## 3. 文件对象、共享 offset、进程继承及回收锁顺序设计

- **协作目标**：完成阶段 2 的 `file_t` 接口、设备分发、首进程标准 fd/cwd、fork 继承以及 `proc_wait`/`proc_free` 的资源回收，重点保证共享 offset 的 inode 睡眠锁协议和不在自旋锁下执行文件/磁盘释放。
- **使用工具及模型**：Claude Code；DeepSeek-V4.1-Flash（`AI-20261223-13`；后续目录 offset 与全局表修复见 `AI-20261223-14`）。
- **提供的上下文**：`src/kernel/fs/type.h` 中 `file_t`（真实字段拼写 `writbale`）、`fs.c` file 骨架、`proc/type.h` 的 `N_OPEN_FILE_PER_PROC=10` 与 `open_file`、`proc.c` 生命周期/调度代码、`uvm_copyin/out` 和 D1 决策。
- **关键提示摘要**：用户要求先列出 `file.ref`/`inode.ref`/`nlink` 增减位置与 `proc_wait → proc_free` 持锁状态，再实现 `file_init/alloc/dup/close/open/read/write/lseek/get_stat` 与进程资源生命周期；特别要求回收时不在 `wait_lk`/`c->lk` 下调用 `file_close`/`inode_put`。
- **AI 实现方案与实际修改**：`file_alloc` 在 `lk_file_table` 下找 `ref==0` 槽清零并设 `ref=1`；`file_dup` 增同一 file 引用不复制 offset；`file_close` 锁下减 ref，最后引用保存 ip 清零槽后解锁再 `inode_put`；`file_open` 校验模式、先 `file_alloc`、创建/打开 inode、检查目录/设备权限、失败 `inode_put`/`file_close`；`file_read/write` 对普通文件/目录在 inode 锁内按实际字节推进 offset，对设备快照 major 后解锁调用回调且不占 inode 锁；`file_lseek` 用 `uint64` 候选防止溢出/下溢并夹取；`file_get_stat` 锁内快照后解锁 `uvm_copyout`。`proc_init/alloc` 清空 cwd/open_file，`proc_return` 释放进程锁后由 pid1 执行 `fs_init` 并打开标准 fd 0/1/2、设根 cwd，`proc_fork` 在发布子进程 RUNNABLE 前 `inode_dup` cwd、逐槽 `file_dup`，`proc_wait` 在 `wait_lk`+`c->lk` 内暂存并清空子进程 fd/cwd 后 `proc_free`，释放两把自旋锁后再 `file_close`/`inode_put`。
- **对应 Spec 决策**：D1 资源表、共享 offset 锁协议、open/dup 失败释放 file 引用、阻塞 stdin 不持 inode 锁。
- **审查发现的问题**：回收时必须避免持自旋锁等待 inode 睡眠锁或磁盘 I/O，以及解锁后访问可能复用的子 PCB；`proc_free` 需断言 cwd/open_file 已清空；`file_open` 的目录/设备类型与权限检查需覆盖非法模式。
- **最终采纳或调整**：按阶段边界实现，未提前修改系统调用/exec；`proc_set_name` 的公开化留到阶段 3。
- **验证方法与真实结果**：`fs.o`/`proc.o` 严格编译通过（默认构建受阶段 3 空函数阻断）；临时单核/双核 QEMU 测试输出 `STDIO_OK`、`FILE_API_PASS`、`DEVICE_FILE_PASS`、`FILE_FAILURE_PASS`、引用序列 `REF_SEQ 1 2 4 / 2 / 0`、`PROCESS_RECLAIM_PASS`、`STAGE2_TEST_PASS`；阶段修复后单/双核输出 `STAGE2_FIX_TEST_PASS`/`STAGE2_FIX_DUAL_PASS`。
- **对应提交与记录编号**：提交 `c87e72c`；记录 `AI-20261223-13`（相关定向修复 `AI-20261223-14`）。

## 4. 目录连续读取偏移量与全局 `file_table` 耗尽问题修复

- **协作目标**：修复阶段 2 完成后复查发现的两个问题：目录 `file_read` 连续读取忽略 offset、`file_lseek` 使用物理 `disk_info.size` 导致空洞/逻辑位置不一致；全局 `file_table` 耗尽时 `file_open` 在创建路径之后才申请槽位造成 CREATE 残留文件。
- **使用工具及模型**：Claude Code；DeepSeek-V4.1-Flash（`AI-20261223-14`）。
- **提供的上下文**：`fs/dentry.c` 原 `dentry_transmit`、`fs/fs.c` 的 `file_read`/`file_lseek`/`file_open`、`fs/method.h`、`proc/type.h` 容量宏与阶段 2 提交 `c87e72c`。
- **关键提示摘要**：用户要求新增从 offset 开始传输以及逻辑大小辅助函数，保持原 `dentry_transmit` 完整枚举兼容；要求 `file_open` 先分配 file 槽再解析/创建路径，失败按归属释放临时 inode 引用与 file 槽，不通过 `path_unlink` 回滚且不持有 `lk_file_table` 进行睡眠/磁盘操作。
- **AI 实现方案与实际修改**：新增 `dentry_transmit_from(ip, offset, dst, len, is_user_dst)`：要求持 `ip->slk`、offset 按 `sizeof(dentry_t)` 对齐，空槽跳过且不消耗 skip，按有效项紧凑复制；`dentry_transmit` 包装为从 0 调用；新增 `dentry_logical_size` 统计有效项数乘 `sizeof(dentry_t)`。`file_read` 目录分支使用 `dentry_transmit_from(ip, file->offset, ...)` 并更新 offset；`file_lseek` 目录使用逻辑大小并向下对齐；`file_open` 调整顺序为参数/模式校验 → `file_alloc` 预留 → 路径查找/创建 → 锁 inode 检查权限 → 绑定字段，统一 `fail` 清理。
- **对应 Spec 决策**：D1 file/inode 生命周期与失败释放；D2 目录项有效性与逻辑枚举（未改变磁盘目录布局）。
- **审查发现的问题**：目录物理 `size` 包含删除空洞，不能当逻辑字节流上界；失败打开若已创建文件，仅靠后续 `file_close` 无法撤销持久化目录项。
- **最终采纳或调整**：保留 `dentry_transmit` 原签名与一次完整枚举语义；未引入 `path_unlink` 清理失败打开文件；未修改 Makefile/编译选项。
- **验证方法与真实结果**：严格编译 `fs.o`/`dentry.o`；临时测试覆盖空目录 `.`/`..`/EOF、删除中间项后紧凑枚举、目录 lseek SET/ADD/SUB/夹取/对齐、dup 共享 offset、独立 open 隔离及原接口兼容；`file_table` 填满 128 槽后验证 `/full_test` 不存在、root 大小未变、inode/data bitmap 计数与哈希前后完全一致，释放槽后可正常创建清理。
- **对应提交与记录编号**：提交 `7d9b052`；记录 `AI-20261223-14`。

## 5. ELF 装载、`exec` 提交式替换及用户地址权限检查

- **协作目标**：完成阶段 3 `initcode → fork → exec → test_1 → exit → wait` 全链路，按 D3 实现 `proc_exec` 先构造新地址空间、全部成功后才替换旧进程；随后补充 ELF 入口权限和用户缓冲区可恢复检查。
- **使用工具及模型**：Claude Code；DeepSeek-V4.1-Flash（`AI-20261223-15`、`AI-20261223-16`）。
- **提供的上下文**：`src/kernel/proc/exec.c` 的 `load_segment`/`prepare_heap`/`prepare_stack` helper 与类型限制、`syscall/syscall.c` 分发表、`sysfunc.c`、`mem/uvm.c`、`trap/trap_user.c`、`user/initcode.c`/`test_1.c` 与 `src/loader/user.ld`。
- **关键提示摘要**：用户要求先画出资源归属和唯一提交点再按 D3 实现；`sys_exec` 从旧页表用 `uvm_copyin`/逐页检查复制 path、argv 指针数组及参数串，最多 32 参数并检查第 33 个指针为 NULL、每个串容量内有 NUL，推荐 `pmem_alloc(true)` 一页作 32×128 字符串槽，所有临时页释放；`proc_exec` 用新 tf/页表，校验 ELF 头、程序头项大小和表范围，调用 helper、检查入口地址和 PTE 权限，成功后销毁旧页表/mmap，失败走 `fail_pgtbl` 保留旧进程；`syscall` 分发返回后重取当前 tf。阶段 3 完成后要求补充 ELF 入口与 `sys_read/sys_write` 用户缓冲区检查。
- **AI 实现方案与实际修改**：`sys_exec` 实现安全复制函数、参数读取/限制、argbuf 页释放；`proc_exec` 实现新 tf 分配、`proc_pgtbl_init`、普通文件/头读满/magic/程序头范围（uint64 防溢出）校验、`prepare_heap` 后释放 inode、入口 `[USER_BASE,new_heap_top)/<VA_MAX` 及 `vm_getpte(...,false)` 叶子 `V/U/X` 检查、`prepare_stack` 失败判断、新 tf `epc/sp/a1/a0`、保存旧 pgtbl/mmap 后唯一提交、`proc_set_name` basename、提交后销毁旧页表并释放旧 mmap 描述，失败 `fail_pgtbl` 只销毁新页表返回 -1。`syscall.c` 注册 `SYS_exec/SYS_read/SYS_write` 并将分发改为先取 `ret` 后重取 `myproc()->tf` 写入 `a0`。`sysfunc.c` 新增 `user_range_accessible(pgtbl,addr,len,required_perm)` 及 `sys_read/sys_write` 的 `PTE_W`/`PTE_R` 校验、零长度直接返回 0。
- **对应 Spec 决策**：D3 完整步骤、提交点、失败回滚与 trapframe 归属；D1 共享资源不在失败时破坏。
- **审查发现的问题**：入口地址未校验可执行/用户页；底层 `uvm_copyin/out` 对非法用户地址 assert 会导致 panic；`exec` 替换 tf 后不能写旧 tf 的 `a0`；新 tf 与页表归属需避免重复释放。
- **最终采纳或调整**：保留教师 helper 不改写其 panic/assert，不重复 `load_segment`；入口不要求写权限；`trap_user.c` 经核对无需修改，仅 ecall 分支前移旧 PC 4 字节。
- **验证方法与真实结果**：默认双核 QEMU 官方 `test_1` 输入 `ECNU9` 输出四个参数、`OUTPUT/ERROR: ECNU9`、`test sucess`；临时坏入口 ELF `0x3000`/`0x2000` 测试返回 -1 且旧程序继续，32 次失败页数稳定在 `(914,31334)`；用户缓冲区测试覆盖只读页、未映射、跨页、溢出、合法跨页与零长度，输出 `EXEC_BAD_ENTRY_FAIL_PASS`、`BUFFER_FAIL_CASES_PASS`、`BUFFER_LEGAL_CROSS_PASS`、`BUFFER_CHECK_TEST_PASS`。
- **对应提交与记录编号**：提交 `962e73a`、`35612e3`；记录 `AI-20261223-15`、`AI-20261223-16`。

## 6. 系统调用联调、父目录 `nlink` 与进程 fd 耗尽问题修复

- **协作目标**：补齐 9～22 号系统调用并运行四项官方测试；随后修复官方 `test_2` 输出与参考图不一致的目录父子 `nlink` 维护问题，以及进程 `open_file` 表耗尽时 `sys_open` 仍创建文件的副作用。
- **使用工具及模型**：Claude Code；DeepSeek-V4.1-Flash（`AI-20261223-17`、`AI-20261223-18`）。
- **提供的上下文**：`src/user/syscall.c`/`syscall_num.h`、内核 `syscall/{type,method,syscall,sysfunc}.c`、`fs/dentry.c`、`fs/fs.c`、`fs/type.h`、`proc/type.h`、`mkfs/mkfs.c`、官方 `test_2.c`/`test_3.c` 与 `picture/test-2.png`。
- **关键提示摘要**：用户要求核对 1～22 号系统调用 ABI 并补齐 10、11、14～22 共 11 项，`get_dentries` 与 `read/write` 参数顺序不同，`print_cwd` 使用临时页并所有出口释放；按 `test_2→test_3→test_4→test_1` 默认双核/完整 `-Werror` 联调并逐项核对真实数据。随后要求按“新目录自身 nlink=1，每增删直接子目录父 nlink +1/-1，普通文件/设备/硬链接不改父 nlink”修复目录链接计数，并修复进程 fd 表耗尽时 `sys_open` 在 `file_open` 后才知道无 fd 的问题。
- **AI 实现方案与实际修改**：实现 `sys_open/close/lseek/dup/fstat/get_dentries/mkdir/chdir/print_cwd/link/unlink` 并补全部署表；统一 `copy_user_arg_string`、用户缓冲区权限检查与 `(uint32)-1` 到 `(uint64)-1` 错误转换；`get_dentries` 在 inode 锁下校验目录并调用从 0 开始的 `dentry_transmit`；`print_cwd` `pmem_alloc(true)` 调 `inode_to_path` 后固定格式输出并释放；`mkdir` 成功释放 inode 临时引用；`chdir` 先确认目录再交接 cwd/put 旧引用。修复 `dentry.c`：`path_create_inode` 目录创建检查父 nlink `0x7fff` 上限，`dentry_create` 成功后递增父 nlink 写回；`path_unlink` 记录 `is_dir`，目录删除前检查父 `nlink >= 2`，删除成功后递减目标与父目录 nlink 写回，失败不改。修复 `sysfunc.c`：新增 `find_free_fd` 并复用于 `alloc_fd`，`sys_open` 在 `file_open` 前预检查进程 fd 表，保留二次分配失败 `file_close` 回滚；`sys_dup` 原回滚保持不变。
- **对应 Spec 决策**：D2 目录/链接计数边界及失败不残留；D1 open/dup 失败回退及资源归属；整体接口按教师模板完成。
- **审查发现的问题**：官方 `test_2` 实际运行发现 root `nlink=1` 与参考图 `2` 不一致；阶段 2 修复全局 `file_table` 后仍存在进程级 `open_file[10]` 同样的“先创建后分配 fd”顺序问题。
- **最终采纳或调整**：未修改 mkfs 初始 nlink 或在 fstat 中硬编码；仅按项目目录约定维护计数，临时副本验证后官方 `test_2` 输出 `nlink=2`；进程 fd 预检查之外保留原二次回滚，不使用 `path_unlink` 清理失败 open。
- **验证方法与真实结果**：默认严格构建通过；四项官方测试分别输出 root `nlink=2`/ABC 12390 与末两条记录、cwd/hello world!/nlink2、六设备与四次问答、argc/argv/ECNU9；临时内核 nlink 测试输出 `TMP_NLINK_TEST_PASS` 且 bitmap 哈希前后一致；自主测试 `test_fd_full.c` 15 条 PASS、`FD_FULL_TEST_PASS`、`test sucess`。
- **对应提交与记录编号**：提交 `8ffe6ac`、`32bdf52`；记录 `AI-20261223-17`、`AI-20261223-18`。

## 7. 官方测试留证、正式自主测试与报告/提交材料整理

- **协作目标**：基于功能基线 `32bdf52` 重新运行四项官方测试并保存纯串口日志与截图；设计并运行正式自主测试；撰写完整实验报告与 Spec 提交材料。
- **使用工具及模型**：Claude Code；DeepSeek-V4.1-Flash（`AI-20261223-19`、`AI-20261223-20`、`AI-20261223-21`、`AI-20261223-22`、`AI-20261223-23`）。
- **提供的上下文**：`docs/lab-9-test-logs/`、`docs/lab-9需提交文件/tests/`、`docs/lab-9.md`、Lab7/Lab8 日志与截图生成方式、`Spec提交模板.md`、`前置Spec.md`、`docs/ai-usage.md`、Git 历史与最终源码。
- **关键提示摘要（摘要）**：用户要求从当前正式代码建立独立临时副本，只改副本 `initcode.c` path/argv，默认双核与完整 `-Werror` 每次 `make clean/build/run` 逐项验证官方 `test_2→3→4→1`（`test_1` 输入 `ECNU9`，`test_4` 依次输入四个提示答案），保存真实日志并沿用 Lab8 终端样式渲染 PNG；自主测试主题为“进程文件描述符表耗尽时的失败回滚与资源复用”，新增临时用户程序 `test_fd_full.c`，验证 15 个检查点并保存 `self-test.log`/`self-test.png`/`self-test.md`；报告按 18 节撰写；最后按教师模板整理 `前置Spec.md` 副本、`Spec提交模板.md`、`prompts.md`、`reflection.md` 并逐项自检。
- **AI 实际修改与产出**：生成/整理 `docs/lab-9-test-logs/test-1.log`～`test-4.log`、`self-test.log`，`docs/lab-9需提交文件/tests/official-test-1..4.png`、`self-test.png`、`self-test.md`；撰写 `docs/lab-9.md`；复制根目录 `前置Spec.md`（`cmp` 一致），补全提交目录 `Spec提交模板.md`、`prompts.md`、`reflection.md`；追加 `docs/ai-usage.md` 记录。最终纯文档修订修正物理内存历史归属、官方 `test_2` 与阶段 2 测试范围区分及自主测试结论边界，并同步检查相关文档。测试均使用临时副本，正式源码/官方测试/Makefile 未改。
- **对应 Spec 决策**：D1～D3 全部核对一致性；自主测试围绕 D1 的 fd/file 引用关系与失败回滚做用户态黑盒验证，不直接读取内核引用计数；提交模板按实际单人情况填写，不虚构第二位成员。
- **审查发现的问题与调整**：`picture/test-2.png` 的 root nlink 差异经修复后已与参考一致；自主测试 ELF 因调试段超过简化 `mkfs` 10 块上限，仅在临时副本 strip 临时测试 ELF 后由项目 mkfs 重建 fresh 镜像并如实记录；报告/提交材料中所有未归档的 ChatGPT 交互不作为可核实 Claude Code 记录，保留披露边界。
- **验证方法与真实结果**：四项官方测试实际日志包含 `argc=4/argv`、root `nlink=2`/ABC 12390/末两条记录、`hello world!`/nlink2/删除前后目录、六设备/zero/null/四组 gpt0 回复，均打印 `test sucess` 且无 panic/assert/test fail；自主测试 `FD_FULL_TEST_PASS` 与日志一致；五张 PNG 经 Pillow 校验且人工查看完整；`前置Spec.md` 副本与根目录 `cmp` 一致；正式源码未修改。
- **对应提交与记录编号**：留证提交 `b0d169e`、报告提交 `40dff14`、提交材料提交 `ee00a63`；最终纯文档修订待提交；记录 `AI-20261223-19`、`AI-20261223-20`、`AI-20261223-21`、`AI-20261223-22`、`AI-20261223-23`。
