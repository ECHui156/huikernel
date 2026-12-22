# Lab8 反思：inode 并发删除与创建时的编号复用竞争

## 1. 问题背景

本问题对应前置 Spec **D2（inode 生命周期与一致性）**，属于 **AI 代码质量问题**。原实现（提交 `0e35948` 及其前的 Lab8 实现）已经通过四组官方功能测试：单线程顺序执行时，inode 创建、引用释放、数据读写、目录项和路径测试均正常；但在多进程/多核并发场景下，`inode_put()` 的最后引用删除路径与 `inode_create()` 的 inode 编号申请路径之间存在一个特定竞态窗口。

D2 的核心设计本身正确：`ref` 表示内存引用数，`nlink` 表示目录链接数；使用 `lk_inode_cache` 保护缓存槽和 `ref`，使用 `slk` 保护 `disk_info`，最后引用且 `valid_info && nlink == 0` 时才删除 inode 及其数据块；持有自旋锁时不执行阻塞操作。需要修正的是实现是否完整处理了这些状态之间的并发切换，而不是反过来修改 Spec 去迁就实现。

## 2. 问题现象与执行时序

### 2.1 修复前的竞争时序

删除进程在 `inode_put()` 中处理最后一个引用时，会先把缓存槽标记为 `inode_busy = true`，随后调用 `inode_delete()` 释放数据块/索引块和 inode bitmap 位；此时 `inode_busy` 尚未清除。修复前 `inode_create()` 对所有 `inode_busy && inode_num == 目标编号` 的槽位都直接设置 `duplicate = true`：

```mermaid
sequenceDiagram
    participant D as 删除进程
    participant C as 创建进程
    participant L as lk_inode_cache
    participant BM as inode bitmap
    participant S as 缓存槽 slk
    D->>L: inode_put: ref-- 到 0, inode_busy[idx]=true
    D->>S: 获取 slk 后调用 inode_delete
    D->>BM: bitmap_try_free_inode(N) 释放 inode N
    C->>BM: bitmap_alloc_inode() 取得同一编号 N
    C->>L: 扫描 inode_cache
    C-->>C: 看到 busy + 同编号 N，原逻辑 duplicate=true
    C-->>C: panic!("inode_create: duplicate inode in cache")
    D->>S: 原逻辑在释放 slk 之后才清除 inode_busy（期间共享状态不一致）
```

### 2.2 问题表现

在 `/tmp/inode-race` 的本地宿主 pthread 定向模拟中，使用实际 `inode.c`（修复前版本取自 `git show HEAD:src/kernel/fs/inode.c`，即 `0e35948` 代码），fake `bitmap_try_free_inode()` 清除 inode 3 的 bitmap 位后设置窗口标志并睡眠 200ms，让主线程在“bitmap 位已释放但 busy 尚未清除”的窗口中调用 `inode_create()`。修复前主线程直接触发：

```text
PANIC: inode_create: duplicate inode in cache
```

退出码为 2。该结果说明功能测试通过不代表并发状态转换安全：官方测试 1～4 在单线程顺序路径下不会在 `inode_put()` 尚未返回时并发调用 `inode_create()`，因此不会覆盖此窗口。

## 3. 根本原因分析

### 3.1 两个资源状态的可用时间不一致

inode 编号的“可申请”由 inode bitmap 决定，但缓存槽的“可复用/可匹配”由 `inode_cache[idx]` 的 `ref` 和 `inode_busy` 决定。`inode_delete()` 在持有 `slk` 时释放 inode bitmap 位，而 `inode_busy` 的清除发生在 `inode_put()` 后续阶段。两者之间存在时间差：bitmap 已经允许新分配编号 N，但旧缓存槽仍处于 busy 状态。

### 3.2 原 `inode_create()` 混淆了两类 busy 状态

修复前 `inode_create()` 的核心扫描逻辑为：

```c
if (inode_busy[i]) {
    if (inode_cache[i].inode_num == inode_num)
        duplicate = true;
    ...
} else if (inode_cache[i].ref > 0 &&
           inode_cache[i].inode_num == inode_num) {
    duplicate = true;
}
```

这里把“同编号槽位正在删除（`inode_busy == true && ref == 0`）”与“同编号存在真正活跃缓存对象（`ref > 0`）”都归为 `duplicate`，因此删除中的旧槽位会被错误当成重复缓存，触发不应发生的 panic。

### 3.3 清除 busy 与唤醒等待者的顺序

原 `inode_put()` 和 `inode_create()` 在 `sleeplock_release(&ip->slk)` 之后才重新获取 `lk_inode_cache` 清除 `inode_busy[idx]`。等待者通过 `slk` 被唤醒时，可能仍观察到旧的 busy 状态；如果只修改 `inode_create()` 的等待逻辑而不调整 busy 清除顺序，等待者需要额外循环或存在短暂的忙等窗口。正确顺序应在持有 `slk` 时先清除 busy，再释放 `slk` 唤醒等待者。

## 4. 判断依据：Spec 正确，修复实现

前置 Spec D2 已明确：

- `inode_get`/`inode_create` 返回持有引用但未加锁的对象，访问 `disk_info` 前按协议 `inode_lock`；
- `ref` 表示内存引用数，`nlink` 表示目录链接数，仅当信息有效、`nlink == 0` 且释放最后一个引用时才真正删除；
- 使用 `lk_inode_cache` 保护缓存槽和 `ref`，避免持有自旋锁执行阻塞操作；删除时持有 `slk`，释放数据块、索引块及 inode 位，并使缓存信息失效。

因此问题不属于 D1–D3 决策缺失或接口冲突。`inode_busy` 是 Lab8 实现为缓存槽复用引入的内部状态保护，AI 生成实现时没有完整考虑删除与创建并发时的过渡状态和唤醒顺序；应在代码中区分状态并补齐等待协议，不应修改 `前置Spec.md` 去迁就这一实现缺陷。

## 5. 修复方案

修复提交为 `4097cec`，改动集中在 `src/kernel/fs/inode.c`：

### 5.1 `inode_create()` 区分删除中槽位与真正重复缓存

```c
inode_t *deleting_ip = NULL;
...
if (inode_busy[i]) {
    if (inode_cache[i].inode_num == inode_num) {
        if (inode_cache[i].ref == 0) {
            if (deleting_ip == NULL)
                deleting_ip = &inode_cache[i];
        } else {
            /* 同编号仍在活跃使用中, 属于异常的重复缓存 */
            duplicate = true;
        }
    }
    ...
} else if (inode_cache[i].ref > 0 &&
           inode_cache[i].inode_num == inode_num) {
    duplicate = true;
}
```

- `busy && ref == 0`：同编号旧槽位正在删除，记录为 `deleting_ip`，不标记为重复缓存；
- `busy && ref > 0` 或非 busy 且 `ref > 0`：真正活跃重复缓存，继续保留 `panic("inode_create: duplicate inode in cache")`；
- `inode_num` 仍在循环外由 `bitmap_alloc_inode()` 仅申请一次，等待期间不会重复申请或释放编号。

### 5.2 等待删除完成并重新扫描

当存在 `deleting_ip` 时：

```c
spinlock_release(&lk_inode_cache);
sleeplock_acquire(&deleting_ip->slk);
sleeplock_release(&deleting_ip->slk);
continue;
```

- 先释放 `lk_inode_cache`，不在持有自旋锁时睡眠；
- 借用旧槽位 `slk` 的睡眠锁等待删除者完成，`sleeplock_acquire()` 在锁被占用时通过 `proc_sleep()` 阻塞，不忙等；
- 返回后 `continue` 重新扫描 `inode_cache`：此时旧槽位 busy 已清除且 `valid_info=false`，可安全复用或重新分配空闲槽位；
- `inode_delete()` 本身无需改变，仍由调用者在 `slk` 保护下释放数据和索引块、释放 inode bitmap 并设置 `valid_info=false`。

### 5.3 调整 busy 清除与 slk 释放顺序

在 `inode_create()` 初始化完成路径和 `inode_put()` 最后引用路径中，均改为持 `slk` 时先获取 `lk_inode_cache` 清除 `inode_busy[idx]`，再 `sleeplock_release(&ip->slk)`：

```c
/* inode_create() 初始化/写盘完成、valid_info=true 后 */
spinlock_acquire(&lk_inode_cache);
inode_busy[idx] = false;
spinlock_release(&lk_inode_cache);
sleeplock_release(&ip->slk);
```

```c
/* inode_put() 删除/失效完成之后 */
spinlock_acquire(&lk_inode_cache);
inode_busy[idx] = false;
spinlock_release(&lk_inode_cache);
sleeplock_release(&ip->slk);
```

这样等待者在成功获取并释放 `slk` 后看到的是已经清除 busy 的槽位；锁顺序仍为 `slk -> lk_inode_cache`，与 `inode_print()` 及已有路径一致，没有持自旋锁执行阻塞操作。

## 6. 验证结果

### 6.1 本地宿主定向并发验证（修复前后对比）

需要区分证据来源：这一项是**本地宿主 pthread 模拟**，使用实际 `inode.c` 源码配合 fake 内核桩（spinlock/sleeplock、bitmap、buffer 和 panic 桩）在 `/tmp/inode-race` 运行，不是 QEMU 官方测试。

- **修复前（`0e35948` 的 `inode.c`）**：线程 A 在 `inode_put()` 删除 inode 3 时，fake `bitmap_try_free_inode` 释放编号并进入 200ms 窗口；主线程 B 在窗口内调用 `inode_create()`，立即触发 `PANIC: inode_create: duplicate inode in cache`，退出码 2。
- **修复后（`4097cec` 的 `inode.c`）**：同一测试时序下，主线程 B 在 `deleting_ip->slk` 上等待删除完成；线程 A 清除 busy 并释放 `slk` 后，B 重新扫描并复用 inode 3，输出 `race_test: PASS waited_ms=200 alloc_calls=2 inode_num=3`，退出码 0。`alloc_calls=2` 表示整个测试只调用两次 `bitmap_alloc_inode()`（首次创建和等待后重建），没有在等待循环中重复申请编号。

### 6.2 QEMU 官方回归与功能验证

在完成修复后，使用最新提交 `4097cec` 的独立临时副本重新按 README 原文运行四组官方测试（每组 fresh `5,373,079,552` 字节磁盘镜像）：

- 测试 1：inode 创建/引用计数/删除与 bitmap 变化通过；
- 测试 2：小文件读写及大文件跨直接、一级、二级索引读写通过，输出 `size = 174940000`、`index_list = [1074..1083] [1084 2109] [3134]`、`read data: GHABCDEF`；
- 测试 3：目录项搜索、创建、删除通过；
- 测试 4：多层绝对路径、父目录解析与文件数据读取通过；
- 四组真实串口日志与修复前 `0e35948` 保存的 `docs/lab-8-test-logs/test-1.log`～`test-4.log` 逐字节一致；
- 自主测试 `self-test: ALL PASS`；
- `riscv64-linux-gnu-gcc` 使用项目 `-Wall -Werror` 等参数编译 `src/kernel/fs/inode.c` 通过。

上述 QEMU 回归是串行功能回归，用于确认修复没有破坏原有功能；并发窗口的核心证据来自前节的定向宿主模拟与控制时序，两类证据不能混同。

## 7. 实验反思

1. **串行功能测试覆盖不了并发状态转换**：官方测试 1～4 在单个执行流中按顺序完成 `put`、再创建或重新获取 inode，不会在 `inode_put()` 内部释放 bitmap 位后、清除 busy 前插入另一个 `inode_create()` 调用。因此“官方测试全通过”只能说明顺序功能正确，不能推出并发一致性正确。
2. **资源编号和缓存状态是两套生命周期**：inode bitmap 记录磁盘编号是否可用，`inode_cache` 的 `ref`/`valid_info`/`inode_busy` 记录内存槽位状态。任何一处先释放而另一处尚未完成转换，都可能让其他执行流看到“编号可用但缓存正在删除”的中间态；实现时必须明确谁拥有资源、何时可见、失败/等待时如何回收。
3. **等待要使用睡眠锁并保持锁顺序**：对删除中的槽位不能持有 `lk_inode_cache` 自旋等待，也不能简单删除 panic；正确做法是释放自旋锁、通过 `slk` 睡眠等待、唤醒后重新检查状态，并在唤醒前完成 busy 等共享状态更新，避免忙等、丢失唤醒和旧状态竞争。
4. **区分真正异常与可等待状态**：真正的活跃重复缓存仍应保留 panic 作为不变量检查，否则会掩盖更严重的缓存管理错误；修复不是放宽所有检查，而是把“正在删除”与“活跃重复”分类处理。
5. **审查 AI 代码要关注状态机和异常时序**：AI 生成实现能够快速完成数据结构和顺序逻辑，但容易出现“正常路径正确、边界状态遗漏”的问题。人工审查应沿着 `ref`、`inode_busy`、`valid_info` 和锁的所有权转换逐步检查，设计可控的并发窗口验证，而不是仅以官方测试通过或删除断言作为完成标准；本次修复没有修改前置 Spec、官方测试或已有断言，保留了原有接口及真实异常检查。
