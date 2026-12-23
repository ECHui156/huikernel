# Lab9 反思：进程文件描述符表耗尽时 `sys_open` 仍创建文件的副作用

## 1. 问题背景及关联的 D1 决策

本问题对应 Lab9 前置 Spec **D1（file、inode 与进程的资源关系）**。D1 已明确：fd 是进程 `open_file` 下标；`file_t` 是一次打开的运行时对象，`inode_t` 是共享文件身份与元数据；`open` 新建 file 并持有一个 inode 引用，`dup` 通过 `file_dup` 共享 file/offset，`close` 在最后一个 file 引用释放后调用 `inode_put`。D1 还规定：“open 或 dup 取得 file 引用后若无空闲 fd，调用 file_close 退回本次引用并返回 -1。”这正确处理了内存引用回收，但没有把“带 `OPEN_CREATE` 的打开失败不得留下持久化目录项/inode”写成明确的失败原子性条款。修复保留原决策含义并补上该边界，未事后改写 `前置Spec.md`。

## 2. 原有实现和错误现象

提交 `8ffe6ac` 中 `sys_open` 顺序为：

```c
file_t *file = file_open(path, open_mode);
if (file == NULL)
    return (uint64)-1;
uint32 fd = alloc_fd(file);
if (fd == (uint32)-1) {
    file_close(file);
    return (uint64)-1;
}
```

`file_open` 在带 `OPEN_CREATE` 且路径不存在时调用 `path_create_inode(path, INODE_TYPE_DATA, ...)` 创建磁盘 inode 和父目录项并返回新 file；若随后 `alloc_fd` 发现本进程 `open_file[N_OPEN_FILE_PER_PROC=10]` 已满返回 `(uint32)-1`，`sys_open` 只 `file_close(file)` 后返回失败。于是调用者看到失败，磁盘上却已存在 `/fd_full_test`。该结论由 `8ffe6ac` 源码与 `32bdf52` 差异确认；未伪造修复前运行日志。

## 3. 问题属于 Spec 决策遗漏还是 AI 代码实现质量问题

两者兼有，但主要属于 **AI 代码实现质量问题**。D1 已要求失败时退回本次 file 引用并保持资源归属清晰，AI 初始实现却把可能产生持久化副作用的 `file_open` 放在可能失败的本地 fd 槽分配之前，只回滚内存引用而忽略磁盘副作用；同时也暴露原 Spec 对失败原子性描述不够具体，只写了 `file_close` 退回引用，未显式禁止 CREATE 失败残留新文件。修复仍符合 D1 原意，仅把该要求作为实现细化记录在此，而非修改 D1 迁就旧实现。

## 4. 判断依据

依据实际源码与资源状态机：`8ffe6ac` 中 `alloc_fd` 失败后执行 `file_close(file)`；`file_close` 在 `file->ref` 归零时清空 file 槽并 `inode_put(file->ip)`。但 `path_create_inode` 创建的新普通文件 `nlink=1`，`inode_put` 仅在 `ref==0 && valid_info && nlink==0` 时才调用 `inode_delete` 删除 inode 和数据块，因此仅 `file_close` 不会删除磁盘 inode，更不会 `dentry_delete` 移除父目录项。

## 5. 原有执行顺序及资源副作用分析

原顺序为“复制路径/读取模式 → `file_open` → `alloc_fd`”。fd 表已满且带 `OPEN_CREATE` 时，`file_open` 先分配全局 file 槽、解析路径、创建 inode（`nlink=1`）与父目录项，再绑定 file 返回；接着 `alloc_fd` 扫描 10 槽全非空返回 `(uint32)-1`；`file_close` 只减 file 引用，目录项仍指向 inode，`nlink=1` 令其存活，系统出现“打开失败返错”与“文件已存在”的矛盾状态。

## 6. 为什么仅回滚 file 引用仍不能撤销已创建的目录项

`file_t` 生命周期与磁盘目录链接是两层资源：`file_close` 只释放打开引用；`inode_put` 在 `nlink>0` 时不删除 inode，即使强置 `nlink=0`，父目录 dentry 仍指向无效 inode，造成悬空目录项。若失败后用 `path_unlink` 回滚，又必须区分“本次新建”与“路径原已存在”的文件，贸然 unlink 会误删已有文件。因此不能在失败后盲目删除，应在任何路径解析/创建/磁盘修改前预检查 fd 槽。

## 7. 全局 `file_table` 耗尽与单进程 fd 表耗尽的区别

全局 `file_table` 容量 `N_FILE=128`，是所有进程共享的运行时 file 对象池；`7d9b052` 已使 `file_open` 先 `file_alloc()` 再解析/创建路径，全局槽满时在创建前返回 `NULL`。进程 fd 表容量 `N_OPEN_FILE_PER_PROC=10` 是 `proc_t.open_file[10]` 的私有下标空间；全局 `file_alloc` 成功不代表本进程有空闲 fd，因此 `file_open` 的全局预分配无法防止进程 fd 表耗尽副作用，需两层保护并存。

## 8. `find_free_fd` 预检查和原有失败回滚的修复方案

提交 `32bdf52` 在 `sysfunc.c` 增加只读扫描函数 `find_free_fd(proc_t *p)`，从 0 到 `N_OPEN_FILE_PER_PROC - 1` 返回最低空闲槽，满表返回 `(uint32)-1`，不修改文件表；`alloc_fd` 复用它写入 `p->open_file[fd]`；`sys_open` 在复制路径、读取 open_mode 后、调用 `file_open` 前执行：

```c
proc_t *p = myproc();
if (find_free_fd(p) == (uint32)-1)
    return (uint64)-1;
```

已满时直接失败，不进入路径解析、创建或磁盘写入；有空闲才调用 `file_open`，保留二次 `alloc_fd` 失败时 `file_close(file)` 回滚。预检查不持进程自旋锁或 `lk_file_table` 做路径/磁盘操作，`sys_dup` 的引用回滚机制不变。

## 9. 自主测试设计及真实验证结果

正式自主测试在基于 `32bdf52` 的独立临时副本新增用户态 `src/user/test_fd_full.c`（源码见 `tests/self-test.md`），验证：初始 `/fd_full_test` 不存在；连续 `sys_dup(STDOUT)` 恰好填满 fd 3～9 并检查无重复/越界；满表后连续 16 次 dup 均返回 `(uint32)-1`，已有 fd 仍可 fstat/写入；满表时 `OPEN_CREATE|OPEN_READ|OPEN_WRITE` 打开 `/fd_full_test` 返回失败；释放 fd 3 后只读打开仍失败，说明路径未被创建（结合源码预检查确认无创建副作用）；再次带 CREATE 打开成功复用 fd 3，写入 18 字节、lseek 回 0 后读回逐字节匹配且无自动 NUL、fstat size/offset 均为 18；清理文件和 dup fd 后再次 dup 返回 fd 3，stdout/stderr 正常。实际日志 `docs/lab-9-test-logs/self-test.log` 输出 15 条 `PASS`、`FD_FULL_TEST_PASS` 与 `test sucess`；四项官方测试随后回归通过。测试不能直接读取内核 `file.ref`，未把黑盒行为夸大为直接测量内部计数；测试可直接证明的是 fd 可重新分配、临时路径不可访问和标准流可用，不能直接证明内核引用计数、磁盘位图或所有内部资源均无泄漏。

## 10. 对后续 AI 辅助系统编程的经验总结

应先审查“检查/副作用/回滚”的顺序，把无持久化副作用的检查放在 `file_open` 等可能写磁盘的操作前，并让回滚覆盖每一层资源；Spec 对失败原子性要写明持久化边界；官方测试通过不代表边界正确，需辅以源码审查和资源耗尽自主测试；全局与进程级容量是两层保护，应复用 `find_free_fd` 且保留二次回滚，不改变接口或引入新锁顺序。

**附：D1～D3 与最终实现的一致性说明**：D1 的 fd/file/inode/nlink 生命周期及共享 offset 锁协议与最终实现一致，仅补充 CREATE 失败无持久化副作用的失败原子性细化；D2 的文件 link/unlink 语义、失败回滚和已打开引用保活一致，最终实现另按教师参考维护目录父子 `nlink`（新目录自身 1、每增删直接子目录父 +1/-1），原 D2 未规定该细节，属实现补充；D3 的新页表/trapframe 构造、helper 调用、唯一提交点与失败保留旧资源均与 `proc_exec` 一致，并额外加入入口页面 `V/U/X` 检查。原始 `前置Spec.md` 六处学生填写未改写。
