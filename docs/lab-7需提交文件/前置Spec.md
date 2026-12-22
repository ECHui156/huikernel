# Lab7 前置 Spec（学生版，C 框架）

本文件供两人小组与 AI 共同使用。先读本分支 `README.md`，再读第 1、2 节；只填写第 3 节的 D1–D3，按第 6 节分阶段实现，按第 4、5 节验收。提交材料仍以 `Spec提交模板.md` 为准，不增加提交项。

## 1. 实验目标

在 Lab6 的多进程内核上引入持久化磁盘，建立以 block 为单位的读写能力，并以 buffer cache 和 bitmap 管理磁盘资源。你将用 AI 实现当前分支 TODO，但必须先说明：异步磁盘 I/O 如何完成、缓存何时可复用、bitmap 如何保持资源分配正确。

本实验只构建文件系统的底层设施；不要求实现 inode、目录项或文件打开接口。

**开始本实验前：**老师分支仍保留前序实验的空函数。先把本组已经验收通过的 Lab6 代码合入当前分支并回归 Lab6 关键测试；确认多进程、sleep/wakeup 和内存管理正常后，再让 AI 只处理 Lab7 新增任务。否则磁盘 I/O 的睡眠/唤醒会建立在未完成的进程系统上，故障很难定位。

**继承接口提醒：**合入前序代码时，定义与声明必须一起保留；尤其 Lab5 已把 `uvm_mmap` 的定义和 `mem/method.h` 声明同步改为 `uint64`，不要被当前分支保留的旧 `void` 骨架覆盖。同时保留 Lab5 起记录的不可收缩初始堆顶（如 `heap_base`）：它依据实际镜像与保留映射建立，不能仅凭可变 `heap_top` 推断；fork 继承该边界。

## 2. 已有框架与不可改变的事实

下表中未以 `src/` 开头的源码路径，均相对本分支的 `src/kernel/`。

| 文件 | 接口/对象 |
|---|---|
| `fs/virtio.c` | `virtio_disk_init`、`virtio_disk_rw`、`virtio_disk_intr`；底层驱动已给出 |
| `fs/buf.c` | `buffer_init`、`buffer_get`、`buffer_put`、`buffer_write`、`buffer_freemem` |
| `fs/bitmap.c` | data block 与 inode 的 bitmap 分配/释放 |
| `fs/fs.c` | `fs_init`，读入并输出 superblock 信息 |
| `mem/kvm.c`、`trap/plic.c`、`trap/trap_kernel.c` | 磁盘寄存器映射、磁盘中断使能与分发 |
| `syscall/sysfunc.c` | bitmap 与 buffer 的测试系统调用 |

- 磁盘以 `BLOCK_SIZE` 为基本单位；`disk.img` 的布局为 `[superblock | inode bitmap | inode region | data bitmap | data region]`。
- `buffer_t.block_num` 和 `buffer_t.ref` 受全局 `lk_buf_cache` 保护；`buffer_t.data` 和 `buffer_t.disk` 受该 buffer 的睡眠锁 `slk` 保护。
- 活跃链表中 buffer 的 `ref > 0`，非活跃链表中 `ref == 0`；两条链都遵守 LRU：`head->next` 最活跃，`head->prev` 最不活跃。
- 磁盘 I/O 会等待中断完成，因此 `fs_init` 必须在可睡眠的进程上下文中运行，而不是早期内核初始化阶段。
- bitmap 中 bit 为 1 表示资源已分配，bit 为 0 表示空闲；bitmap 区域可能跨越多个 block。

**阅读依据：**本文是 C 框架的实验增量说明，不是独立于项目的完整实现需求。让 AI 同时阅读本分支 README、头文件、相关源码和测试；骨架中的空函数或临时 `return 0` 不代表正确行为。除本文明确说明的更正外，若材料与真实接口冲突，先记录冲突并向助教确认，不自行改测试或改用其他项目的接口。

### 2.1 关键接口约定

buffer 是一个磁盘块在内存中的缓存；hit 表示已有对应缓存，miss 表示需要装入目标块。LRU 表示按最近使用情况选择复用对象；bitmap 是用一个 bit 表示一项资源是否占用的位图。

| 接口/对象 | 调用前与调用后的约定 |
|---|---|
| `buffer_get(block_num)` | 成功返回时，已取得目标块的引用和该 buffer 的睡眠锁，数据可供访问；调用者用完必须 `buffer_put` |
| `buffer_write(buf)` | 调用者已经持有 buffer 睡眠锁；经 `virtio_disk_rw(buf, true)` 写入磁盘，不是仅标记一个稍后回写的 dirty 位 |
| `buffer_put(buf)` | 结束本次数据访问并归还引用；引用归零不等于立即释放 `data` 页，缓存仍可能再次命中 |
| `buffer_freemem(count)` | 回收符合条件的非活跃 buffer 的数据页，并把已回收节点的 `block_num` 置为 `BLOCK_NUM_UNUSED`；返回实际回收数量，不能当作“无条件清空所有缓存” |
| `buffer_t.disk` | 已给驱动用它表示 I/O 尚未完成；中断处理清除状态并唤醒等待者。它不是 dirty 位，不要自行改变含义 |
| `bitmap_alloc_block()` / `bitmap_alloc_inode()` | 分别返回全局 data block 号和 inode 号，不是 bitmap 所在块的编号；修改位图后需持久化 |

耗时的磁盘读写和等待 buffer 睡眠锁不能一直占着全局 `lk_buf_cache` 自旋锁。驱动内部的 `vdisk_lock` 有配套 `proc_sleep` 释放/恢复协议，不要修改已给驱动来规避死锁。

### 2.2 本实验依赖链

superblock（超级块）保存磁盘布局，读取它已经需要 buffer，不是只接通磁盘中断就能完成。

```text
Lab6 进程 + sleep/wakeup
        ↓
磁盘映射与中断 + 已给 VirtIO 驱动
        ↓
buffer 读写与生命周期 → 读取 superblock（官方测试 1）
        ↓
bitmap 分配/释放（官方测试 2）
buffer LRU 的完整行为另由官方测试 3 检查
```

不重写 VirtIO 驱动，不引入通用延迟写回策略。链表移动位置按本分支 README 的 hit、miss、put 三类规定分别核对，不套用其他操作系统的缓存算法。

## 3. 小组需要补全的 Spec 决策

只修改本节的六个“学生填写”区域，保留问题和其他章节。每题可用 3–6 条短句、小表或箭头图作答，不设字数下限；复杂问题按下面子问题分点写，不必凑成一大段。写清处理条件、结果和理由，并在第二个填写区选一个相关失败现象及验证方法；无需每个子问题另做一份测试。

### D1：一次 block I/O 的完成路径

**问题：**

1. 从一次 block 读取或写入开始，写出请求、等待、中断处理、唤醒的先后关系。
2. 说明 buffer 睡眠锁与缓存全局自旋锁分别保护什么，以及哪里不能一直持有全局自旋锁。
3. 解释为什么 main 早期不能直接读取 superblock。

**本组决策（学生填写）：**

- 持有 buffer 睡眠锁后，调用 virtio_disk_rw，驱动设置 disk = true，提交请求并通知设备。
- 请求进程通过 proc_sleep 睡眠等待，期间释放驱动锁；磁盘中断经 PLIC 分发至 virtio_disk_intr，清除 disk 标志并唤醒进程。
- 睡眠锁保护 buffer 数据及 I/O 访问，全局自旋锁保护块号、引用计数和链表。等待睡眠锁或执行磁盘 I/O 前必须释放全局自旋锁。
- main 早期没有可睡眠的进程，因此由 proczero 首次进入 proc_return 并释放进程锁后调用一次 fs_init。

**时序、失败现象与验证方法（学生填写）：**

提交请求 → 进程睡眠 → 磁盘中断 → 清除完成标志并唤醒 → 进程继续执行。若测试 1 卡在读取超级块，依次检查请求提交、PLIC 中断使能、中断分发及睡眠唤醒过程。

### D2：buffer cache 的状态与复用

**问题：**

1. 分行写出 active hit、inactive hit、miss、put 后引用归零时的引用和链表变化。
2. 对照 README 标明各情况移动到哪一端；不要把所有情况统一写成“移到队首”。
3. 给出允许 `buffer_freemem` 释放数据页的条件，以及一个不能复用的例子。

**本组决策（学生填写）：**

- active hit：ref++，移至活跃链表的 head->next。
- inactive hit：ref 从 0 变为 1，移至活跃链表的 head->next，复用原有数据。
- miss：取非活跃链表的 head->prev，更新块号，置 ref = 1，移至活跃链表的 head->prev，按需分配数据页并读入目标块。
- put：释放睡眠锁后将 ref 减 1，归零时移至非活跃链表的 head->next，否则保持原位。

**锁、边界与验证方法（学生填写）：**

- 在全局自旋锁下更新引用和链表，先取得引用，再释放全局锁并获取睡眠锁。
- buffer_freemem 从非活跃链表尾部向前扫描，仅回收 ref == 0 且 data != NULL 的数据页，清空指针并将块号置为 BLOCK_NUM_UNUSED，返回实际回收数量。
- ref > 0 的 buffer 不可复用或回收。保留一个引用后执行 flush，验证该块仍然有效；归还引用后再次回收，检查块号是否重置。

### D3：bitmap 的资源一致性

**问题：**

1. 说明如何由资源编号定位 bitmap 的 block、字节和 bit。
2. 写出申请/释放时 bit 的变化以及写回时机；说明最后一块不足整块时只处理哪些 bit。
3. 给出一个重复释放或越界分配的例子，说明如何拒绝或防止。

**本组决策（学生填写）：**

- 数据块编号减去 sb.data_firstblock 得到相对编号 i，inode 编号直接作为 i，均需先检查合法范围。
- 设 B = BIT_PER_BLOCK，位图块号为对应位图首块号加 i / B，块内字节下标为 (i % B) / 8，位掩码为 1U << (i % 8)。
- 申请时逐块查找首个空闲位并将 0 置为 1，返回对应全局编号；无空闲位时返回 (uint32)-1。最后一块仅扫描剩余有效位。
- 释放时检查对应位是否为 1，再清为 0。检查与修改均持有 buffer 睡眠锁，修改后调用 buffer_write 写回，再调用 buffer_put。

**失败结果与验证方法（学生填写）：**

连续释放同一数据块两次，第二次发现对应位已为 0，应拒绝修改和写回。通过打印位图确认两次释放后的状态一致，再重新申请，验证该块能够正常复用且不会被重复分配。

## 4. 官方测试与提交证据

按旧 README 替换 `src/user/initcode.c` 并运行：

1. `official-test-1.png`：读入 superblock，显示文件系统布局信息。
2. `official-test-2.png`：data bitmap 与 inode bitmap 的申请、释放和显示。
3. `official-test-3.png`：block 写入/读回，以及 buffer cache 的 LRU、put、flush 状态。

自主测试应改变一种资源边界，例如重复获取同一 block、释放后重新申请，或尝试超过有效 bitmap 范围的请求；写清它验证 D1/D2/D3 的哪一项。

## 5. AI 审查清单

- 是否在缺少 buffer 睡眠锁时读写 `data`，或在缺少全局锁时改动 `ref`/链表？
- 是否将仍被引用（`ref > 0`）的 buffer 当作 LRU 牺牲者或释放其 `data`？
- 磁盘中断是否被 PLIC/内核 trap 正确识别并交给 `virtio_disk_intr`？
- bitmap 操作是否只扫描一个 block、忽略有效范围，或忘记把修改写回？
- 是否把会 sleep 的文件系统初始化放进不可睡眠的早期启动路径？

## 6. AI 实施与调试

### 6.1 按依赖分阶段实现

开始编码前，让 AI 列出本阶段要修改的 TODO、调用依赖和测试入口，并解释如何遵守本组 D1–D3。AI 可以读取整个当前分支来检查依赖；修改范围以当前阶段为主，确需联动的文件应说明原因。不要只给孤立函数，也不要让 AI 一次重做全部前序实验。

| 阶段 | 本轮实现与依赖 | 检查点 |
|---|---|---|
| 1. 启动磁盘读写 | 同时完成设备映射、中断分发、buffer 初始化/get/put/读写及 `fs_init`；使用 Lab6 的睡眠与唤醒 | 官方测试 1：能输出 superblock；此时必须已有基本 buffer 功能 |
| 2. 完整缓存行为 | 补齐并检查 active/inactive hit、miss、LRU、引用及 `buffer_freemem`，接通相关测试系统调用 | 官方测试 3：block 读回和全部缓存状态 |
| 3. 位图管理 | 在阶段 1、2 的 block 读写之上实现 bitmap 跨块扫描、申请/释放和写回 | 官方测试 2，最后回归三组测试 |

本表对应的官方测试运行顺序为“测试 1 → 测试 3 → 测试 2”；提交截图仍按 README 的官方测试编号命名。测试前按 README 将 `N_BUFFER` 设为 `N_BUFFER_TEST`，否则给定 `buffer_print_info` 会触发断言。

| 现象 | 先查什么 |
|---|---|
| 读取 superblock 卡住 | buffer 是否已实现、是否处于进程上下文、PLIC 分发和 I/O 唤醒 |
| 缓存状态与示例不一致 | hit/miss/put 对应的链表端点，而非只看数据是否读对 |
| 分配越界或重复分配 | 最后一块有效 bit 范围、局部索引到全局编号换算、写回 |

### 6.2 测试失败后怎样修订

先记录失败命令、关键输出和预期结果，再区分原因：

- 环境或构建错误：先检查工具链、路径和测试切换，不为此修改 D1–D3。
- 前序实验回归或依赖未完成：先修复前序功能或补齐当前阶段的调用依赖。
- D1–D3 与 README/框架事实冲突或遗漏关键条件：先修改对应决策，再让 AI 调整实现。
- D1–D3 正确但代码没有遵守：让 AI 修代码，不把正确的 Spec 改成迁就错误实现的说法。

暂时无法判断时，让 AI 对照“决策原文、相关代码、失败输出”提出可验证的原因，一次验证一个。保留测试与断言；按 README 切换测试程序、参数或指定调试配置是允许的，删断言、改预期输出或伪造结果不是验收。

已有提交模板要求的协作摘要与反思即可记录这些判断，不另交长篇日志。
