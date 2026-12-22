# Lab7 AI 协作摘要（prompts.md）

- 使用工具：Claude Code（实际模型：DeepSeek-V4.1-Flash）
- 完整使用台账：`docs/ai-usage.md`
- 说明：以下提示词均来自实际协作记录；标注“提示词原文”的内容为台账中保存的原文摘录，标注“提示摘要”的内容是对实际任务的简要记录，不是逐字对话。

## 1. Lab7 骨架合并与 Lab1–6 已有实现保留（2026-12-21）

- **协作目标**：将教师 `other/lab7` 分支的 Lab7 骨架并入本地 `lab-7` 分支，同时保留本地已经完成的 Lab1–6 实现，避免教师旧骨架覆盖已有功能。
- **提示摘要**：以“资深 Git 代码合并专家”的角色分析 `other/lab7` 相对 `other/lab6` 和本地 HEAD 的差异，先输出分析报告，再按纯新增、类别 1、类别 2、类别 3 分类处理文件，并记录到 `docs/ai-usage.md`；要求先不要直接修改文件。
- **提供给 AI 的上下文**：`README.md`、`前置Spec.md`、Git 历史、`other/lab6..other/lab7` 差异、`HEAD` 与暂存区状态、现有 `src/kernel/fs/` 和 `src/mkfs/` 文件。
- **AI 实际分析与修改**：
  - 核对 51 个路径：13 个纯新增保留；38 个已修改文件按类别处理；23 个类别 1 文件恢复本地 `HEAD`；`main.c` 恢复本地初始化流程后增加 `fs/mod.h` 与 `virtio_disk_init()` 调用；`sysfunc.c` 恢复本地实现后追加 11 个 Lab7 系统调用骨架；13 个类别 3 文件保留教师版本。
  - 保留本地 `sleeplock.c`、`proc/type.h` 的 `heap_base` 以及 Lab1–6 已实现的页表、进程和系统调用代码；教师新增的 `fs/virtio.c`、`fs/type.h`、`fs/method.h`、`mkfs/mkfs.c` 等作为骨架保留。
  - 合并后检查构建：临时副本默认 `make -k build` 因 Lab7 TODO 空函数触发 `-Werror=return-type`/未使用告警，使用 `-Wno-error` 可生成内核及镜像，说明合并和编译骨架成立，功能实现留待后续阶段。
- **本组审查与测试依据**：人工检查类别 1 文件与 `HEAD` 一致、类别 3 与教师版本一致，`main.c` 仅两行增量，`sysfunc.c` 仅追加 stub；确认未把教师提供的完整 VirtIO 驱动误当作本地实现。此前填写的前置 Spec D1–D3 也在随后由 AI 逐项核对并记录（`AI-20261222-01`），仅审查和提出文字建议，未修改答案。
- **关联提交**：`78adbaa`（Lab7 骨架合入）；Spec 填写与审查记录为 `a9ca10e`。

## 2. 磁盘映射、中断、superblock 与 Buffer/LRU 实现（阶段 1/2，2026-12-22）

- **协作目标**：完成第一阶段磁盘 MMIO 映射、VirtIO 中断分发、基础 buffer 和超级块读取，并通过官方测试 1；完成第二阶段完整 buffer cache 的 LRU 管理、内存回收和相关系统调用，并通过官方测试 3。
- **对应 Spec 决策**：D1 一次 block I/O 的完成路径与 `proc_return` 中初始化 `fs_init`；D2 active/inactive hit、miss、put 的引用/链表移动方向及 `buffer_freemem` 回收条件。
- **提示词原文**：

  > 根据README、前置 Spec 等等相关文件，完成：第一阶段完成磁盘映射、中断、基础 buffer、superblock 初始化，通过官方测试 1。第二阶段完成完整 LRU 缓存管理、内存回收和相关系统调用，通过官方测试 3。

- **AI 实际修改内容**：
  - `src/kernel/mem/kvm.c`：`vm_getpte` 支持 `pgtbl == NULL` 时使用内核页表；`kvm_init` 映射 `VIRTIO_BASE`。
  - `src/kernel/trap/plic.c`、`trap_kernel.c`：使能并分发 `VIRTIO_IRQ` 到 `virtio_disk_intr`。
  - `src/kernel/proc/proc.c`：`proc_return` 释放进程锁后仅对 PID 1 调用一次 `fs_init()`。
  - `src/kernel/fs/fs.c`：`fs_init` 初始化 buffer，读取 block 0 到 `sb`，校验 `FS_MAGIC` 并调用已有 `sb_print`。
  - `src/kernel/fs/buf.c`：实现 `buffer_init`、`buffer_get`（active hit/inactive hit/miss 规则）、`buffer_put`、`buffer_read`/`buffer_write`、`buffer_freemem` 和 `buffer_print_info` 的调用路径；增加 `buf_valid[]` 处理 miss 加载与数据有效性。
  - `src/kernel/syscall/syscall.c`、`sysfunc.c`：注册并实现 `SYS_get_block`～`SYS_flush_buffer`；说明 `fs/mod.h` 中所需的跨模块声明。
- **本组审查与测试依据**：对照 README 的 LRU 端点规则（不能套用通用缓存实现）逐项检查 move-to-head/tail；在临时副本 clean build，官方测试 1 输出完整 `disk layout information` 与 `hello, world!`；临时将 `N_BUFFER` 设为 `N_BUFFER_TEST` 后运行官方测试 3，核对 `state-1`～`state-6` 和 `ABCDEFGH` 读回。阶段 3 的 bitmap 函数保持安全占位，未提前修改测试或 `virtio.c`。
- **发现的问题与后续处理**：后续审查发现 `buffer_get` 耗尽时原先以断言终止、缺少 `buffer_is_held` 参数校验以及用户栈拷贝问题，均在后继协作中按实际复现场景修复，不把官方测试表面通过当作所有边界均已覆盖。
- **关联提交**：`8d65597`（磁盘缓冲、LRU 缓存与 bitmap 管理的核心实现）。

## 3. Bitmap 跨块分配、释放与持久化（阶段 3，2026-12-22）

- **协作目标**：完成 data bitmap 与 inode bitmap 的跨块扫描、分配、释放、写回持久化及相关系统调用，通过官方测试 2。
- **对应 Spec 决策**：D3 由资源编号定位 bitmap 块、字节和 bit；最后一块仅处理有效位；申请置位、释放清位后写回并防止重复释放和越界分配。
- **提示词原文**：

  > 继续完成 bitmap 分配、释放与持久化，通过官方测试 2。

- **AI 实际修改内容**：
  - `src/kernel/fs/bitmap.c`：实现 `bitmap_search_and_set`（按字节/bit 扫描、限制 `valid_count`、找到 0 后置位、`buffer_write`、`buffer_put`）、`bitmap_clear`、`bitmap_alloc_block`/`bitmap_alloc_inode`（逐块扫描，最后一块使用 `MIN(BIT_PER_BLOCK, total - offset)`，返回全局资源编号）以及范围检查后的释放。
  - 明确 data block 的全局编号换算为 `sb.data_firstblock + offset + index`，inode 为 `offset + index`；bitmap 块号与资源编号分别计算，不混淆。
  - `src/kernel/syscall/sysfunc.c`、`syscall.c`：实现并注册 `SYS_alloc_block`、`SYS_free_block`、`SYS_alloc_inode`、`SYS_free_inode`、`SYS_show_bitmap`；`sys_show_bitmap` 按 `0 -> data_bitmap`、`1 -> inode_bitmap` 映射。
- **本组审查与测试依据**：检查扫描范围不会访问最后一块的无效 bit；检查释放重复 bit 不再次写盘但仍归还 buffer。临时副本设置 `N_BUFFER_TEST` 后 clean build，官方测试 2 输出数据块 `1067`～`1086`、数组偶数下标释放后剩余 `1068/1070/.../1086`、全释放，以及 inode `0`～`19` 全释放；回归官方测试 1、3 保持通过。
- **后续改进**：该阶段最初沿用 `void` 返回导致 buffer 耗尽时上层无法感知失败，后续 `AI-20261222-07` 将内部状态与系统调用返回值补齐（见第 5 节）。
- **关联提交**：`8d65597`。

## 4. 用户栈按需扩展与 buffer 资源耗尽路径修复（2026-12-22）

- **协作目标**：修复官方测试 3 在部分 GCC 栈布局下通过内核拷贝访问未映射用户栈页时的 `uvm_copyout` panic，以及 `buffer_get` 无可用节点返回 `NULL` 与上层失败处理不一致的问题。
- **对应 Spec 决策**：D1/D2 中内核拷贝用户数据、buffer 引用和 buffer 参数校验的接口约定；不修改测试、不提前增加初始栈页、不修改编译选项。
- **提示摘要 1（用户栈）**：检查不同 GCC 版本下测试 3 的用户栈按需扩展问题，独立核实原因；要求复用 `uvm_ustack_grow`，核对当前进程/页表/合法栈范围并维护 `ustack_npage`，不得把任意未映射或权限错误地址当作扩栈；同步审查 `SYS_read_block`/`SYS_write_block`；在独立副本验证官方测试与跨页栈回归。
- **提示摘要 2（buffer 失败路径）**：审查 `buffer_get` 无空闲时 `assert` 与 `sys_get_block` 不能生效的 `NULL -> -1` 逻辑矛盾；检查合法块号范围（block 0 是合法 superblock）、所有 `buffer_get` 调用者和 `sys_put/read/write_block` 对 buffer 地址/引用/睡眠锁归属的校验；保留内部不变量断言，在临时副本做边界和官方回归测试。
- **AI 实际修改内容**：
  - `src/kernel/mem/uvm.c`：新增 `uvm_copy_pte`，仅当 PTE 未映射且当前进程 `RUNNING`、`myproc()->pgtbl == pgtbl` 时调用 `uvm_ustack_grow`，成功后更新 `ustack_npage` 并重查 PTE；`uvm_ustack_grow` 增加页表非空、最大页数、地址上下界和新页数检查；`uvm_copyin`/`uvm_copyout` 改用它，保留原有权限断言。
  - `src/kernel/fs/buf.c`、`method.h`：无空闲节点时释放 `lk_buf_cache` 返回 `NULL`；新增 `buffer_is_held` 检查指针属于 `buf_cache`、当前进程持有 `slk` 且 `ref > 0`、`block_num` 有效；`buffer_get` 内部不破坏链表/ref/valid。
  - `src/kernel/fs/fs.c`、`bitmap.c`、`sysfunc.c`：`fs_init` 增加空指针断言；bitmap 调用者处理 `buffer_get == NULL`；`sys_get_block` 增加 `block_num < sb.total_blocks` 上界检查；`sys_put_block`/`sys_read_block`/`sys_write_block` 对非法 buffer 返回 `-1`。
- **本组审查与测试依据**：基线临时副本通过把 `SYS_read_block` 指向合法未映射栈页复现 `panic! uvm_copyout: user page not mapped`；修复后 clean build，官方测试 1/3/2 通过，自定义 `stack_copy_regression: PASS`、Lab5 栈扩展 `1 -> 4` 与 Lab6 测试 3 回归通过；buffer 边界测试输出 `buffer_failure_test: PASS`，覆盖 8 buffer 全部活跃、第 9 块返回 `-1`、归还复用、活跃 buffer 不被 flush 回收、块号边界和非法 buffer 参数。
- **关联提交**：`de42acf`（用户栈按需扩展与 buffer 失败路径）。

## 5. Bitmap 错误传播与同进程 buffer 自死锁修复（2026-12-22）

- **协作目标**：修复 buffer 耗尽时 bitmap 释放/打印失败却返回 0 的问题，并修复同一进程重复获取尚未归还的同一个 buffer 时等待自身睡眠锁的自死锁。
- **对应 Spec 决策**：D2 的 buffer 不可重入引用边界和 D3 的 bitmap 一致性/错误传播；保持原有教师公共 `void` 接口兼容，同时将失败状态传播到系统调用。
- **提示摘要 1（bitmap 错误传播）**：采用方案 A–D：`bitmap_clear` 返回 `bool`；新增 `bitmap_try_free_block`、`bitmap_try_free_inode`、`bitmap_try_print`，保留原 `void` 包装；系统调用 `sys_free_block`/`sys_free_inode`/`sys_show_bitmap` 正确返回失败；内部 `bitmap_search_and_set` 区分 `BITMAP_FOUND`/`BITMAP_FULL`/`BITMAP_ERROR`，保留跨块扫描、最后有效位和写回顺序，不修改官方测试/驱动/Makefile/前置 Spec，不引入无限等待。
- **提示摘要 2（自死锁）**：核对 `sleeplock_holding`、睡眠锁/自旋锁和 `proc_sleep`/`proc_wakeup` 的锁顺序；若安全则在 `buffer_get` active hit 增加 `ref`/移动 LRU 之前检查当前进程是否已持有目标 `slk`，命中则释放 `lk_buf_cache` 返回 `NULL`；保留不同进程正常等待交接；禁止递归睡眠锁、直接返回已持有指针、忙等待和改变 LRU 规则。
- **AI 实际修改内容**：
  - `src/kernel/fs/bitmap.c`：新增 `bitmap_result_t` 三态搜索；`bitmap_clear` 返回 `bool`（重复释放、越界、buffer 失败返回 `false`，每条成功获取路径均 `buffer_put`）；新增 try 释放/打印接口和兼容包装；整理 `bitmap_print` 成功路径输出顺序。
  - `src/kernel/fs/method.h`：增加 `bitmap_try_free_block`、`bitmap_try_free_inode`、`bitmap_try_print` 声明。
  - `src/kernel/syscall/sysfunc.c`：`sys_free_block`/`sys_free_inode` 返回 `0` 或 `(uint64)-1`；`sys_show_bitmap` 通过 `bitmap_try_print` 返回状态。
  - `src/kernel/fs/buf.c`：active hit 中增加：
    ```c
    if (sleeplock_holding(&node->buf.slk)) {
        spinlock_release(&lk_buf_cache);
        return NULL;
    }
    ```
    锁顺序核实为 `lk_buf_cache → slk.lock`，不睡眠且不调用 `buffer_is_held`，不改变其他进程的等待路径。
- **本组审查与测试依据**：临时 `N_BUFFER_TEST=8` 测试 `bitmap_status_test: PASS`（全 buffer 占用时 free/show/alloc 均 `-1`，释放 buffer 后重试成功，flush 后位图持久化，重复和越界释放失败，首块 bitmap 满后扫描下一块得到 33835/32768）和 `alloc_exhaust_test: PASS`；`self_reget_test: PASS`（同进程重复获取 5000/5001 立即 `-1`，active 顺序与 `ref=1` 不变，put 后重取正常）、`indirect_bitmap_test: PASS`（持有 bitmap block 时操作返回 `-1`）及 `cross_proc_test: PASS`（子进程等待父进程 put 后正常获得 block 6000）；官方测试 1/3/2 均通过；`buf.c` 的改动保留所有原有断言和 LRU 规则。
- **关联提交**：`feef6b0`。

## 6. mkfs 容量偏移与 block_read 语义修复（2026-12-22）

- **协作目标**：独立核查教师 `mkfs` 生成镜像只有 4 GiB 的容量问题并最小修复；随后修复教师 `mkfs` 中 `block_read` 误用 `write` 的单行语义错误。
- **对应 Spec 决策/约束**：磁盘布局、超级块、魔数、`BLOCK_SIZE=4096`、`N_INODE=65536`、`N_DATA_BLOCK=1310720` 不变；不缩小容量、不改测试/预期输出、不重写 `mkfs`、不修改 VirtIO 驱动；保持 `434d5f7` 中 `off_t` 偏移修复，不误改 `block_write`。
- **提示摘要 1（容量）**：核查 `src/mkfs/mkfs.c` 中 `BLOCK_SIZE * block_num` 的 32 位无符号乘法回绕，并审查 `block_write`/`block_read` 的偏移与返回值检查；在课程未明确禁止修改该文件时，仅对必要文件偏移计算最小修复，优先使用 `off_t`；在独立临时副本验证镜像大小、超级块、4 GiB 前后与最后合法块读写以及官方测试 1/3/2，区分逻辑大小和实际占用空间。
- **提示摘要 2（block_read）**：在确认 `block_read` 错误调用 `write` 后，仅将该行精确改为 `read`，保留 `off_t` 计算和 `lseek` 检查，不修改 `block_write`、布局、内核、驱动、Makefile 和测试；当前 `mkfs` 主流程未调用 `block_read`。
- **AI 实际修改内容**：
  - `src/mkfs/mkfs.c`（`434d5f7`）：`block_write`/`block_read` 均使用 `off_t offset = (off_t)block_num * BLOCK_SIZE;`，`lseek` 返回值与 `offset` 比较；其余逻辑未变。
  - `src/mkfs/mkfs.c`（`ceb3248`）：仅将 `block_read` 中 `if(write(disk_fd, buf, BLOCK_SIZE) != BLOCK_SIZE)` 改为 `if(read(disk_fd, buf, BLOCK_SIZE) != BLOCK_SIZE)`。
- **本组审查与测试依据**：基线与修复版在临时副本使用 `gcc -Werror -Wall -I.` 编译；修复版 fresh 镜像逻辑大小 `5,373,079,552` 字节，超级块全部字段匹配（`magic=0x12341234`、`block_size=4096`、`total_blocks=1311787`、`total_inodes=65536`）；主机与内核路径验证 block 1048575/1048576/1311786 和低块 5000 读写位置正确、邻居块与 superblock 未覆盖；官方测试 1/3/2 通过；`block_read` 单行修复后 `host_block_read_test: PASS`，验证读取 1048576/2 块写入调用者缓冲区且磁盘不被覆盖，`block_write(3)` 仍正常。
- **关联提交**：`434d5f7`、`ceb3248`。
