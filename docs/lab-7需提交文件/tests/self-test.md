# 自主测试：Buffer 资源耗尽情况下的 Bitmap 错误传播与资源恢复测试

## 测试名称

Buffer 资源耗尽情况下的 Bitmap 错误传播与资源恢复测试。

## 测试目的

同时验证 D2 的 buffer 引用/可复用条件和 D3 的 bitmap 资源一致性、错误传播及写回持久化，重点检查：

1. 在 fresh 镜像中申请数据块和 inode，正常情况下得到数据块 `1067` 与 inode `0`；
2. 使用 `SYS_get_block` 持有 block `5000`～`5007` 共 8 个 buffer 后，第 9 个未缓存块 `5008` 返回 `-1`；
3. 执行 `SYS_flush_buffer(8)` 后活跃 buffer 不被回收，仍保持 8 个 active 节点；
4. 全部 buffer 被占用时，`SYS_free_block`、`SYS_free_inode`、`SYS_show_bitmap(0/1)`、`SYS_alloc_block`、`SYS_alloc_inode` 均返回 `-1`，不发生 panic 或错误报告成功；
5. 归还一个 buffer 后重新打印位图，确认此前释放失败的数据块 `1067` 与 inode `0` 仍处于已分配状态；
6. 重新释放数据块和 inode 返回 `0`，重复释放返回 `-1`，且位图其他 bit 不被修改；
7. flush 后重新读取位图，确认释放结果已经写回磁盘；
8. 重新申请数据块和 inode，能够得到原来的 `1067` 和 `0`；
9. 归还所有仍持有的 buffer，释放重新申请的资源，最终输出失败计数为 0 的 PASS 结果。

## 对应 Spec 决策

- **D2 buffer cache 状态与复用**：`buffer` 在活跃链表中 `ref > 0`，只有引用归零后才可进入非活跃链表并由 `buffer_freemem` 回收数据页；`buffer_get` 在全部节点活跃时返回 `NULL`，不修改原有节点引用和链表。
- **D3 bitmap 资源一致性**：申请置位、释放清位后必须 `buffer_write` 写回；最后一块只处理有效 bit；重复释放和越界释放不能修改其他 bit；底层 `buffer_get` 失败必须向上传播，不能报告释放成功。
- **跨模块错误传播**：`bitmap_try_free_*`、`bitmap_try_print` 与系统调用返回 `-1` 的失败语义与 buffer 耗尽状态保持一致。

## 测试原理

### 为什么 8 个 buffer 全部持有后 bitmap 操作会失败

测试配置将 `N_BUFFER` 临时设为 `N_BUFFER_TEST = 8`。`SYS_get_block` 对 block `5000`～`5007` 连续 miss 时，会从非活跃链表取走全部 8 个节点并移到活跃链表，每个节点的 `ref` 为 1。此时非活跃链表为空：

- 未缓存块 `5008` 的 miss 路径找不到牺牲者，`buffer_get` 释放 `lk_buf_cache` 后返回 `NULL`，`SYS_get_block` 返回 `-1`；
- 数据块 bitmap 所在的 block `1027` 和 inode bitmap 所在的 block `1` 均不在缓存中，`bitmap_search_and_set`/`bitmap_clear`/`bitmap_try_print` 调用 `buffer_get` 得到 `NULL`，应分别返回 `BITMAP_ERROR`、`false` 或打印后返回 `false`，由系统调用转换为 `-1`；
- `SYS_flush_buffer(8)` 只扫描非活跃链表；全部节点都在活跃链表时不会回收任何节点，因此活跃缓存状态保持不变。

### 为什么归还一个 buffer 后可以恢复操作

`SYS_put_block` 对一个活跃 buffer 执行 `buffer_put`：先释放睡眠锁，再将 `ref` 减到 0 并移到非活跃链表 `head->next`。此后 bitmap 操作每次 `buffer_get` 都可以使用这个非活跃节点（miss 时复用节点并加载位图块，操作结束再 `buffer_put` 归还），所以可以逐次完成打印、释放、重复释放检查和 flush 后重新读取。

### 本测试能够发现的潜在错误

- `buffer_get` 耗尽时断言 panic，而不是按接口返回 `NULL`；
- bitmap 操作失败后忽略 `buffer_get == NULL`，导致系统调用错误返回 0；
- 修改位图后未 `buffer_write`，`SYS_flush_buffer` 后重新加载丢失释放结果；
- 释放后重新申请不能复用同一资源编号，或重复释放错误改变已释放位图的状态；
- 失败路径错误改变活跃 buffer 引用或导致归还 buffer 后无法恢复 bitmap 操作。

本测试不发送越界资源编号，也不直接统计磁盘写入次数，因此越界释放检查及重复释放是否产生额外写盘不在本测试的直接覆盖范围内。

## 测试环境与配置

- 代码基准：最终提交 `ceb3248` 的独立临时副本；
- 临时副本中将 `src/kernel/fs/type.h` 的 `N_BUFFER` 设为 `N_BUFFER_TEST`（`8`），正式仓库默认值未修改；
- 每次测试使用 clean build 生成的 fresh `target/mkfs/disk.img`（逻辑大小 `5373079552` 字节）；
- QEMU：`qemu-system-riscv64` 5.1.0，`CPUNUM = 2`，`-m 128M`；
- 在临时副本中替换 `src/user/initcode.c` 后执行：

  ```bash
  make clean
  make -s build
  timeout 40s make -s run
  ```

实际输出由真实 QEMU 运行日志保存并生成截图，见 `tests/self-test.png`。

## 测试代码及说明

以下为临时副本中实际编译运行的完整 `src/user/initcode.c` 源码，正式仓库 `src/user/initcode.c` 未修改：

```c
#include "sys.h"

#define PGSIZE 4096
#define NBUF 8

int main()
{
    unsigned long long bufs[NBUF];
    long db, in, r, db2, in2;
    int fails = 0;
    int held = 0;

    syscall(SYS_print_str, "\n[1] fresh image alloc data/inode:\n");
    db = syscall(SYS_alloc_block);
    in = syscall(SYS_alloc_inode);
    syscall(SYS_print_int, (unsigned int)db);
    syscall(SYS_print_int, (unsigned int)in);
    if (db != 1067 || in != 0)
        fails++;

    syscall(SYS_print_str, "[2] hold blocks 5000..5007:\n");
    for (int i = 0; i < NBUF; i++) {
        bufs[i] = syscall(SYS_get_block, 5000 + i);
        if ((long)bufs[i] != -1)
            held++;
        else
            fails++;
    }
    syscall(SYS_print_int, (unsigned int)held);
    if (held != NBUF)
        fails++;

    syscall(SYS_print_str, "[3] get block 5008 while full:\n");
    r = syscall(SYS_get_block, 5008);
    syscall(SYS_print_int, (unsigned int)r);
    if (r != -1)
        fails++;
    r = syscall(SYS_flush_buffer, NBUF);
    syscall(SYS_print_str, "flush_buffer ret:\n");
    syscall(SYS_print_int, (unsigned int)r);
    if (r != 0)
        fails++;
    syscall(SYS_print_str, "active buffers after flush:\n");
    syscall(SYS_show_buffer);

    syscall(SYS_print_str, "[4] bitmap ops while buffers exhausted:\n");
    r = syscall(SYS_free_block, (unsigned int)db);
    syscall(SYS_print_str, "free_block ret:\n");
    syscall(SYS_print_int, (unsigned int)r);
    if (r != -1)
        fails++;
    r = syscall(SYS_free_inode, (unsigned int)in);
    syscall(SYS_print_str, "free_inode ret:\n");
    syscall(SYS_print_int, (unsigned int)r);
    if (r != -1)
        fails++;
    r = syscall(SYS_show_bitmap, 0);
    syscall(SYS_print_str, "show_bitmap(0) ret:\n");
    syscall(SYS_print_int, (unsigned int)r);
    if (r != -1)
        fails++;
    r = syscall(SYS_show_bitmap, 1);
    syscall(SYS_print_str, "show_bitmap(1) ret:\n");
    syscall(SYS_print_int, (unsigned int)r);
    if (r != -1)
        fails++;
    r = syscall(SYS_alloc_block);
    syscall(SYS_print_str, "alloc_block ret:\n");
    syscall(SYS_print_int, (unsigned int)r);
    if (r != -1)
        fails++;
    r = syscall(SYS_alloc_inode);
    syscall(SYS_print_str, "alloc_inode ret:\n");
    syscall(SYS_print_int, (unsigned int)r);
    if (r != -1)
        fails++;

    syscall(SYS_print_str, "[5] release one buffer, verify bits still set:\n");
    r = syscall(SYS_put_block, bufs[7]);
    syscall(SYS_print_str, "put one buffer ret:\n");
    syscall(SYS_print_int, (unsigned int)r);
    if (r != 0)
        fails++;
    r = syscall(SYS_show_bitmap, 0);
    syscall(SYS_print_str, "show_bitmap(0) ret:\n");
    syscall(SYS_print_int, (unsigned int)r);
    if (r != 0)
        fails++;
    r = syscall(SYS_show_bitmap, 1);
    syscall(SYS_print_str, "show_bitmap(1) ret:\n");
    syscall(SYS_print_int, (unsigned int)r);
    if (r != 0)
        fails++;

    syscall(SYS_print_str, "[6] retry frees and repeat frees:\n");
    r = syscall(SYS_free_block, (unsigned int)db);
    syscall(SYS_print_str, "free_block retry ret:\n");
    syscall(SYS_print_int, (unsigned int)r);
    if (r != 0)
        fails++;
    r = syscall(SYS_free_inode, (unsigned int)in);
    syscall(SYS_print_str, "free_inode retry ret:\n");
    syscall(SYS_print_int, (unsigned int)r);
    if (r != 0)
        fails++;
    r = syscall(SYS_free_block, (unsigned int)db);
    syscall(SYS_print_str, "repeat free_block ret:\n");
    syscall(SYS_print_int, (unsigned int)r);
    if (r != -1)
        fails++;
    r = syscall(SYS_free_inode, (unsigned int)in);
    syscall(SYS_print_str, "repeat free_inode ret:\n");
    syscall(SYS_print_int, (unsigned int)r);
    if (r != -1)
        fails++;
    syscall(SYS_print_str, "bitmaps after repeat frees:\n");
    r = syscall(SYS_show_bitmap, 0);
    if (r != 0)
        fails++;
    r = syscall(SYS_show_bitmap, 1);
    if (r != 0)
        fails++;

    syscall(SYS_print_str, "[7] flush and reread bitmaps:\n");
    r = syscall(SYS_flush_buffer, NBUF);
    if (r != 0)
        fails++;
    r = syscall(SYS_show_bitmap, 0);
    if (r != 0)
        fails++;
    r = syscall(SYS_show_bitmap, 1);
    if (r != 0)
        fails++;

    syscall(SYS_print_str, "[8] realloc data/inode:\n");
    db2 = syscall(SYS_alloc_block);
    in2 = syscall(SYS_alloc_inode);
    syscall(SYS_print_int, (unsigned int)db2);
    syscall(SYS_print_int, (unsigned int)in2);
    if (db2 != 1067 || in2 != 0)
        fails++;

    syscall(SYS_print_str, "[9] cleanup remaining buffers/resources:\n");
    for (int i = 0; i < NBUF - 1; i++) {
        r = syscall(SYS_put_block, bufs[i]);
        if (r != 0)
            fails++;
    }
    r = syscall(SYS_free_block, (unsigned int)db2);
    if (r != 0)
        fails++;
    r = syscall(SYS_free_inode, (unsigned int)in2);
    if (r != 0)
        fails++;
    syscall(SYS_flush_buffer, NBUF);

    syscall(SYS_print_str, "self-test fails:\n");
    syscall(SYS_print_int, (unsigned int)fails);
    if (fails == 0)
        syscall(SYS_print_str, "self-test: ALL PASS\n");
    else
        syscall(SYS_print_str, "self-test: FAIL\n");
    while (1);
}
```

测试使用当前仓库提供的 `sys.h` 和真实系统调用，不使用用户程序中不可用的标准 C 库；所有 `PASS/FAIL` 判断来自系统调用返回值和失败计数，不通过固定输出冒充结果。

## 测试步骤

1. 在 fresh `disk.img` 上调用 `SYS_alloc_block` 与 `SYS_alloc_inode`，记录得到的数据块和 inode 编号；
2. 调用 `SYS_get_block` 获取 block `5000`～`5007` 共 8 个 buffer，暂不归还；
3. 请求第 9 个未缓存 block `5008`，随后执行 `SYS_flush_buffer(8)` 并调用 `SYS_show_buffer` 查看活跃链表；
4. 在全部 8 个 buffer 活跃时依次调用 `SYS_free_block`、`SYS_free_inode`、`SYS_show_bitmap(0)`、`SYS_show_bitmap(1)`、`SYS_alloc_block`、`SYS_alloc_inode`，检查返回值均为 `-1`；
5. 归还一个 buffer，调用 `SYS_show_bitmap(0)` 和 `SYS_show_bitmap(1)`，检查释放失败后 `1067` 和 inode `0` 仍处于已分配状态；
6. 重新执行释放并检查返回 `0`，再次重复释放检查返回 `-1`，随后打印位图；
7. 执行 `SYS_flush_buffer(8)`，重新打印两个位图确认释放结果已写回；
8. 重新申请数据块与 inode，检查得到 `1067` 和 `0`；
9. 归还剩余 7 个 buffer，释放重新申请的资源和 flush，输出最终失败计数和测试结论。

## 预期结果

- `SYS_alloc_block` 返回 `1067`、`SYS_alloc_inode` 返回 `0`；
- 连续获取 block 5000～5007 成功计数为 `8`；
- 全满时 `SYS_get_block(5008)` 返回 `-1`，`SYS_flush_buffer(8)` 返回 `0`，`SYS_show_buffer` 中 8 个活跃 buffer 均 `ref = 1`、inactive 为空；
- 全满时 `SYS_free_block`、`SYS_free_inode`、`SYS_show_bitmap(0)`、`SYS_show_bitmap(1)`、`SYS_alloc_block`、`SYS_alloc_inode` 均返回 `-1`，打印位图时出现 `buffer_get failed`，无 panic；
- 归还一个 buffer 返回 `0`，随后两个位图打印成功（返回 `0`），数据位图显示 `1067`、inode 位图显示 `0`；
- 重试释放数据块和 inode 均返回 `0`；重复释放均返回 `-1`，重置后的位图为空；
- flush 后重新打印两个位图仍为空；重新申请得到 `1067` 和 `0`；
- 最终 `self-test fails: 0` 与 `self-test: ALL PASS`。

## 实际运行结果

在 `ceb3248` 临时副本中 clean build 并运行，完整实际输出如下：

```text
===== make success! =====
cpu 0 is booting!
cpu 1 is booting!

disk layout information:
1. super block:  block[0]
2. inode bitmap: block[1 - 2]
3. inode region: block[3 - 1026]
4. data bitmap:  block[1027 - 1066]
5. data region:  block[1067 - 1311786]
block size = 4096 Byte, total size = 5124 MB, total inode = 65536


[1] fresh image alloc data/inode:
num = 1067
num = 0
[2] hold blocks 5000..5007:
num = 8
[3] get block 5008 while full:
num = -1
flush_buffer ret:
num = 0
active buffers after flush:
buffer_cache information:
1.active list:
buffer 3(ref = 1): page(pa = 0x000000008041a000) -> block[5000]
buffer 4(ref = 1): page(pa = 0x000000008041b000) -> block[5001]
buffer 5(ref = 1): page(pa = 0x000000008041c000) -> block[5002]
buffer 6(ref = 1): page(pa = 0x000000008041d000) -> block[5003]
buffer 7(ref = 1): page(pa = 0x000000008041e000) -> block[5004]
buffer 0(ref = 1): page(pa = 0x0000000080417000) -> block[5005]
buffer 1(ref = 1): page(pa = 0x0000000080418000) -> block[5006]
buffer 2(ref = 1): page(pa = 0x0000000080419000) -> block[5007]
over!
2.inactive list:
over!
[4] bitmap ops while buffers exhausted:
free_block ret:
num = -1
free_inode ret:
num = -1
data bitmap alloced bits:
buffer_get failed
show_bitmap(0) ret:
num = -1
inode bitmap alloced bits:
buffer_get failed
show_bitmap(1) ret:
num = -1
alloc_block ret:
num = -1
alloc_inode ret:
num = -1
[5] release one buffer, verify bits still set:
put one buffer ret:
num = 0
data bitmap alloced bits:
1067 over!

show_bitmap(0) ret:
num = 0
inode bitmap alloced bits:
0 over!

show_bitmap(1) ret:
num = 0
[6] retry frees and repeat frees:
free_block retry ret:
num = 0
free_inode retry ret:
num = 0
repeat free_block ret:
num = -1
repeat free_inode ret:
num = -1
bitmaps after repeat frees:
data bitmap alloced bits:
over!

inode bitmap alloced bits:
over!

[7] flush and reread bitmaps:
data bitmap alloced bits:
over!

inode bitmap alloced bits:
over!

[8] realloc data/inode:
num = 1067
num = 0
[9] cleanup remaining buffers/resources:
self-test fails:
num = 0
self-test: ALL PASS
```

截图：

![自主测试截图](self-test.png)

## 结果分析

- 初始分配得到数据块 `1067` 和 inode `0`，符合当前磁盘布局中 data region 从 `1067` 开始、inode 从 `0` 开始的编号规则。
- 连续获取 8 个不同 block 成功，输出 `held = 8`；第 9 个未缓存 block `5008` 返回 `-1`，说明全部 buffer 活跃时 miss 不再 panic，而是按接口返回资源耗尽。
- `SYS_flush_buffer(8)` 返回 `0`，随后 `SYS_show_buffer` 显示 8 个 active buffer 的 `ref` 仍为 1、`inactive list` 为空，说明 `buffer_freemem` 只回收非活跃节点数据页，不会回收仍被引用的 buffer。
- 全满情况下数据块释放、inode 释放、两个位图打印以及两个分配调用均返回 `-1`；打印 bitmap 时输出 `buffer_get failed`，说明 `bitmap_try_*` 与 `bitmap_clear` 的失败状态已经传播到系统调用层，没有发生 panic 或把失败报告成 0。
- 归还一个 buffer 后 `put one buffer ret: 0`，打印两个位图均返回 `0`，数据位图仍显示 `1067`、inode 位图显示 `0`，证明前一次失败的释放没有清除 bitmap 位；这同时验证了释放失败不会错误修改磁盘状态。
- 重试释放数据块和 inode 均返回 `0`，重复释放返回 `-1`；`bitmaps after repeat frees` 中两个位图均为空，说明重复释放没有重新置位或修改其他资源，且正确释放写入已成功。
- `SYS_flush_buffer(8)` 后重新读取位图仍为空，说明 `buffer_write` 已将清除后的 bitmap 持久化到磁盘，flush 释放内存缓存后重新从磁盘加载结果一致。
- 重新申请得到 `1067` 和 `0`，证明释放后的数据块和 inode 可以按原编号重新分配；最后归还剩余 buffer、释放资源并 flush 后 `self-test fails: 0`，输出 `self-test: ALL PASS`。
- 本测试覆盖了 buffer 引用不为零时的可复用边界、buffer 耗尽错误传播、bitmap 释放与重复释放返回值检查、写回持久化和资源恢复；未直接覆盖越界释放、额外磁盘写入次数、跨 bitmap block 满块扫描和多进程并发竞争。跨 bitmap block 满块扫描与多进程并发分别由历史专项测试 `bitmap_status_test`/`alloc_exhaust_test` 与 `cross_proc_test` 补充验证。

## 结论

本自主测试全部通过（`self-test fails: 0`、`self-test: ALL PASS`），在本次测试覆盖的场景下，验证了 buffer 资源耗尽时 bitmap 操作会正确返回失败，未观察到引用或睡眠锁泄漏；归还 buffer 后错误路径可恢复，释放结果经过 flush 后仍然持久化，并且释放的数据块与 inode 可以重新分配复用。
