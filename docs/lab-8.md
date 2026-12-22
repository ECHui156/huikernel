# LAB-8 实验报告：文件系统之数据组织与层次结构

## 1. 实验目标

1. 在 Lab7 的 block 级磁盘管理基础上，理解并实现以 `inode` 为单位的文件数据组织：直接索引、一级间接索引和二级间接索引如何把逻辑块映射到物理块。
2. 理解 `inode_disk_t` 与内存 `inode_t` 的区别，掌握 `ref`、`nlink`、`valid_info`、延迟加载、写回以及删除时的资源回收。
3. 掌握 inode cache 中自旋锁与睡眠锁的职责分工，保证引用计数、缓存槽复用、并发创建与删除时的一致性。
4. 理解单 block 目录、`dentry_t` 目录项的组织方式，实现目录项的查找、创建和删除，以及 `size` 与空槽的管理。
5. 实现绝对路径逐层解析和父目录解析，理解逐层加锁、引用转移、失败释放和根目录特殊情况的处理。
6. 将 Lab8 文件系统初始化接入已有 `fs_init()`，复用 Lab7 的 buffer cache、bitmap、VirtIO 块设备和 Lab1–Lab6 的进程、内存、锁及陷阱机制，并完成四组官方测试与边界自主测试。

本实验不要求实现完整的 `open`/`read`/`write` 文件接口、设备文件、ELF 执行或相对路径解析；这些属于后续 Lab9 的范围。

## 2. 实验环境

| 项目 | 实际配置 |
| --- | --- |
| 主机操作系统 | Ubuntu 22.04.5 LTS（Linux 6.8.0-149-generic，x86_64） |
| 主机编译器 | `gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0`，用于编译 `mkfs` |
| RISC-V 交叉编译器 | `riscv64-linux-gnu-gcc (Ubuntu 11.4.0-1ubuntu1~22.04) 11.4.0` |
| QEMU | `qemu-system-riscv64` 5.1.0 |
| 目标机配置 | `CPUNUM = 2`（双核），`-m 128M` |
| 编译选项 | `-Wall -Werror -O -fno-omit-frame-pointer -ggdb -gdwarf-2` 等，详见 `common.mk` |
| 构建与运行 | 独立临时副本中执行 `make -s build`，再以 `make -s run` 或 QEMU 相同配置运行 |
| 磁盘镜像 | `target/mkfs/disk.img`，逻辑大小 `5,373,079,552` 字节（约 5 GiB），通过 VirtIO MMIO 接入 |
| buffer 配置 | 默认 `N_BUFFER = 32 * 512 = 16384`，Lab8 测试未修改该默认值 |
| inode cache 配置 | 内核内存缓存 `N_INODE = 64`；磁盘总 inode 数为 `65536` |
| 日志与截图记录 | `docs/lab-8-test-logs/test-1.log`～`test-4.log`、`self-test.log`；截图位于 `docs/lab-8需提交文件/tests/` |

测试均在从未修改正式内核入口的独立临时副本中完成，每组使用重新生成的 fresh 磁盘镜像。官方测试 2 的大文件写入持续运行至完整输出 `test end`，没有因短时间无输出而提前判断超时或死锁。截图按照 Lab7 已采用的相同方式，由本次真实 QEMU 串口日志渲染为终端面板样式；没有复制教师参考图片，也没有伪造测试输出。

## 3. 实验内容

### 3.1 文件与改动概览

| 文件 | Lab8 相关角色 |
| --- | --- |
| `src/kernel/fs/type.h` | 教师提供的超级块、`inode_disk_t`、`inode_t`、`dentry_t`、索引范围宏和文件名长度等定义 |
| `src/kernel/fs/inode.c` | 实现 inode cache、inode 生命周期、索引块/数据块映射、读写、删除回收及并发一致性修复 |
| `src/kernel/fs/dentry.c` | 实现 `dentry_search/create/delete`、`__path_to_inode` 及路径边界修复 |
| `src/kernel/fs/fs.c` | 保留 Lab7 的 buffer/superblock 初始化检查，增加 `inode_init()` |
| `src/kernel/fs/method.h` | 合并本地 buffer/bitmap 声明与教师 Lab8 inode/dentry 接口声明 |
| `src/kernel/lib/method.h`、`src/kernel/lib/utils.c` | 保留本地原有接口并加入教师 `strlen` 声明/实现 |
| `src/mkfs/mkfs.c`、`src/mkfs/mkfs.h` | 教师新版 mkfs：根目录、`.`、`..`、`ABCD.txt`、`abcd.txt` 初始化；保留本组 `off_t` 偏移修复 |
| `src/mkfs/mkfs.c` 中的 `block_rw` | 以 `off_t` 计算文件偏移，读/写分支分别调用 `read`/`write`，避免旧 32 位偏移溢出 |
| `src/kernel/fs/buf.c`、`bitmap.c`、`virtio.c` | Lab7 已有底层实现和教师 VirtIO 驱动，Lab8 直接复用而不重写 |
| `src/kernel/proc/proc.c` | Lab7 已有 `proc_return()` 中 PID 1 调用 `fs_init()` 的接线 |

### 3.2 教师框架、Lab7 基础与本组实现

- **教师直接提供**：Lab8 的 `README.md`、`前置Spec.md`、提交模板、参考图和四组官方测试；`fs/type.h` 的 `inode_disk_t`/`inode_t`/`dentry_t` 与索引宏；新版 `mkfs.h`/`mkfs.c` 的根目录和初始文件镜像制作流程；`fs/inode.c`、`fs/dentry.c` 的函数骨架、注释、`inode_print`、`dentry_print`、`get_element` 及路径入口包装；`src/kernel/fs/virtio.c` 的 VirtIO 驱动。
- **Lab7 已有功能**：`fs_init()` 的 buffer 初始化和超级块读取、`buf.c` 的 buffer cache/LRU 与睡眠锁、`bitmap.c` 的申请/释放/写回/错误传播、VirtIO MMIO 映射、PLIC/陷阱中断接线、进程睡眠唤醒、系统调用分发、`uvm_copyin`/`uvm_copyout` 与用户栈按需扩展逻辑，以及 `mkfs` 的 `off_t` 偏移修复。
- **Lab8 本组实现**：`inode.c` 中所有生命周期、索引映射、数据读写和删除回收函数；`dentry.c` 中目录项管理和绝对路径解析函数；`fs_init()` 中 `inode_init()` 调用；以及完成官方测试后额外修复的 inode 并发删除/创建竞争、超长路径分量截断和非法 inode 编号检查。
- **测试材料**：正式 `src/kernel/fs/fs.c` 不保留测试入口；四组官方测试和自主测试只在临时副本的 `fs_init()` 中插入运行，测试结果和日志保存在 `docs/` 目录中。

### 3.3 Git 提交节点

| 提交 | 内容 |
| --- | --- |
| `3e24ea5` | 合并教师 Lab8 骨架：保留 Lab8 TODO 骨架与类型定义，恢复本地 Lab1–7 实现，精确合并 `fs/method.h`、`lib/method.h`、`mkfs.c` |
| `a21c009` | 填写 Lab8 `前置Spec.md` D1–D3 六处学生填写区域，并清理可由 `make debug` 重新生成的 `.gdbinit` |
| `8eb8a27` | 实现 Lab8 阶段 1、2：inode cache/生命周期/锁管理、三级索引映射、数据读写及 `fs_init` 中的 `inode_init()` |
| `2d1735c` | 实现 Lab8 阶段 3、4：目录项查找/创建/删除、绝对路径与父目录解析 |
| `0e35948` | 运行四组官方测试，保存真实串口日志 |
| `4097cec` | 修复 inode 并发删除/创建竞争、超长路径分量截断误匹配、目录项 inode 编号越界检查 |

## 4. 实验原理与总体设计

### 4.1 模块层次

文件名和文件内容是两层不同的映射关系。目录项负责把路径分量映射到 inode 编号；inode 再把文件的逻辑块映射到磁盘数据块和索引块。Lab8 在 Lab7 的 block/buffer/bitmap 基础之上增加以下层次：

```mermaid
flowchart TD
    P["路径字符串"] --> PE["__path_to_inode 逐层解析"]
    PE --> DS["dentry_search"]
    DS --> DI["目录数据块 Buffer"]
    PE --> IG["inode_get 引用获取"]
    IG --> IC["inode_cache 内存缓存"]
    IC --> IRW["inode_rw 磁盘 inode 读写"]
    IRW --> IB["inode region 数据块 Buffer"]
    IC --> LI["locate_existing_block / locate_or_add_block"]
    LI --> IDX["直接 / 一级 / 二级索引块"]
    IDX --> DB["数据块 Buffer"]
    DB --> BC["buf.c Buffer Cache"]
    IRW --> BC
    BC --> V["virtio.c 块设备驱动"]
    V --> DISK["disk.img"]
    LI --> BM["bitmap.c 数据块与索引块申请/释放"]
    BM --> BC
    IC --> LC["lk_inode_cache 自旋锁"]
    IC --> SLK["每个 inode 的 slk 睡眠锁"]
```

### 4.2 两个核心对象的区别

| 对象 | 所在位置 | 主要字段 | 保护方式与作用 |
| --- | --- | --- | --- |
| `inode_disk_t` | 磁盘 inode region 的 64 字节记录 | `type/major/minor/nlink`、`size`、`index[13]` | 持久化元数据；由内存 inode 的 `slk` 在读写时保护，通过 `inode_rw()` 与内存双向复制 |
| `inode_t` | 内核静态 `inode_cache[64]` | `disk_info`、`valid_info`、`inode_num`、`ref`、`slk` | `disk_info/valid_info/inode_num` 由 `slk` 保护；`ref` 由 `lk_inode_cache` 保护；`slk` 串行化延迟加载、写回、读写和删除 |

磁盘共有 `65536` 个 inode，而内存缓存只有 `N_INODE = 64` 个槽位。`inode_rw()` 通过下面的计算定位磁盘上的 inode：

```c
uint32 block_num = sb.inode_firstblock + ip->inode_num / INODE_PER_BLOCK;
uint32 byte_offset = (ip->inode_num % INODE_PER_BLOCK) * sizeof(inode_disk_t);
```

其中 `INODE_PER_BLOCK = BLOCK_SIZE / sizeof(inode_disk_t) = 4096 / 64 = 64`，即每个 4096 字节的 inode region 块包含 64 个 inode。

### 4.3 内存缓存与磁盘状态的关系

- `inode_get()` 返回持有引用的内存 inode，但不返回已加锁状态；缓存未命中时新占用槽位并令 `valid_info = false`，直到第一次 `inode_lock()` 才通过 `inode_rw(ip, false)` 经底层 buffer 接口读取 `inode_disk_t`。
- `inode_create()` 先在 inode bitmap 申请编号，再初始化内存槽位和磁盘 inode region；返回时持有引用但未加锁。
- 对 `size`、索引槽位或 `nlink` 的修改由持有 `slk` 的调用者在适当时机通过 `inode_rw(ip, true)` 写回；读取和查找操作只通过 `locate_existing_block()` 查已有映射，不能意外分配新块。
- `dentry_create()`、`dentry_delete()` 仅修改目录数据块和目录 inode 的 `size/index[0]`，不修改目标 inode 的 `nlink`；Lab9 的文件链接语义不提前引入。

## 5. 磁盘布局与 mkfs 的变化

### 5.1 磁盘布局

`mkfs.h` 与 `fs/type.h` 使用相同的磁盘分区顺序，Lab8 没有改变 Lab7 的总区域划分：

| 区域 | 起始块 | 结束块 | 块数量 | 作用 |
| --- | ---: | ---: | ---: | --- |
| superblock | 0 | 0 | 1 | 魔数 `0x12341234`、块大小和各区域边界 |
| inode bitmap | 1 | 2 | 2 | 65536 个 inode 的分配位 |
| inode region | 3 | 1026 | 1024 | 65536 个 64 字节 `inode_disk_t` |
| data bitmap | 1027 | 1066 | 40 | 1310720 个数据/索引块的分配位 |
| data region | 1067 | 1311786 | 1310720 | 数据块和索引块共用的数据区 |
| 合计 | 0 | 1311786 | 1311787 | `total_blocks * 4096 = 5,373,079,552` 字节 |

- 数据 bitmap 同时管理普通数据块和各级索引块；索引块并不是 inode region，而是从 data region 申请的普通 block。
- `inode_disk.index` 共 13 项：`index[0..9]` 为直接项，`index[10..11]` 为一级间接索引块指针，`index[12]` 为二级间接顶部索引块指针。
- `dentry_t` 为 `name[60] + uint32 inode_num = 64` 字节，因此 `DENTRY_PER_BLOCK = 4096 / 64 = 64`，单个目录只使用一个数据块 `index[0]`。

### 5.2 教师 mkfs 的根目录初始化

教师新版 `mkfs.c` 增加了主机侧辅助函数 `block_rw()`、`inode_init(inode_disk_t *, ...)`、`inode_append()`、`block_alloc()`、`inode_alloc()`，在镜像创建阶段预置了根目录：

1. `inode_alloc()` 分配 inode 0 作为根 inode（`ROOT_INODE_NUM = 0`），初始化类型为 `INODE_TYPE_DIR`，初始 `nlink = 1`、`size = 0`，索引清零；
2. 向根目录写入 `.`、`..` 两个目录项，均指向 inode 0；根目录块申请为数据块 1067；
3. 分配 inode 1、2，分别建立 `ABCD.txt`、`abcd.txt` 两个数据文件，根目录目录项位于偏移 128 和 192；根目录最终 `size = 4 * 64 = 256`；
4. 文件 1 写入 200 次 26 字节大写字母（`5200` 字节，占用数据块 1068、1069），文件 2 写入 500 次小写字母（`13000` 字节，占用 1070～1073），因此初始已用数据块为 1067～1073 共 7 块；
5. 将超级块和三个 `inode_disk_t` 以 `xint`/`xshort` 转换后写回磁盘，`block_rw()` 中保留本组从 Lab7 带来的 `off_t offset = (off_t)block_num * BLOCK_SIZE;` 和 `lseek` 返回值检查，读写分支分别使用 `read`/`write`。

教师 `mkfs.c` 的 `inode_append()` 只简化支持直接映射，用于生成初始小文件；内核中的 `inode.c` 才完整实现直接、一级和二级索引的运行时扩展。`fs_init()` 读取超级块后打印的布局与表中一致。

## 6. inode 缓存、生命周期及锁管理

### 6.1 缓存结构与初始化

`src/kernel/fs/inode.c` 使用静态 `inode_cache[N_INODE]`、全局自旋锁 `lk_inode_cache` 和忙标记数组 `inode_busy[N_INODE]`：

- `inode_init()` 初始化 `lk_inode_cache`，遍历 64 个槽位设置 `inode_num = INVALID_INODE_NUM`、`valid_info = false`、`ref = 0`、`disk_info` 清零、初始化每个槽位的睡眠锁 `slk`，并清除 `inode_busy`；
- 活动对象是 `ref > 0 && inode_num == 目标编号` 的槽位；空闲槽位可被复用时先设置新的 `inode_num`、`ref = 1`、`valid_info = false`，避免旧缓存内容被当成新 inode 的有效信息；
- `inode_cache_index()` 在 `inode_dup()`、`inode_put()` 等路径校验指针确实属于 `inode_cache` 槽位，避免非法指针操作内部数组。

### 6.2 `inode_rw()` 与有效位 `valid_info`

`inode_rw(ip, write)` 要求调用者已经持有 `ip->slk`，它通过 buffer cache 访问 inode region 的对应块：写模式把 `ip->disk_info` 复制到 `buf->data + byte_offset` 后调用 `buffer_write()`；读模式从 buffer 复制到 `ip->disk_info`。所有成功路径都在最后 `buffer_put()` 释放 buffer。

`valid_info` 是内存缓存中的延迟加载标记：

- `inode_get()` 缓存命中只增加 `ref`，不立即读盘；缓存 miss 时新建槽位并置 `valid_info = false`；
- 第一次 `inode_lock(ip)` 获取 `slk` 后发现 `!valid_info`，调用 `inode_rw(ip, false)` 经底层 buffer 接口读取 inode region，并置 `valid_info = true`；
- `inode_create()` 已在持有 `slk` 时填充并写回新 inode，因此在写盘后置 `valid_info = true`；
- 最后一个引用由 `inode_put()` 释放后，会将 `valid_info` 置为 `false`。这表示内存槽位不再保留可被其他引用直接使用的缓存副本；后续 `inode_get()` 需要重新通过 `inode_lock()`/`inode_rw(ip, false)` 加载元数据（底层 buffer 仍可能命中缓存）。由此，缓存的“有效”状态不会在槽位复用后残留。

### 6.3 引用计数与 nlink 的区别

| 概念 | 所在位置与保护 | 变化时机 | 与删除的关系 |
| --- | --- | --- | --- |
| `ref` | `inode_t.ref`，由 `lk_inode_cache` 保护 | `inode_get()`、`inode_create()`、`inode_dup()` 增加；`inode_put()` 减少 | 反映当前内核中使用该内存 inode 的引用数，不写入磁盘 |
| `nlink` | `inode_disk_t.nlink`，由 `slk` 保护并持久化 | `mkfs`/`inode_create()` 初始化为 1；本组 Lab8 测试通过置 0 模拟无链接；dentry 操作本身不在 Lab8 修改它 | 反映磁盘目录链接数；只有 `ref` 已降到 0 且 `valid_info && nlink == 0` 时才真正删除磁盘资源 |

`inode_put()` 的关键顺序是：获取 `lk_inode_cache`，断言 `ref > 0` 并递减；若非最后引用则直接返回；若为最后引用，则先标记 `inode_busy`，释放自旋锁，再获取 `slk`，在 `slk` 下检查 `valid_info && disk_info.nlink == 0`，必要时调用 `inode_delete()`，随后使 `valid_info = false`，最后清除忙标记并释放 `slk`。官方测试 1 中 `ip_2` 在 `inode_dup()` 后 `ref = 2`：第一次 `put` 只把 `ref` 降为 1，inode bitmap 仍保留；第二次 `put` 才触发删除并清除位图位。

### 6.4 inode_busy 与并发等待

`inode_busy[]` 是防止缓存槽位在“正在创建初始化”或“正在删除”期间被其他上下文错误复用或匹配的过渡状态：

- `inode_create()` 选中空闲槽位后设置 `inode_busy[idx] = true`，在 `slk` 下初始化并写回磁盘；初始化完成、`valid_info = true` 后，先获取 `lk_inode_cache` 清除 `inode_busy[idx]`，再释放 `slk`；
- `inode_put()` 的最后引用把 `inode_busy[idx] = true`，在 `slk` 下完成删除/失效后再清除忙标记并释放 `slk`；
- `inode_get()` / `inode_create()` 发现同编号槽位处于 busy 时，不直接把它当作有效对象；需要等待时先释放 `lk_inode_cache`，对该槽位的 `slk` 执行 `sleeplock_acquire()`/`sleeplock_release()`，然后重新扫描缓存，不能持有自旋锁睡眠；
- `inode_create()` 对 `inode_busy && ref == 0` 的同编号槽位视为正在删除并等待；对 `inode_busy && ref > 0` 或非 busy 且 `ref > 0` 的同编号槽位，仍保留真正的重复缓存检查并 `panic("inode_create: duplicate inode in cache")`。

### 6.5 锁职责与锁顺序

| 锁 | 类型 | 保护对象 | 约束 |
| --- | --- | --- | --- |
| `lk_inode_cache` | 全局自旋锁 | `inode_cache` 槽位扫描、`ref`、`inode_busy[]` | 临界区只做内存操作，不能在持有期间调用 `sleeplock_acquire`、`buffer_get` 或磁盘 I/O |
| `ip->slk` | 每个 inode 的睡眠锁 | `disk_info`、`valid_info`、`inode_num` 及 inode 相关磁盘/索引操作 | 通过 `inode_lock()`/`inode_unlock()` 管理；`inode_rw()`、`inode_read_data()`、`inode_write_data()`、`inode_delete()` 均要求调用者已持有 |

实际实现遵循锁顺序 `slk -> lk_inode_cache`（例如 `inode_print()` 以及 `inode_put()`/`inode_create()` 在持有 `slk` 时清除 busy 标记）；不存在持有 `lk_inode_cache` 后等待 `slk` 的路径。`inode_get()` 和 `inode_create()` 的等待路径都先释放 `lk_inode_cache`，再调用睡眠锁，避免持自旋锁阻塞。`inode_delete()` 调用 `free_data_blocks()` 和 `bitmap_try_free_*` 时也位于 `slk` 保护下，buffer 内部睡眠锁在其下层获取和释放。

### 6.6 生命周期流程

```mermaid
flowchart TD
    F["空闲缓存槽 ref=0"] -->|"inode_get miss: ref=1 valid=0"| U["持引用未加锁"]
    U -->|"inode_lock: 首次 inode_rw false"| L["持 slk 且 valid=1"]
    L -->|"inode_rw true 写回"| L
    L -->|"inode_unlock"| U
    U -->|"inode_dup ref++"| U
    U -->|"inode_put ref 仍大于0"| U
    U -->|"inode_put 最后引用: busy=1"| D["获取 slk 检查 nlink"]
    D -->|"valid 且 nlink==0: inode_delete"| R["释放 data/index block 与 inode 位"]
    D -->|"nlink != 0"| I["valid=0 busy=0 释放 slk"]
    R --> I
    I --> F
```

## 7. 多级索引与文件数据读写

### 7.1 宏定义与逻辑块范围

`src/kernel/fs/type.h` 中给出的宏为：

```c
#define INODE_INDEX_1        (10)
#define INODE_INDEX_2        (10+2)
#define INODE_INDEX_3        (10+2+1)
#define INODE_BLOCK_INDEX_1  (10)
#define INODE_BLOCK_INDEX_2  (10+2048)
#define INODE_BLOCK_INDEX_3  (10+2048+1024*1024)
#define INODE_MAX_SIZE       (0xFFFFFFFF)
```

每个 `uint32` 索引项为 4 字节，因此一个 4096 字节索引块可容纳 `BLOCK_SIZE / sizeof(uint32) = 1024` 个块号。逻辑块从 0 编号，各层范围如下：

| 索引类型 | inode `index` 槽位 | 逻辑块范围 | 数据块数量 | 查找时读取索引块数 | 覆盖空间 |
| --- | --- | ---: | ---: | ---: | ---: |
| 直接索引 | `index[0..9]` | `0..9` | 10 | 0 | 40 KB |
| 一级间接索引 | `index[10..11]`，每项指向一个索引块 | `10..2057` | `2 * 1024 = 2048` | 1 | 8 MB |
| 二级间接索引 | `index[12]` 指向顶部索引块，顶部项指向子索引块 | `2058..1050633` | `1024 * 1024 = 1048576` | 2 | 4 GB |

最大逻辑块号应小于 `INODE_BLOCK_INDEX_3 = 1,050,634`；`INODE_MAX_SIZE = 0xFFFFFFFF` 以字节为单位限制文件长度不超过 4 GiB − 1，实际使用的最大逻辑块仍在二级索引容量范围内。`inode_write_data()` 通过 `offset <= old_size` 禁止空洞写入，并通过 `len <= INODE_MAX_SIZE - offset` 避免 `offset + len` 的无符号整数溢出。

### 7.2 层内商余定位

`inode.c` 定义了：

```c
#define INODE_INDEX_ENTRIES (BLOCK_SIZE / sizeof(uint32))  /* 1024 */
```

对于逻辑块号 `lbn`：

下面的定位片段是**原理性伪代码**，用于说明商余计算；其中 `buf_of()` 不是源码函数，仅代表通过 `buffer_get(block_num)` 获取的 buffer 指针。实际 `inode.c` 的实现会检查 `buffer_get()` 的返回值，访问 `buf->data` 后调用 `buffer_put(buf)` 归还 buffer（具体见 `locate_existing_block()` 和 `locate_or_add_block()`）。

- **直接区**（`lbn < INODE_INDEX_1`）：直接返回 `inode_index[lbn]`；
- **一级间接区**（`lbn < INODE_BLOCK_INDEX_2`）：

  ```c
  /* 原理性伪代码：buf_of(x) 表示 buffer_get(x) 返回的 buffer */
  rel   = lbn - INODE_INDEX_1;             /* 0..2047 */
  slot  = INODE_INDEX_1 + rel / 1024;      /* index[10] 或 index[11] */
  inner = rel % 1024;                      /* 索引块内 0..1023 */
  idx_block = inode_index[slot];
  data_block = ((uint32 *)buf_of(idx_block)->data)[inner]; /* 实际需 buffer_put */
  ```

- **二级间接区**（`lbn < INODE_BLOCK_INDEX_3`）：

  ```c
  /* 原理性伪代码：每层 buffer 使用后均需 buffer_put */
  rel   = lbn - INODE_BLOCK_INDEX_2;       /* 0..1048575 */
  outer = rel / 1024;                      /* 顶部索引块内的子索引块槽位 */
  inner = rel % 1024;                      /* 子索引块内的数据槽位 */
  top_block   = inode_index[INODE_INDEX_2];
  child_block = ((uint32 *)buf_of(top_block)->data)[outer];
  data_block  = ((uint32 *)buf_of(child_block)->data)[inner];
  ```

例如官方测试 2 的大文件在写入 42,710 个数据块后，内存打印的实际索引槽位为 `[1074..1083] [1084 2109] [3134]`：直接区 10 个数据块为 1074～1083；两个一级索引块分别为 1084 和 2109；二级顶部索引块为 3134，其子索引块为 3135。

### 7.3 查找已有块与按需扩展

- `locate_existing_block()` 是只读查找：遇到未分配的索引槽位或块项返回 0，不申请任何资源；`inode_read_data()` 必须严格使用它，保证读取不会意外分配新块。
- `locate_or_add_block()` 负责“已有映射返回，缺失时只在文件末尾扩展”的路径：
  - 直接区已有项直接返回；缺失时申请一个清零的数据块，写入 `inode_index[lbn]`；
  - 一级区若 `inode_index[slot]` 为空，先申请并清零一级索引块（`write_back = true` 立即写回），再申请并清零数据块，调用 `inode_set_index_entry()` 写入索引块并写回，最后才把索引块号挂入 `inode_index[slot]`；
  - 二级区按需申请顶部索引块、子索引块和数据块，先写子索引块项，再写顶部索引块项，最后设置 `inode_index[12]`；若顶部或子索引块已存在，只补齐缺失的下一层。
  - 任一步失败，使用 `inode_free_new_block()` 释放尚未挂入 inode 索引树的新块，并保证所有已取得的 buffer 都被 `buffer_put()` 归还；`inode_set_index_entry()` 内部临时获取索引块 buffer 后写回，避免重复获取同一 buffer。
  - 分配顺序与磁盘数据区的实际布局对应：索引块在数据块之前申请，因而测试 2 的 `index[10] = 1084`、`index[11] = 2109`、`index[12] = 3134` 与大文件的 bitmap 分配结果一致。

```mermaid
flowchart TD
    START["locate_or_add_block(inode_index, logical_block_num)"]
    RANGE{"logical_block_num >= INODE_BLOCK_INDEX_3?"}
    START --> RANGE
    RANGE -->|"是"| FAIL["返回 (uint32)-1"]
    RANGE -->|"否"| REGION{"按逻辑块号选择索引区域"}

    REGION -->|"直接区 0..9"| DEXIST{"inode_index[lbn] 已存在?"}
    DEXIST -->|"是"| RETURN["返回已有数据块号"]
    DEXIST -->|"否"| DALLOC["申请并清零新数据块"]
    DALLOC -->|"失败"| FAIL
    DALLOC -->|"成功"| DSET["inode_index[lbn] = 新数据块号"]
    DSET --> RETURN

    REGION -->|"一级间接区 10..2057"| L1CALC["rel = lbn - 10; slot = 10 + rel / 1024; inner = rel % 1024"]
    L1CALC --> L1IDX{"inode_index[slot] 已存在?"}
    L1IDX -->|"否"| L1NEWI["申请并清零一级索引块（write_back=true）"]
    L1NEWI -->|"失败"| FAIL
    L1NEWI -->|"成功"| L1NEWD["申请并清零数据块（write_back=false）"]
    L1NEWD -->|"失败"| L1ROLLI["释放新索引块"]
    L1ROLLI --> FAIL
    L1NEWD -->|"成功"| L1SETNEW["inode_set_index_entry 写回新索引块的第 inner 项"]
    L1SETNEW -->|"失败"| L1ROLLID["释放新数据块和新索引块"]
    L1ROLLID --> FAIL
    L1SETNEW -->|"成功"| L1LINK["inode_index[slot] = 新索引块号"]
    L1LINK --> RETURN

    L1IDX -->|"是"| L1GET["buffer_get 读取索引块第 inner 项"]
    L1GET -->|"读取失败"| FAIL
    L1GET -->|"非零"| RETURN
    L1GET -->|"零"| L1ADDD["申请并清零数据块（write_back=false）"]
    L1ADDD -->|"失败"| FAIL
    L1ADDD -->|"成功"| L1SET["inode_set_index_entry 写回索引块第 inner 项"]
    L1SET -->|"失败"| L1ROLLD["释放新数据块"]
    L1ROLLD --> FAIL
    L1SET -->|"成功"| RETURN

    REGION -->|"二级间接区 2058 起"| L2CALC["rel = lbn - 2058; outer = rel / 1024; inner = rel % 1024"]
    L2CALC --> L2TOP{"inode_index[12] 顶部索引块已存在?"}
    L2TOP -->|"否"| L2NEWT["申请并清零顶部索引块（write_back=true）"]
    L2NEWT -->|"失败"| FAIL
    L2NEWT -->|"成功"| L2NEWC["申请并清零子索引块（write_back=true）"]
    L2NEWC -->|"失败"| L2ROLLT["释放新顶部索引块"]
    L2ROLLT --> FAIL
    L2NEWC -->|"成功"| L2NEWD["申请并清零数据块（write_back=false）"]
    L2NEWD -->|"失败"| L2ROLLTC["释放新顶部索引块和新子索引块"]
    L2ROLLTC --> FAIL
    L2NEWD -->|"成功"| L2SETC["写回子索引块第 inner 项"]
    L2SETC -->|"失败"| L2ROLLTCD["释放新数据块、新子索引块和新顶部索引块"]
    L2ROLLTCD --> FAIL
    L2SETC -->|"成功"| L2SETT["写回顶部索引块第 outer 项"]
    L2SETT -->|"失败"| L2ROLLTCD
    L2SETT -->|"成功"| L2LINK["inode_index[12] = 新顶部索引块号"]
    L2LINK --> RETURN

    L2TOP -->|"是"| L2READT["buffer_get 读取顶部索引块第 outer 项"]
    L2READT -->|"读取失败"| FAIL
    L2READT -->|"子索引块存在"| L2READC["buffer_get 读取子索引块第 inner 项"]
    L2READC -->|"读取失败"| FAIL
    L2READC -->|"非零"| RETURN
    L2READC -->|"零"| L2ADDD["申请并清零数据块（write_back=false）"]
    L2ADDD -->|"失败"| FAIL
    L2ADDD -->|"成功"| L2SET["写回子索引块第 inner 项"]
    L2SET -->|"失败"| L2ROLLD["释放新数据块"]
    L2ROLLD --> FAIL
    L2SET -->|"成功"| RETURN

    L2READT -->|"子索引块不存在"| L2NEWC2["申请并清零子索引块（write_back=true）"]
    L2NEWC2 -->|"失败"| FAIL
    L2NEWC2 -->|"成功"| L2NEWD2["申请并清零数据块（write_back=false）"]
    L2NEWD2 -->|"失败"| L2ROLLC["释放新子索引块"]
    L2ROLLC --> FAIL
    L2NEWD2 -->|"成功"| L2SETC2["写回子索引块第 inner 项"]
    L2SETC2 -->|"失败"| L2ROLLCD["释放新数据块和新子索引块"]
    L2ROLLCD --> FAIL
    L2SETC2 -->|"成功"| L2SETT2["写回顶部索引块第 outer 项"]
    L2SETT2 -->|"失败"| L2ROLLCD
    L2SETT2 -->|"成功"| RETURN
```

### 7.4 递归释放索引块与数据块

删除 inode 时不能只释放数据块，因为一级/二级索引块本身也是占用 data bitmap 的磁盘资源。`free_data_blocks()` 保留教师给出的递归骨架，`__free_data_blocks(block_num, level)` 实际完成如下后序释放：

1. `block_num == 0` 表示遇到文件末尾的空槽，返回 `true`；
2. `level == 0`：这是一个数据块，调用 `bitmap_try_free_block(block_num)` 释放，返回 `false`；
3. `level == 1` 或 `2`：这是索引块，先获取其 buffer，遍历 1024 个 `uint32` 项，递归调用 `__free_data_blocks(entry, level - 1)`；遇到空项后停止该层扫描，先 `buffer_put()` 归还索引块 buffer，再调用 `bitmap_try_free_block(block_num)` 释放索引块本身，并返回是否遇到文件末尾。

`free_data_blocks()` 先扫描直接项，再扫描一级项，最后扫描二级项；遇到空项提前返回，若遍历完所有索引仍没有遇到空项则 `panic("free_data_blocks: impossible!")`。`inode_delete()` 在 `slk` 保护下调用 `free_data_blocks()`，随后 `bitmap_try_free_inode(ip->inode_num)` 释放 inode 位，最后置 `valid_info = false`。这种后序递归保证子数据块和低层索引块先于父索引块释放，且所有索引块都通过 data bitmap 归还。

### 7.5 `inode_read_data()`：EOF、分块与复制方向

`inode_read_data(ip, offset, len, dst, is_user_dst)` 要求调用者持有 `slk`。读取逻辑如下：

1. 如果 `len == 0` 返回 0；如果 `offset >= ip->disk_info.size` 返回 0；
2. 将请求长度截断为 `min(len, size - offset)`，绝不越过 EOF，也不伪造返回长度；
3. 使用 `done` 记录已完成字节数，每次计算：

   ```c
   pos         = offset + done;
   logical     = pos / BLOCK_SIZE;
   block_off   = pos % BLOCK_SIZE;
   chunk       = min(BLOCK_SIZE - block_off, len - done);
   ```

4. 只调用 `locate_existing_block()` 查已有映射；若映射缺失则断言，不会通过调用 `locate_or_add_block()` 分配新块；
5. 获取目标数据块 buffer 后：
   - `is_user_dst == true`：从当前进程 `myproc()->pgtbl` 取得用户页表，调用 `uvm_copyout(pgtbl, dst + done, buf->data + block_off, chunk)`，将内核 buffer 内容复制到用户空间；
   - `is_user_dst == false`：使用 `memmove()` 从内核 buffer 复制到内核目标；
6. 每次处理完一个块立即 `buffer_put()`，继续下一块，最终返回实际读取的 `done` 字节数。

### 7.6 `inode_write_data()`：禁止空洞、清零新块与写回

`inode_write_data(ip, offset, len, src, is_user_src)` 同样要求 `slk` 已持有：

1. 先检查 `len == 0`、`offset > old_size` 和 `len > INODE_MAX_SIZE - offset`；其中 `offset > old_size` 禁止跳块写入造成文件空洞，`len > INODE_MAX_SIZE - offset` 防止 `offset + len` 加法溢出并限制文件大小；不合法时返回 0；
2. 对用户源缓冲区，取当前进程 `pgtbl`；循环仍按 `min(BLOCK_SIZE - block_off, len - done)` 分块；
3. 每块通过 `locate_or_add_block()` 定位或扩展；返回 `(uint32)-1` 时中断循环并返回已经完成的前缀字节数，已完成部分的 `size` 和索引会在循环后写回；
4. 取得数据块 buffer 后，若该逻辑块位于旧文件末尾之后（`pos - block_off >= old_size`），先 `memset(buf->data, 0, BLOCK_SIZE)` 清零整个新块，避免复用缓冲区中的旧磁盘内容；随后：
   - `is_user_src == true`：调用 `uvm_copyin(pgtbl, buf->data + block_off, src + done, chunk)`，将用户数据复制到内核 buffer；
   - `is_user_src == false`：使用 `memmove()` 从内核源复制到 buffer；
5. 写入完成后调用 `buffer_write()` 写回磁盘并 `buffer_put()`；`done` 累加实际处理字节；
6. 循环结束后，如果 `done > 0` 且 `offset + done > old_size`，更新 `ip->disk_info.size = offset + done`，并调用 `inode_rw(ip, true)` 写回 inode 元数据。覆盖写不会缩小已有 `size`。

数据复制方向归纳如下：

| 操作 | 参数 | 调用接口 | 方向 |
| --- | --- | --- | --- |
| 读入内核/用户目标 | `is_user_dst = true` | `uvm_copyout(pgtbl, 用户地址, buf->data + off, chunk)` | 内核 buffer → 用户空间 |
| 读到内核目标 | `is_user_dst = false` | `memmove(用户传入内核目标, buf->data + off, chunk)` | 内核 buffer → 内核空间 |
| 从用户源写入 | `is_user_src = true` | `uvm_copyin(pgtbl, buf->data + off, 用户地址, chunk)` | 用户空间 → 内核 buffer |
| 从内核源写入 | `is_user_src = false` | `memmove(buf->data + off, 内核源, chunk)` | 内核空间 → 内核 buffer |

## 8. 目录项管理

### 8.1 目录结构与空槽判定

`dentry_t` 为 64 字节，其中 `name[MAXLEN_FILENAME]` 最多存放 59 字节文件名加结尾 `\0`，`inode_num` 为目标 inode 编号。目录 inode 只使用一个数据块 `index[0]`，`size` 表示目录有效占用范围的末尾偏移，最大为 `BLOCK_SIZE = 4096`，允许中间空槽存在。`DENTRY_PER_BLOCK = 64`，因此单目录最多 64 个目录项。

`dentry_t` 的 `name[0] == 0` 表示空槽，不能使用 `inode_num == 0` 判断，因为根目录 inode 的编号就是 `ROOT_INODE = 0`。预置根目录中的 `.`、`..` 都合法地指向 inode 0，官方测试 3 也专门查找 `.` 并验证其返回 0。

### 8.2 `dentry_search()`

`dentry_search(ip, name)` 要求 `ip` 为目录且调用者持有 `ip->slk`：

- `name == NULL`、空名称、目录块未分配（`index[0] == 0`）或 `size == 0` 时返回 `INVALID_INODE_NUM`；
- 获取 `index[0]` 的 buffer，按 `DENTRY_PER_BLOCK` 遍历槽位；跳过 `name[0] == '\0'` 的空槽；
- 使用 `strncmp(entries[i].name, name, MAXLEN_FILENAME) == 0` 进行区分大小写的完整名称匹配，成功返回目录项中保存的 `inode_num`，否则返回 `INVALID_INODE_NUM`；
- 所有已获取的 buffer 在返回前 `buffer_put()`。

### 8.3 `dentry_create()`

`dentry_create(ip, inode_num, name)` 在调用者持有目录 `slk` 的前提下工作，主要过程和边界如下：

1. 断言目录类型；检查 `inode_num >= sb.total_inodes`，非法时直接返回 `(uint32)-1`，此时不分配数据块也不修改目录；
2. 拒绝 `name == NULL`、空名称、长度 `>= MAXLEN_FILENAME`（60）及包含 `/` 的名称；
3. 空目录（`index[0] == 0`）：通过 `bitmap_alloc_block()` 申请目录数据块，`buffer_get()` 后清零整块，将新目录项写入槽位 0（偏移 0），`buffer_write()` 后归还 buffer；随后设置 `ip->disk_info.index[0] = block_num`、`size = sizeof(dentry_t)` 并 `inode_rw(ip, true)` 写回 inode；`buffer_get` 失败时回滚释放新块并返回 `(uint32)-1`；
4. 已有目录块：获取 `index[0]` 的 buffer，扫描全部 64 个槽位：记录第一个 `name[0] == 0` 的空槽，同时检查非空槽中是否存在同名项；发现重名返回 `(uint32)-1`，没有空槽也返回 `(uint32)-1`；
5. 复用选中的空槽：用 `memset` 清空整个槽位，复制名称和结尾 `\0`，写入 `inode_num`，`buffer_write()` 后 `buffer_put()`；返回字节偏移 `free_idx * sizeof(dentry_t)`；
6. `size` 仅在 `offset + sizeof(dentry_t) > 当前 size` 时增加并 `inode_rw(ip, true)` 写回；复用内部空槽不无条件增大 `size`。

### 8.4 `dentry_delete()`

`dentry_delete(ip, name)` 同样要求目录 `slk`：

- 对空名称、未分配目录块或 `size == 0` 返回 `INVALID_INODE_NUM`；
- 遍历目录块找到完整名称匹配项，保存原 `inode_num`，用 `memset` 清空整个槽位；
- 反向扫描所有槽位找到最后一个非空项，计算 `new_size = (last_valid_index + 1) * sizeof(dentry_t)`，没有有效项则为 0；中间空槽保留，只有尾部连续空槽对应的 `size` 被收缩；
- `buffer_write()` 写回目录块并归还 buffer；若 `new_size != old_size`，更新 `ip->disk_info.size` 并 `inode_rw(ip, true)`；
- 匹配失败返回 `INVALID_INODE_NUM`；成功时即使原 `inode_num == 0` 也原样返回 0。

目录操作的状态变化可以归纳为：

| 场景 | 目录数据块修改 | `size` 变化 | inode 写回 |
| --- | --- | --- | --- |
| 空目录首次创建目录项 | 分配并清零 block，写入槽位 0 | 0 → 64 | 是 |
| 复用内部空槽 | 清空槽位并写入名称/inode | 不变 | 否 |
| 末尾追加目录项 | 写新槽位 | `offset + 64` | 是 |
| 删除中间目录项 | 清空槽位，保留其他槽位 | 不变 | 否 |
| 删除末尾/连续尾部空槽 | 清空槽位 | 收缩到最后一个有效槽末尾 | 是 |

## 9. 绝对路径解析

### 9.1 解析入口和分量提取

`__path_to_inode(path, name, find_parent_inode)` 被 `path_to_inode()` 和 `path_to_parent_inode()` 共用：

- 只接受绝对路径：`path`、`name` 非空且 `path[0] == '/'`，否则返回 `NULL`；不引入相对路径或当前工作目录；
- 从 `inode_get(ROOT_INODE)` 取得根 inode 引用；使用教师 `get_element(path, name)` 提取下一个分量并跳过连续的 `/`；
- 在调用 `get_element` 之前，先跳过前导 `/` 扫描原始分量的真实长度；如果长度 `>= MAXLEN_FILENAME`（60），立即 `inode_put(cur)` 并返回 `NULL`，防止 `get_element` 的截断逻辑把超长名称错误匹配为已有 59 字节同前缀文件；
- 根路径（`rest == NULL`）：普通查找返回根 inode 引用且未加锁；父目录查找释放根引用并返回 `NULL`。

### 9.2 普通逐层查找与父目录查找

```mermaid
flowchart TD
    A["__path_to_inode"] --> B{"path/name 有效且以 / 开头?"}
    B -->|"否"| N["返回 NULL"]
    B -->|"是"| C["inode_get ROOT_INODE"]
    C --> D["每轮跳过 / 并检查原始分量长度 < 60"]
    D -->|"长度>=60"| P["inode_put cur, 返回 NULL"]
    D --> E["get_element 得到 name 和 rest"]
    E --> F{"rest == NULL?"}
    F -->|"是"| G{"find_parent_inode?"}
    G -->|"是"| Q["inode_put cur, 返回 NULL"]
    G -->|"否"| R["返回根/当前 inode"]
    F -->|"否"| H{"find_parent 且 *rest == 0?"}
    H -->|"是"| I["inode_lock cur 检查目录类型"]
    I -->|"不是目录"| P
    I -->|"是目录"| S["unlock 并返回 cur, name 为末级名"]
    H -->|"否"| J["inode_lock cur, 检查目录类型"]
    J -->|"不是目录"| P
    J --> K["dentry_search 得到 next_inode_num"]
    K -->|"INVALID 或 >= total_inodes"| U["unlock/put cur, 返回 NULL"]
    K --> L["inode_get next"]
    L --> M["unlock/put cur; cur=next; path=rest"]
    M --> D
```

- **普通查找**：每轮只锁定当前目录 inode；确认 `INODE_TYPE_DIR` 后调用 `dentry_search`。返回值先检查 `== INVALID_INODE_NUM || >= sb.total_inodes`（`ROOT_INODE=0` 仍合法），失败时解锁并释放当前节点；成功时先 `inode_get(next_inode_num)` 取得下一引用，再 `inode_unlock(cur)` 和 `inode_put(cur)`，避免同时持有多层目录的睡眠锁。
- **父目录查找**：`get_element` 返回的 `rest` 指向末尾空字符时，当前分量就是最后一级，当前 `cur` 即父目录；只需锁定 `cur` 确认它是目录，解锁后返回 `cur`，不查找末级项，也不要求末级文件存在。`path_to_parent_inode("/A/B/file")` 返回 B 的 inode，`name` 中保存 `"file"`。
- **失败清理**：路径分量过长、目录项不存在、目标编号越界、中间节点或父节点不是目录等所有失败路径，均在返回前执行 `inode_unlock(cur)`（若持锁）和 `inode_put(cur)`，不断循环地释放之前已经转移掉的引用。成功返回的 inode 始终持有一个引用但未持有 `slk`，调用者按协议加锁并用完后 `inode_put()`。

## 10. 文件系统初始化及与前序实验衔接

### 10.1 `fs_init()` 的调用上下文和顺序

Lab7 已将 `fs_init()` 放在 `proc_return()` 中：CPU0 创建首进程后，`proc_return()` 先释放调度器持有的 `p->lk`，仅在 `p->pid == 1`（`proczero`）时调用一次 `fs_init()`，再进入 `trap_user_return()`。`fs_init()` 会通过 `buffer_get(0)` 读取磁盘超级块，可能在 VirtIO I/O 中睡眠，因此不能放在 `main()` 早期尚未建立进程上下文的阶段；判断 PID 也避免了 `fork` 产生的子进程重复初始化文件系统。

当前 `src/kernel/fs/fs.c` 的顺序为：

1. `buffer_init()` 初始化 buffer cache；
2. `buffer_get(FS_SB_BLOCK)` 获取 block 0，校验非空后用 `memmove` 复制到全局 `sb` 并 `buffer_put()`；
3. 检查 `sb.magic_num == FS_MAGIC`，调用 `sb_print()` 输出布局信息；
4. 调用 `inode_init()` 初始化 inode 缓存、`lk_inode_cache`、每个槽位的 `slk` 和 `inode_busy[]`。

`inode_init()` 必须在任何 inode 操作或官方测试之前完成，因此放在 `fs_init()` 末尾、测试插入点之前；正式 `src/kernel/fs/fs.c` 只保留初始化逻辑，不保留官方测试。

### 10.2 与 Lab7 已有功能的衔接

- `inode_rw()`、`inode_read_data()`、`inode_write_data()`、目录块读写都复用 Lab7 的 `buffer_get()`/`buffer_write()`/`buffer_put()` 和默认 16384 个 buffer 的 LRU 缓存；没有另建磁盘访问路径。
- inode、数据块和索引块的分配/释放都通过 Lab7 的 `bitmap_alloc_*`、`bitmap_try_free_*`、`bitmap_try_print` 接口完成；旧 void 包装和错误传播保留。
- `fs_init()` 的 superblock 读取、`sb_print()`、`FS_MAGIC` 检查和 `proc_return()` 接线沿用 Lab7；Lab8 只增加 `inode_init()` 调用。
- 教师 `mkfs.c` 重写后的 `block_rw()` 仍保留本组 Lab7 的 `off_t` 偏移计算和 `lseek` 校验，确保 4 GiB 以上偏移及最后一个合法块访问正常。
- 用户态数据传递继续使用 Lab5/Lab7 的 `uvm_copyin()`/`uvm_copyout()`；Lab7 的 `uvm_copy_pte()` 扩栈和 `vm_getpte(NULL)` 内核页表回退逻辑未被改动。

## 11. 实验问题与解决过程

以下三项修复对应提交 `0e35948` 到 `4097cec` 的实际差异；除这三项外，Lab8 官方测试和自主测试未发现需要继续修改的功能实现。

### 11.1 inode 并发删除与创建时的编号复用竞争

- **问题现象**：删除进程在 `inode_put()` 的最后引用路径释放 inode bitmap 位后，`inode_busy[idx]` 仍为 true；若此时另一个进程恰好调用 `inode_create()` 并通过 `bitmap_alloc_inode()` 获得同一个 inode 编号，`inode_create()` 扫描到旧槽位 `inode_num` 相同且 `inode_busy` 为 true，就把它误判为重复缓存并触发 `panic("inode_create: duplicate inode in cache")`。
- **根本原因**：`inode_create()` 用一个 `duplicate` 标记混同了“同编号槽位正在删除（`busy==true && ref==0`）”和“同编号存在活跃缓存对象”两种情况；同时 `inode_put()`/`inode_create()` 原先在释放 `slk` 之后才清除 `inode_busy`，等待者可能被唤醒后仍看到旧忙标记。
- **修复方案**（`src/kernel/fs/inode.c`）：
  - `inode_create()` 增加 `deleting_ip`：当同编号槽位 `inode_busy && ref == 0` 时记录该槽位并等待；当 `inode_busy && ref > 0` 或非 busy 且 `ref > 0` 时仍设置 `duplicate = true` 并保留 panic；
  - 等待时先释放 `lk_inode_cache`，再通过 `sleeplock_acquire(&deleting_ip->slk)`/`sleeplock_release(&deleting_ip->slk)` 等待删除完成，随后 `continue` 重新扫描；`bitmap_alloc_inode()` 始终在循环外只调用一次，等待期间保留已申请的 inode 编号；
  - 在 `inode_create()` 初始化完成和 `inode_put()` 删除完成时，均持有 `slk` 先清除 `inode_busy[idx]`，再调用 `sleeplock_release()`，确保等待者醒来时不会看到旧的 busy 状态；
  - 等待不持有 `lk_inode_cache`，锁顺序保持 `slk -> lk_inode_cache`，没有持自旋锁执行阻塞操作或丢失唤醒。
- **验证依据**：使用临时目录 `/tmp/inode-race` 将实际 `inode.c`（修复前取 `HEAD` 版本、修复后取工作区版本）配合 fake 内核桩和 pthread 运行定向竞争测试：fake `bitmap_try_free_inode()` 在清除 inode 位后设置窗口标志并睡眠 200 ms，主线程收到标志后调用 `inode_create()`。修复前立即触发 `PANIC: inode_create: duplicate inode in cache`（退出码 2）；修复后输出 `race_test: PASS waited_ms=200 alloc_calls=2 inode_num=3`（退出码 0），证明等待删除完成、未重复申请编号并复用 inode 3。`inode.c` 以项目 `-Wall -Werror` 等参数编译通过。

### 11.2 超长路径分量被 `get_element` 截断后错误匹配

- **问题现象**：教师 `get_element()` 使用 `len = MIN(len, MAXLEN_FILENAME - 1)` 把路径分量截断到最多 59 字节，再以 NUL 结尾。如果已存在 59 字节名称，而路径给出 60 字节或更长的同前缀名称，直接复用 `get_element()` 会把它截断成相同名称，从而让 `path_to_inode()` 或 `path_to_parent_inode()` 错误命中已有文件。
- **根本原因**：截断逻辑原本用于保证提取出的局部 `name` 缓冲区不溢出，但 `__path_to_inode()` 在调用 `get_element()` 前没有检查原始输入分量长度，导致截断被当作合法的名称归一化，进而误匹配目录项。
- **修复方案**（`src/kernel/fs/dentry.c`）：在 `__path_to_inode()` 每轮调用 `get_element()` 前，跳过连续的 `/` 后扫描当前原始分量到下一个 `/` 或 `\0`，如果长度 `>= MAXLEN_FILENAME`（60），立即 `inode_put(cur)` 释放当前引用并返回 `NULL`，不调用 `get_element()`、不查询目录项。检查位于根路径判断、父目录末级判断和普通逐层查找之前，因此普通查找、父目录查找和最后一个分量都生效；教师 `get_element()` 本身保持不变。
- **验证依据**：在 `/tmp/huikernel-longname-test` 临时内核副本中构造 59 字节合法名称和 60 字节同前缀路径，实际串口输出 `path_to_inode 59: PASS`、`path_to_parent_inode 59: PASS`、`path_to_inode 60 rejected: PASS`、`path_to_parent_inode 60 rejected: PASS`，结束时 `root ref balance=1: PASS`，验证合法名称正常、超长普通/父目录查找均失败且无引用泄漏。

### 11.3 非法 inode 编号插入及路径查找异常

- **问题现象**：`dentry_create()` 原先只检查目录类型、名称和重名，没有验证传入的 `inode_num < sb.total_inodes`，可能把越界 inode 编号写入目录块；`__path_to_inode()` 在 `dentry_search()` 返回编号后直接调用 `inode_get()`，而 `inode_get()` 会断言 `inode_num < sb.total_inodes`，遇到损坏或越界的目录项时会导致断言触发而不是返回 `NULL`。
- **修复方案**（`src/kernel/fs/dentry.c`）：
  - 增加 `extern super_block_t sb;`；
  - `dentry_create()` 在分配目录数据块或修改目录之前检查 `inode_num >= sb.total_inodes`，非法返回 `(uint32)-1`；
  - `__path_to_inode()` 在 `dentry_search()` 返回后、`inode_get()` 前检查 `next_inode_num == INVALID_INODE_NUM || next_inode_num >= sb.total_inodes`，非法时执行 `inode_unlock(cur)`、`inode_put(cur)` 并返回 `NULL`；
  - `ROOT_INODE == 0` 仍满足 `0 < sb.total_inodes`，未引入 inode bitmap 扫描，未改变公共接口和正常目录项语义。
- **验证依据**：在 `/tmp/huikernel-inodenum-test` 临时 QEMU 副本中：非法 `inode_num` 插入根目录和空目录均返回 `(uint32)-1`，根目录数据块 hash、`size` 和 inode/data bitmap hash 均不变，空目录 `index[0]` 保持 0 且不分配数据块；`dentry_create(empty, ROOT_INODE, "rootlink")` 成功；构造越界 dentry 后 `path_to_inode()` 返回 `NULL` 且 root/当前目录引用计数保持平衡。实际串口输出包含 `root invalid rejection + unchanged content/size/bitmap: PASS`、`empty dir invalid rejection + no data block alloc: PASS`、`legal ROOT_INODE dentry_create: PASS`、`path invalid inode rejection: PASS`、`reference balance after invalid path: PASS`。

## 12. 四组官方测试及结果分析

四组测试均以功能修复提交 `4097cec` 在独立临时副本中执行：从 `README.md` 原样提取测试代码，插入临时 `src/kernel/fs/fs.c` 的 `inode_init();` 之后，保留测试规模、断言和预期结果不变；每组执行 `make -s build` 生成 fresh `target/mkfs/disk.img`（`5,373,079,552` 字节）后用项目原有 `QEMUOPTS` 运行。`docs/lab-8-test-logs/test-1.log`～`test-4.log` 为已保存的纯串口日志，本次 `4097cec` 复跑日志与既有记录逐字节一致。测试 2 大文件过程等待至完整 `test end`，未以短时无输出提前终止。截图由真实串口日志按 Lab7 相同方式渲染为终端面板样式，保存在 `docs/lab-8需提交文件/tests/`。

### 12.1 官方测试 1：inode 创建、引用计数、删除与 bitmap

**测试目的**：验证 `inode_get/create/dup/lock/unlock/put/print`、`nlink` 与 `ref` 对 inode 删除的影响，以及 inode bitmap 的变化。

**实现机制**：在 `fs_init()` 初始化完成后读取根 inode 并打印；创建目录 inode（编号 3）和数据 inode（编号 4）；对数据 inode 调用 `inode_dup()` 使 `ref` 从 1 变为 2；将两个新 inode 的 `nlink` 置 0，解锁后各 `put` 一次；再对数据 inode 执行第二次 `put`；每次阶段后打印 inode bitmap。

**实际关键输出**：

- 根 inode：`ref = 1, inode_num = 0, valid_info = 1`，`type = DIR, nlink = 1, size = 256`，`index_list = [ 1067 0 ... ] [ 0 0 ] [ 0 ]`；
- 新目录 inode：`inode_num = 3, ref = 1, size = 0`；新数据 inode：`inode_num = 4, ref = 2, size = 0`；
- inode bitmap 依次为 `0 1 2` → `0 1 2 3 4` → `0 1 2 4` → `0 1 2`；
- 最终 `============= test end =============`，无 panic。

**结果分析**：两个新 inode 创建后 inode bitmap 出现 3、4；第一次 `put(ip_2)` 只把 `ref` 从 2 降到 1，所以 bitmap 仍为 `0 1 2 4`；第二次 `put` 将 `ref` 降到 0 且 `nlink == 0`，才删除 inode 4 并释放 inode bitmap 位。结果与 `picture/test-1.png` 一致。（关于根 inode 编号 0 的 `.`/`..` 目录项不会被误判为空槽的判断属于源码静态逻辑，并由官方测试 3 中查找 `.` 返回 0 验证；官方测试 1 不涉及目录项查找。）

![官方测试 1](lab-8需提交文件/tests/official-test-1.png)

### 12.2 官方测试 2：inode 数据读写与跨索引层级

**测试目的**：验证小文件读写、大数据量分块写入/读取，以及直接→一级→二级间接索引扩展和删除释放。

**实现机制**：小文件依次写入 400 次、每次 40 字节（共 16000 字节），在偏移 `120 * 40 + 4 = 4804` 处读取 40 字节并断言长度；删除数据 inode 后重新创建大数据 inode，使用 5 个连续物理页构造 `A`～`H` 循环数据；`cut_len = 4 * 4096 + 1110 = 17494` 字节，循环 10000 次写入共 `174,940,000` 字节，读取倒数 8 字节；最后设置 `nlink = 0` 并 `put` 删除。

**实际关键输出**：

- `small_data` 写入后 `size = 16000`，索引列表 `[ 1074 1075 1076 1077 0... ] [ 0 0 ] [ 0 ]`，`read data: 1 2 3 4 5 6 7 8 9 0`；
- 大文件创建后再次复用 inode 3，写入完成后 `size = 174940000`，索引槽位 `[ 1074 1075 1076 1077 1078 1079 1080 1081 1082 1083 ] [ 1084 2109 ] [ 3134 ]`；
- 末尾读取 `read data: GHABCDEF`，最终 `test end`，无 panic。

**结果分析**：小文件 16000 字节需要 4 个数据块（`ceil(16000/4096)=4`），实际索引为 1074～1077。读取起点为 `120 * 40 + 4 = 4804`，读取 40 字节覆盖字节偏移 4804～4843，对应逻辑块 1 的块内偏移 708～747，整个过程没有跨越 4096 字节的块边界；该检查验证的是连续写入后的非对齐偏移读取。大文件 174,940,000 字节需要 42,710 个数据块，跨越全部三个索引层级：前 10 个直接数据块占 1074～1083；两个一级索引块分别占 1084 和 2109，其子项覆盖 2048 个数据块；二级顶部索引块占 3134、其子索引块占 3135，后续数据块继续扩展。最后 8 字节的文件偏移为 `174,940,000 - 8 = 174,939,992`，位于逻辑块 `42,709`（块起始偏移 `174,936,064`）的块内偏移 `3928～3935`，完全位于最后一次写入的数据内部，既没有跨越文件块边界，也不位于两次 `cut_len` 写入的拼接处；`GHABCDEF` 来自最后一次写入的 `A`～`H` 循环数据模式（`17494` 字节块中最后 8 字节对应模式位置 6,7,0,1,2,3,4,5），用于验证二级间接索引区域的数据定位和读取。多次大批量写入覆盖了跨块写入及全部索引层级；跨块读取由自主测试的边界读取进一步验证。结果与 `picture/test-2.png` 一致。

![官方测试 2](lab-8需提交文件/tests/official-test-2.png)

### 12.3 官方测试 3：目录项查找、创建与删除

**测试目的**：验证预置根目录项的查找、目录文件读取、新目录项创建、目录项删除及 `dentry_print`。

**实现机制**：查找 `ABCD.txt`、`abcd.txt`、`.`，读取对应数据文件前 9 字节；在已锁定的根 inode 下创建新目录 inode 并调用 `dentry_create(rooti, ip_1->inode_num, "new_dir")`；打印目录项和偏移；调用 `dentry_delete(rooti, "new_dir")` 验证返回的 inode 号一致，再打印目录。

**实际关键输出**：

- 初始 dentry：偏移 0/64 为 `.`、`..`（inode_num 0），偏移 128/192 为 `ABCD.txt`（inode_num 1）、`abcd.txt`（inode_num 2）；
- `ABCD.txt` 为 DATA、inode 1、`size = 5200`、数据块 `1068 1069`；`abcd.txt` 为 inode 2、`size = 13000`、数据块 `1070..1073`；根 inode 打印 `ref = 2, inode_num = 0, size = 256`；
- 读出 `ABCDEFGHI` 和 `abcdefghi`；
- `new dentry offset = 256`、`new dentry inode_num = 3`；创建后的目录项列表中新增偏移 256 的 `new_dir`（inode 3）；删除后恢复为原 4 项；最终 `test end`。

**结果分析**：`dentry_search` 按名称精确匹配，`.` 的 inode_num 0 正常返回且不会被当作空槽；空槽判断使用 `name[0] == '\0'`。根目录原有 4 项占用 256 字节，首次追加 `new_dir` 写入偏移 256，删除时清空槽位并收缩尾部 `size`，目录打印恢复原状。目录项创建和删除过程中没有修改目标 inode 的 `nlink`，符合 Lab8 范围。结果与 `picture/test-3.png` 一致。

![官方测试 3](lab-8需提交文件/tests/official-test-3.png)

### 12.4 官方测试 4：多层绝对路径与父目录解析

**测试目的**：验证绝对路径逐层解析、多个连续 `/` 的跳过、父目录及末级名称返回，以及路径查找后文件数据读取。

**实现机制**：创建根目录下的 `AABBC` 目录（inode 3）、其下的 `aaabb` 目录（inode 4）和 `aaabb` 下的 `file.txt` 数据文件（inode 5）；向 `file.txt` 写入 `This is file context!`（22 字节）；解锁并 `put` 所有 inode 后，对路径 `"///AABBC///aaabb/file.txt"` 分别调用 `path_to_inode()` 和 `path_to_parent_inode()`，读取父目录返回的名称，并读取文件数据。

**实际关键输出**：

- `get a name = file.txt`；
- `ip_4` 为 `file.txt`：`ref = 1, inode_num = 5, valid_info = 1, type = DATA, nlink = 1, size = 22`，`index_list = [ 1076 0... ]`；
- `ip_5` 为 `aaabb`：`ref = 1, inode_num = 4, valid_info = 1, type = DIR, nlink = 1, size = 64`，`index_list = [ 1075 0... ]`；
- `read data: This is file context!`，最终 `test end`。

**结果分析**：路径解析从 `ROOT_INODE` 开始逐层跳过 `///` 等连续斜杠，依次在根目录查 `AABBC`、在 inode 3 查 `aaabb`、在 inode 4 查 `file.txt`；普通查找返回文件 inode 5，父目录查找返回 inode 4 并把 `file.txt` 写入 `name`。查找前所有目录和文件 inode 已经 `put`，重新获取后 inode 缓存失效并能通过底层 buffer 接口重新加载一致的目录项、文件内容和 inode 元数据，说明 `size/index` 写回后的状态一致性和延迟加载路径有效。需要指出，该测试没有主动清空 buffer cache，重新加载时底层 buffer 可能命中缓存，不能仅凭这一过程证明发生了实际 VirtIO 磁盘重读；源码中 `dentry_create/delete` 和 `inode_write_data` 在元数据变化后显式调用 `inode_rw(ip, true)` 经 `buffer_write` 写回，属于实现机制层面的保证。结果与 `picture/test-4.png` 一致。

![官方测试 4](lab-8需提交文件/tests/official-test-4.png)

## 13. 自主测试及结果分析

自主测试选择“多级索引边界读写与资源回收测试”，对应前置 Spec **D1**；完整测试代码、步骤、预期和实际输出见 `docs/lab-8需提交文件/tests/self-test.md`，本次实际串口日志保存在 `docs/lab-8-test-logs/self-test.log`。

### 13.1 测试设计

测试在独立临时副本的 `fs_init()` 末尾执行，使用静态缓冲区 `selftest_block_buf[BLOCK_SIZE]`，避免内核栈溢出。设计要点：

- 先记录初始 inode bitmap 和 data bitmap 的已分配 bit 数及 FNV-1a 哈希，避免打印数千个块号；
- 创建普通数据 inode 3，按逻辑块号生成规律数据 `pattern(block, offset) = ((block % 251 + offset) & 0xFF)`，连续写入逻辑块 `0～2058`（共 2059 个块），写入完成后检查 `size = 2059 * 4096 = 8,433,664`；
- 保存 `index[10..12]` 等现场，执行 `inode_unlock` + `inode_put` 后再用原编号 `inode_get` + `inode_lock`，验证 inode 缓存失效后能够通过底层 buffer 接口重新加载一致的元数据；测试未主动清空 buffer cache，无法单独证明重新加载时发生了实际磁盘 I/O；
- 检查直接项、两个一级索引块、二级顶部索引块和二级子索引项的计数，验证数据块 2059 个、索引块 4 个；
- 从以下三个边界前 2 字节开始读取 4 字节，断言跨块字节符合写入规律：
  - 逻辑块 `9 → 10`：直接索引转为第一个一级间接索引块；
  - 逻辑块 `1033 → 1034`：跨越第一个一级索引块的最后一项与第二个一级索引块的第一项；
  - 逻辑块 `2057 → 2058`：一级间接索引转二级间接索引；
- 将 `nlink` 清零，`unlock` 后 `put` 触发删除，再比较 inode/data bitmap 的计数与哈希是否恢复到初始记录。

三个边界分别覆盖“进入新索引块/新索引层级”和“跨出旧索引块”的典型错误点：若索引块分配顺序、商余计算、二级顶部/子索引项写回或递归释放遗漏索引块，`size`、边界字节或 bitmap 恢复都会失败。

### 13.2 实际结果

`self-test.log` 的关键输出如下：

```text
[1] initial bitmaps: inode used=3 hash=3ee59dc2, data used=7 hash=1c009dba
[2] create data inode_num=3, write logical blocks 0..2058
    write complete: size=8433664
[3] cached index: index[10]=1084 index[11]=2109 index[12]=3134 child=3135
[4] reload inode_num=3: valid=1 type=0 size=8433664 index[10]=1084 index[11]=2109 index[12]=3134
[5] index check: direct=10 l1[10].entries=1024 l1[11].entries=1024 top.entries=1 l2child.entries=1 -> data_blocks=2059 index_blocks=4
    bitmaps after write: inode used=4, data used=2070 (delta=2063)
[6] boundary reads (4 bytes starting 2 bytes before boundary):
    block 9->10 @40958 bytes=7,8,10,11 expected=7,8,10,11 PASS
    block 1033->1034 @4235262 bytes=27,28,30,31 expected=27,28,30,31 PASS
    block 2057->2058 @8429566 bytes=47,48,50,51 expected=47,48,50,51 PASS
[7] delete inode 3 (nlink=0, unlock, put)
    bitmaps after delete: inode used=3 hash=3ee59dc2 (init=3ee59dc2), data used=7 hash=1c009dba (init=1c009dba)
    inode bitmap restored: PASS
    data bitmap restored: PASS
self-test: ALL PASS
```

![自主测试](lab-8需提交文件/tests/self-test.png)

### 13.3 结果分析

- 初始 bitmap 中 inode 已分配 3 位（0、1、2），data 已分配 7 位（1067～1073），符合 mkfs 的根目录与两个预置文件布局。
- 写入逻辑块 0～2058 后 `size = 8,433,664`，`index[10]=1084`、`index[11]=2109`、`index[12]=3134`、二级子索引块为 `3135`；重新 `get`、`lock` 后 `valid=1`、`size` 和索引值与写入完成、释放 inode 引用前保存的状态一致，说明 inode 缓存失效后能够通过底层 buffer 接口重新加载一致的元数据。需要明确，本测试没有主动清空 buffer cache，重新加载时可能命中缓存，不能单独证明发生了实际 VirtIO 磁盘重读；源码中 `inode_write_data()` 在大小增长时调用 `inode_rw(ip, true)` 并经 `buffer_write` 写回，是显式写回机制。
- 直接项 10 项、两个一级索引块各 1024 项、顶部索引块 1 项、二级子索引块 1 项，计算得到 2059 个数据块和 4 个索引块；写入后 data bitmap 从 7 位增至 2070 位，增量 `2063 = 2059 + 4`，与索引结构完全对应；inode bitmap 从 3 位增至 4 位。
- 三个边界的 4 字节读取结果分别与规律数据一致：`7,8,10,11`、`27,28,30,31`、`47,48,50,51`，覆盖直接→一级、一级内跨索引块、一级→二级的跨块读取及索引映射验证；自主测试写入采用按逻辑块逐块完整写入，不直接声称验证了单次跨块写入。
- 删除后 inode bitmap 恢复为 `3` 位、哈希 `3ee59dc2`，data bitmap 恢复为 `7` 位、哈希 `1c009dba`，与初始记录完全相同，证明 2059 个数据块、4 个索引块（包括二级顶部和子索引块）及 inode 3 均被正确释放；递归删除没有遗漏索引块或数据块。

## 14. 实验总结与心得

1. **磁盘元数据和内存缓存必须分开考虑**：`inode_disk_t` 负责持久化 `size/index/nlink` 等信息，`inode_t` 负责缓存、引用和锁。通过 `valid_info` 延迟加载和 `inode_rw()` 显式写回，可以在减少磁盘访问的同时，保证 inode 缓存失效后重新加载时能通过底层 buffer 接口得到一致的元数据；源码中的 `buffer_write` 是显式写回机制，而测试未主动清空 buffer cache，不能单独证明实际 VirtIO 磁盘 I/O。
2. **引用计数和目录链接数承担不同职责**：`ref` 决定内存 inode 何时可以释放以及缓存槽位何时可复用，`nlink` 决定没有内存引用时是否真正删除磁盘资源和数据块。先 `ref--` 到 0 再检查 `nlink == 0`、先 `unlock` 再 `put` 的顺序是保证生命周期正确的基础。
3. **三类同步资源要遵守边界**：`lk_inode_cache` 只保护短时间的槽位/引用操作；`slk` 保护磁盘元数据和较长的 inode 操作；buffer 的睡眠锁和自旋锁继续由 Lab7 的 buffer cache 维护。等待其他进程完成删除时必须在释放 `lk_inode_cache` 后使用 `slk`，并且要把 `inode_busy` 的清除安排在唤醒等待者之前。
4. **三级索引的核心是层级边界和失败回滚**：逻辑块范围由 `INODE_INDEX_*`/`INODE_BLOCK_INDEX_*` 宏划分，一级和二级通过相对块号的商余定位；扩展时索引块本身也消耗数据区 bitmap，必须按需清零、及时写回修改后的索引块，并在失败时释放未挂接的新块。
5. **读写路径的边界处理比正常路径更容易出错**：读取只能查已有映射并截断 EOF，写入禁止跳块产生空洞、防止 `offset + len` 溢出、按新块清零并在大小增长时写回；用户/内核缓冲区分别走 `uvm_copyin`/`uvm_copyout` 与 `memmove`，方向不能混淆。
6. **目录项与路径要保留根 inode 0 的特殊性**：空槽必须依据 `name[0] == '\0'` 判断，不能以 `inode_num == 0` 区分；目录项复用空槽不增加 `size`、删除尾部才收缩 `size`，路径解析逐层释放引用且一次只持有一层目录睡眠锁。
7. **测试之外还需针对边界和并发做定向检查**：四组官方测试通过后，额外发现的 inode 并发删除/创建竞争、超长分量截断和非法 inode 编号问题，分别通过真实并发窗口测试、路径分量测试和 bitmap 不变性测试得到验证；这些检查表明不能仅依赖正常输入下的表面通过，也不能通过删除断言、修改测试或关闭 `-Werror` 掩盖问题。
8. **实验范围边界**：本实验实现的是 inode 数据组织、目录项和绝对路径解析，不包含 Lab9 的完整文件接口、设备文件、ELF 执行、相对路径和链接计数自动维护；`dentry_create/delete` 未修改目标 inode 的 `nlink`，相关功能留待后续实验。

## 15. AI 辅助工具使用与交互记录

### 15.1 工具、模型与记录方式

本实验使用的客户端为 **Claude Code**，实际模型为 **DeepSeek-V4.1-Flash**。此外，本次 Lab8 还使用了 ChatGPT 的对话端进行辅助。所有可核实的 Claude Code/DeepSeek 阶段协作摘要、修改范围和验证结果均按日期编号追加在仓库的 `docs/ai-usage.md` 中，未覆盖既有记录；ChatGPT 对话端的具体模型与逐条交互未在仓库中单独归档，本报告不据此作额外推断。教师提供的 README、类型定义、骨架函数、`mkfs` 根目录流程和官方测试属于课程材料，不计为本组实现；AI 在用户给出的阶段任务和约束下提出实现方案、修改代码或执行测试，结果以已有的编译与测试记录为依据。

### 15.2 按模块的 AI 协作摘要

| 记录 ID | 阶段或任务 | AI 主要产出 | 人工审查、取舍与验证 |
| --- | --- | --- | --- |
| `AI-20261222-11` | 合并教师 Lab8 骨架 | 分析 `other/lab8` 与本地差异，分类保留教师骨架并恢复 30 个 Lab1–7 本地文件；合并 `fs/method.h`、`lib/method.h`、`mkfs.c` 并保留 `off_t` 偏移修复 | 确认教师旧 skeleton 不覆盖本地实现；核对类别文件哈希，编译并生成 `5,373,079,552` 字节镜像 |
| `AI-20261222-12` | 审查 Lab8 `前置Spec.md` D1–D3 | 静态核对六处学生填写，确认索引范围、生命周期和路径语义基本准确，提出 EOF、`valid_info`、父目录类型等可选补强建议 | 用户保留自行填写版本；仅作审查记录，未修改 Spec 内容 |
| `AI-20261222-13` | Lab8 阶段 1：inode 缓存与生命周期 | 实现 `inode_init/rw/get/create/dup/lock/unlock/put/delete`、`__free_data_blocks` 及 `fs_init` 中 `inode_init()`；引入 `inode_busy` 管理过渡槽位 | 按前置 Spec D1/D2 检查锁顺序和引用计数；`fs.c` 编译通过；后由官方测试 1 验证 |
| `AI-20261222-14` | Lab8 阶段 2：多级索引与读写 | 实现 `locate_existing_block`、`locate_or_add_block`、索引层分配/回滚、`inode_read_data`、`inode_write_data`、EOF/溢出/空洞检查与用户/内核复制 | 编译 `inode.c` 通过；复核 0–9、10–2057、2058+ 边界和跨块读写；后由官方测试 2 和自主测试验证 |
| `AI-20261222-15` | Lab8 阶段 3：目录项管理 | 实现 `dentry_search/create/delete`，单 block 目录分配、空槽复用、重名/名称/空间检查、`size` 维护和 buffer 写回 | 检查 `name[0]` 空槽判断、根 inode 编号 0 和 inode 写回；后由官方测试 3 验证 |
| `AI-20261222-16` | Lab8 阶段 4：绝对路径解析 | 实现 `__path_to_inode`，逐层目录锁、引用转移、父目录末级返回、根路径和失败释放 | 静态检查各成功/失败分支锁与引用平衡；后由官方测试 4 验证 |
| `AI-20261222-17` | Lab8 官方测试与日志 | 在临时副本原样插入四组 README 测试、fresh 镜像运行并保存真实串口日志 | 四组结果均与 `picture/test-1..4.png` 对应；正式代码无需修改；正式构建成功 |
| `AI-20261223-01` | 修复 inode 并发删除/创建竞争 | 增加 `deleting_ip` 等待路径，保留活跃重复检查，将 `inode_busy` 清除放到 `slk` 释放前 | 用实际 `inode.c` 的 pthread 定向窗口测试验证修复前 panic、修复后等待复用且仅申请一次编号 |
| `AI-20261223-02` | 修复超长路径分量截断 | 在 `__path_to_inode` 调用 `get_element` 前扫描原始分量长度，`>=60` 时释放当前引用返回 `NULL` | 临时内核 QEMU 测试验证 59 字节成功、60 字节普通/父目录失败且 root `ref=1` |
| `AI-20261223-03` | 完善目录项 inode 编号合法性 | `dentry_create` 拒绝越界 `inode_num`；`__path_to_inode` 在 `inode_get` 前检查 `dentry_search` 结果范围并清理引用 | 临时内核 QEMU 测试验证非法插入不改变内容/size/bitmap、`ROOT_INODE=0` 可用、越界路径项返回 NULL 且引用平衡 |
| `AI-20261223-04` | 自主测试、官方测试复跑与留证 | 编写并运行多级索引边界自测，复跑四组官方测试，整理纯串口日志，按 Lab7 方式生成五张终端样式截图并编写 `self-test.md` | 自测 `self-test: ALL PASS`；官方日志与既有记录一致；正式代码 `make -s build` 成功 |
| `AI-20261223-05` | 撰写 Lab8 实验报告 | 结合源码、提交差异、测试日志和既有记录整理 `docs/lab-8.md` 结构与内容 | 已完成报告整理，内容引用已有真实日志与提交记录；未经确认的人工审查不标记为已完成 |

### 15.3 真实交互示例与人工取舍

- **阶段实现**：用户按 Lab8 README、前置 Spec 和类型定义分别提出“开始 Lab8 第一阶段，实现 inode 缓存、生命周期及锁管理”“开始 Lab8 第二阶段，实现文件块映射及数据读写”“开始 Lab8 第三阶段，实现目录项管理”“开始 Lab8 第四阶段，实现绝对路径及父目录解析”等任务，并给出不允许修改官方测试、删除断言、关闭 `-Werror` 或擅自增加 Lab9 功能等约束。AI 按阶段给出实现思路和代码修改，并按任务约束完成编译检查，再由 `AI-20261222-17` 和后续复跑用官方测试验证。
- **问题修复**：在官方测试通过后，用户分别提出“修复 Lab8 中 inode 并发删除与创建时可能触发 duplicate inode in cache 的问题”“修复 Lab8 中超长路径分量被截断后错误匹配已有文件的问题”“完善 Lab8 目录项管理中 inode 编号的合法性检查”。AI 对照实际提交 `0e35948` 的代码分析根因，实施最小修改，并分别在 `/tmp/inode-race`、`/tmp/huikernel-longname-test`、`/tmp/huikernel-inodenum-test` 临时环境完成定向验证；这些验证代码没有加入正式仓库，正式接口和教师提供的 `get_element`、`inode_print`、`dentry_print` 等保持不变。
- **留证材料**：用户要求自主测试与官方测试复跑使用独立临时副本和 fresh 镜像，保存真实串口日志；截图要求最后明确采用与之前相同的获取方式，因此本报告引用的 PNG 均由本次真实日志渲染生成，并在 `docs/lab-8-test-logs/` 保留源日志，未复制教师参考图片，也未虚构测试数据。
- **人工判断与证据**：所有测试结论以 `docs/lab-8-test-logs/` 的真实日志、`docs/lab-8需提交文件/tests/self-test.md` 以及 `picture/test-1..4.png` 对照为依据；`AI-20261222-12` 仅作 Spec 审查未修改原文，`AI-20261222-13`～`AI-20261223-04` 的代码修改均经过编译器 `-Wall -Werror` 检查、定向测试或四组官方测试验证。详细的原始提示、可见答复摘录、修改文件和验证命令见 `docs/ai-usage.md` 对应记录。
