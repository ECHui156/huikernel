# Lab9 提交模板

本组实际由惠子谋一人完成 Lab9 全部 Spec 决策、实现、AI 协作审查与测试验证。模板中“两位组员”的要求按实际单人情况处理。

## 组员与分工

| 成员 | 负责的 Spec 决策 | 负责的 AI 审查/测试 |
|---|---|---|
| 惠子谋 | D1、D2、D3（`前置Spec.md` 的六处学生填写区域） | 全部需求提出、实现方案确认、AI 协作审查、测试验证与提交材料整理 |

## 必交文件

- [x] `前置Spec.md`：保留原有问题与约束，完成 D1、D2、D3 的所有“学生填写”区域。
- [x] `prompts.md`：至少 2 次关键 AI 协作摘要，分别写清目标、提供的上下文、AI 的修改和本组审查结果。
- [x] `tests/official-test-1.png`：`test_1.c`，包含 exec 参数输出和正常退出。
- [x] `tests/official-test-2.png`：`test_2.c`，包含普通文件、dup、读写、lseek、fstat 和目录项结果。
- [x] `tests/official-test-3.png`：`test_3.c`，包含 cwd、目录、硬链接及 unlink 结果。
- [x] `tests/official-test-4.png`：`test_4.c`，包含 `/dev` 与 zero/null/gpt0 设备结果。
- [x] `tests/self-test.md` 与 `tests/self-test.png`：一项 file、路径、链接或 exec 失败边界测试（进程 fd 表耗尽时的失败回滚与资源复用），包含预期和实际结果。
- [x] `reflection.md`：记录一次“Spec 决策问题”或“AI 代码质量问题”的判断、证据和修正。

以上四张截图均包含实际关键输出及 wait 正确回收后的结果，不仅截取 `test sucess` 横幅；`test_3` 清晰显示完整的 `hello world!`。

## 分阶段进度记录

| 阶段 | 当前状态 | 主要实现与已通过测试/证据 | 仍存在的问题 / 测试局限 |
|---|---|---|---|
| 准备工作 | 完成 | 合入教师 Lab9 骨架并保留本地 Lab1～8 实现，移动 `src/loader/kernel.ld`；实现 `pmem_stat`、`uvm_heap_grow` 的 `flag` 权限、`sys_brk` 与 `heap_base`、console/UART/print 行缓冲适配；Lab8 四组测试在临时副本回归。证据：`AI-20261223-08`、`AI-20261223-09`、`AI-20261223-10`，临时 QEMU 输出 `PMEM_STAT_TEST initial=(919,31351)`，提交 `a8ca084`/`aebafe3`/`e6b5a56` | 阶段 0 单独不具备完整用户态 Lab9 测试条件，已由后续阶段整合与四项官方测试验证；本次无课程要求内的功能遗留 |
| 文件对象 | 完成 | 实现 `file_init/alloc/open/close/read/write/lseek/dup/get_stat`，设备分发与 `file_table`/`open_file` 生命周期；官方 `test_2` 覆盖 open/dup/fstat/read/write/lseek/目录枚举，`self-test` 验证 fd 耗尽回滚与资源复用。证据：`AI-20261223-13`、`AI-20261223-14`、`AI-20261223-17`、`AI-20261223-18`；日志 `docs/lab-9-test-logs/test-2.log`、`self-test.log`，提交 `c87e72c`/`7d9b052`/`8ffe6ac`/`32bdf52` | 官方测试未覆盖非法 fd、全局 `N_FILE=128` 与进程 `N_OPEN_FILE_PER_PROC=10` 全部耗尽组合的每个错误分支，已通过源码审查、阶段内核级测试与自主黑盒测试补充；用户态测试不能直接读取内核 `file.ref` 数值，也不能直接证明磁盘位图与所有内部资源无泄漏 |
| 路径与链接 | 完成 | 实现 `dentry_search_2`、`dentry_transmit_from`/`dentry_logical_size`、绝对/相对路径与 cwd、`inode_to_path`、`path_create_inode`、`path_link`、`path_unlink`、目录父子 nlink 维护、已删除 cwd 拒绝创建/链接及 `/dev` 设备节点初始化；官方 `test_3`/`test_4` 通过。证据：`AI-20261223-11`、`AI-20261223-12`、`AI-20261223-14`、`AI-20261223-18`；提交 `e6b5a56`/`2247c04`/`7d9b052`/`32bdf52` | 目录采用单数据块、最多 64 个目录项和文件名最长 59 字节的课程简化模型，不支持符号链接或跨块目录；`test_3` 中 `link fail` 仅打印不退出是教师测试写法，但实际日志无该错误且硬链接成功 |
| 进程文件资源 | 完成 | 首进程 `fs_init` 与标准 fd 0/1/2、根 cwd；`proc_fork` 继承 `cwd` 与 `open_file`（`inode_dup`/`file_dup`）并复制页表/mmap/`heap_base`；`proc_exit`/`proc_wait`/`proc_free` 完成 ZOMBIE 回收并在自旋锁外释放 file/cwd 引用；官方四项测试均通过。证据：`AI-20261223-13`、`AI-20261223-15`、`AI-20261223-17`、`AI-20261223-19`；日志 `test-1..4.log`，提交 `c87e72c`/`962e73a`/`8ffe6ac` | 用户进程为单线程模型，未验证共享同一 PCB 文件表的多线程并发；进程 `wait` 对非法退出状态用户地址依赖有效用户栈缓冲，未做专门故障注入 |
| exec | 完成 | 实现 `sys_exec` 旧页表有界复制 path、argv 指针数组与至多 32 个参数（检查第 33 个指针为 NULL），一页临时 `argbuf` 在所有路径释放；`proc_exec` 完成 ELF 头/程序头表/入口 `V/U/X` 校验、调用教师 `prepare_heap`/`prepare_stack`、设置新 trapframe 与唯一提交点、释放旧页表及旧 mmap 描述；`syscall` 分发后重新取得 tf。官方 `test_1` 与临时坏 ELF/参数边界测试通过。证据：`AI-20261223-15`、`AI-20261223-16`、`AI-20261223-17`、`AI-20261223-19`；日志 `test-1.log`，提交 `962e73a`/`35612e3` | 教师提供的 `prepare_heap`/`load_segment`/`prepare_stack` 保留原有 panic/assert 语义，不提供 helper 内部故障完整恢复；用户栈仅一页 4KB，参数总大小受 `ELF_MAXARGS`/`ELF_MAXARG_LEN` 与栈空间限制；未测试所有 ELF 畸形变体 |
| 系统调用与整合 | 完成 | 核对 1～22 号系统调用声明、编号、参数宽度、返回值和分发表；实现 9～22 号系统调用、`user_range_accessible` 对路径/用户缓冲区的逐页权限与溢出检查、`sys_print_cwd` 临时页释放、`sys_get_dentries` 目录锁内枚举、`find_free_fd` 进程 fd 预检查与失败回滚；四项官方测试按 `test_2→test_3→test_4→test_1` 顺序通过，自主测试 15 条 PASS、`FD_FULL_TEST_PASS` 通过。证据：`AI-20261223-17`～`AI-20261223-20`；日志 `docs/lab-9-test-logs/test-1.log`～`test-4.log`、`self-test.log`，提交 `8ffe6ac`/`32bdf52`/`b0d169e` | 接口按教学框架简化，不等同完整 POSIX（如 `lseek` 越界夹取、无崩溃一致性与日志、`mmap` 仅匿名映射）；`sys_read/write` 等非法地址分支与部分 fd 错误分支未全部由官方测试动态覆盖，已做源码静态核对与临时/自主边界测试 |
