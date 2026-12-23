# 自主测试：进程文件描述符表耗尽时的失败回滚与资源复用验证

## 1. 测试名称

进程文件描述符表耗尽时的失败回滚与资源复用验证。

## 2. 关联的 Spec 决策

对应 Lab9 前置 Spec **D1：file、inode 与进程的资源关系**，重点验证以下约定：

- fd 是进程 `open_file` 表的下标；`file_t` 是一次打开形成的运行时对象；`inode_t` 是全局共享的文件身份与元数据。三者不是同一个对象。
- `open` 新建独立 `file` 并持有一个 inode 引用；`dup` 通过 `file_dup` 增加同一 `file` 引用而不重复增加 inode 引用；`close` 清空 fd 槽后调用 `file_close`，最后一个 `file` 引用释放时才 `inode_put`。
- “open 或 dup 取得 file 引用后若无空闲 fd，调用 `file_close` 退回本次引用并返回 -1。”
- 进程 `open_file` 表容量与全局 `file_table` 容量是两层独立限制：前者为每进程 `N_OPEN_FILE_PER_PROC = 10`，后者为全局 `N_FILE = 128`。
- 资源失败不应留下半初始化状态或磁盘创建副作用；清理后原有标准输入输出仍应可用。

## 3. 测试目的

在真实用户态程序中验证以下性质：

1. 确认进程文件描述符表的容量限制为 10 个槽位，标准 fd 0/1/2 已占用时通过 `sys_dup(STDOUT)` 只能获得 7 个新 fd（3～9），且无重复、无越界。
2. 验证 `sys_dup` 在进程 fd 表耗尽时每次都返回 `(uint32)-1`，原 fd 仍可正常使用，并且临时增加的文件引用被回滚。
3. 验证 `sys_open("/fd_full_test", OPEN_CREATE | OPEN_READ | OPEN_WRITE)` 在进程 fd 表耗尽时提前失败，不进入 `file_open` 创建文件；释放一个 fd 后以不带 `OPEN_CREATE` 的只读方式打开该路径仍然失败，确认没有留下创建副作用。
4. 验证释放 fd 后，后续 `sys_open` 与 `sys_dup` 都按从小到大顺序复用最低空闲 fd（本例为 3）。
5. 验证复用 fd 创建的文件可正常写入、`lseek` 回绕、读回并逐字节校验，`read` 不自动追加 NUL；清理文件与临时 fd 后，stdout/stderr 仍正常。

## 4. 测试背景及曾经发现的问题

### 4.1 两层 fd 表容量与三个资源层次

| 对象/计数 | 位置与定义 | 含义 |
|---|---|---|
| fd | 进程 `proc_t.open_file[N_OPEN_FILE_PER_PROC]` 的下标；`N_OPEN_FILE_PER_PROC = 10`（`src/kernel/proc/type.h`） | 进程内打开文件表的槽位编号；不跨进程共享 |
| 全局 `file_table` | `file_t file_table[N_FILE]`，`N_FILE = 128`（`src/kernel/fs/type.h`、`fs.c`） | 内核全局运行时 `file_t` 资源池，`file_alloc` 在 `lk_file_table` 下寻找 `ref == 0` 槽位 |
| `file.ref` | `file_t.ref`（`fs/type.h`），由 `lk_file_table` 保护 | 指向同一运行时 file 对象的引用数；独立 open 为 1，dup/fork 增加，最后一个 close 减至 0 时清空 file 槽并 `inode_put` |
| `inode.ref` | `inode_t.ref`（`fs/type.h`），由 `lk_inode_cache` 保护 | 内存 inode 缓存对象的引用数；`inode_get`/`inode_dup` 增加，`inode_put` 减少；归零时使 `valid_info=false` 并可复用缓存槽 |
| `nlink` | `inode_disk_t.nlink`（磁盘持久化元数据，由 inode 睡眠锁保护） | 磁盘目录链接数；硬链接 link 增加、unlink 减少；最后引用释放且 `nlink == 0` 时才在 `inode_put` 中删除 inode 和数据块 |

`fd`、`file.ref`、`inode.ref`、`nlink` 统计层次不同：关闭某个 fd 只释放该进程槽位上的一个 file 引用；`fork`/`dup` 共享的 file 仍可能被其他 fd 引用；真正删除磁盘文件需要目录链接 `nlink` 降为 0 且内存 inode 引用归零。

### 4.2 曾经发现的问题及修复差异

- **全局 `file_table` 耗尽（阶段 2 已修复）**：`file_open` 在解析路径和创建文件之前先调用 `file_alloc()` 预留全局 file 槽；若全局 128 个 file 槽均被占用，`file_open` 在 `path_to_inode`/`path_create_inode` 之前返回 `NULL`，避免耗尽时创建磁盘文件。
- **进程 `open_file` 表耗尽（提交 `32bdf52` 修复）**：提交 `8ffe6ac` 的 `sys_open` 顺序为 `file_open(path, open_mode) → alloc_fd(file)`，只有在 `alloc_fd` 失败后才 `file_close(file)`。当本进程 10 个 fd 槽位全部占用且打开模式包含 `OPEN_CREATE` 时，`file_open` 可能已经成功创建新 inode 和目录项；随后 `alloc_fd` 返回 `(uint32)-1`，虽然 `file_close` 回退了运行时文件引用，但磁盘上已经留下 `/fd_full_test`，产生创建副作用。
- **修复实现（`git diff 8ffe6ac..32bdf52 -- src/kernel/syscall/sysfunc.c`）**：
  1. 新增 `find_free_fd(proc_t *p)`，只扫描 `p->open_file[0..N_OPEN_FILE_PER_PROC-1]` 返回最低空闲槽位，不修改文件表；
  2. `alloc_fd(file)` 复用 `find_free_fd(myproc())`，仅在找到空闲槽时写入 `p->open_file[fd]`；
  3. `sys_open` 在复制路径、读取 open_mode 后、调用 `file_open` 之前检查 `find_free_fd(myproc()) == (uint32)-1`，已满则直接返回 `(uint64)-1`，不进行路径解析或文件系统创建；同时保留后续 `alloc_fd` 二次分配失败时的 `file_close(file)` 引用回滚；
  4. `sys_dup` 保持原有 `arg_fd → file_dup → alloc_fd` 顺序；若 `alloc_fd` 失败则 `file_close(new_file)` 撤销 `file_dup` 增加的引用，原 fd 不变。

## 5. 测试环境

| 项目 | 实际配置 |
|---|---|
| 代码基准提交 | `lab-9` 分支 `32bdf52`（`git archive HEAD` 解包到独立临时副本，正式仓库 `src/` 未修改） |
| 主机/交叉工具链 | `riscv64-linux-gnu-gcc 11.4.0`，默认 `common.mk` 中 `-Wall -Werror -O ...` 全部启用 |
| QEMU | `qemu-system-riscv64`，默认 Makefile 配置 `CPUNUM = 2`、`-m 128M`、VirtIO 块设备 |
| 磁盘镜像 | 每次 `make clean` 后重新构建生成的 fresh `target/mkfs/disk.img`（逻辑大小 5,373,079,552 字节） |
| 测试文件 | 临时副本新增 `src/user/test_fd_full.c`；临时修改副本 `src/user/initcode.c` 的 path 与 argv；正式仓库未保留测试文件 |
| 特殊说明 | `test_fd_full.elf` 含调试段时文件大小为 48760 字节，超过项目简化 `mkfs` 单文件直接索引 10 块（40960 字节）上限；临时副本在默认构建后仅对临时测试 ELF 执行 `riscv64-linux-gnu-strip --strip-all`（降为 12984 字节），再用项目自身 `target/mkfs/mkfs` 以全部测试 ELF 重建 fresh `disk.img`。内核与用户程序仍按默认 Makefile 完整 `-Werror` 构建，测试代码逻辑与段内容不变 |
| 执行命令 | `make -s clean`、`make -s build`（临时 strip + 重建镜像见第 9 节）、`make -s run`（pexpect 捕获纯串口输出） |

## 6. 测试原理

1. **fd 容量与顺序分配**：进程初始只继承标准 fd 0（stdin）、1（stdout）、2（stderr）。`sys_dup(STDOUT)` 通过 `file_dup` 增加同一 stdout `file_t` 的引用，再由 `alloc_fd` 从 0 开始寻找第一个空槽。7 次成功后槽位 3～9 填满，第 8 次及以后应返回 `(uint32)-1`，且返回值必须无重复并位于 0～9 范围。
2. **dup 失败的引用回滚**：`sys_dup` 先 `file_dup` 再 `alloc_fd`；满表时 `alloc_fd` 返回 `(uint32)-1`，`sys_dup` 调用 `file_close(new_file)` 抵消这次临时引用。用户态无法直接读取内核 `file.ref` 数值，因此测试通过“连续 16 次失败返回 -1”和“已有 fd 的 `fstat`/写入仍正常”验证黑盒行为；引用回滚路径结合源码静态核对说明。
3. **open 前置检查与无创建副作用**：在满表状态下调用带 `OPEN_CREATE` 的 `sys_open`。修复后的 `sys_open` 在 `file_open` 前调用 `find_free_fd` 发现无空槽并返回失败，因此不会进入路径解析与 `path_create_inode`；测试随后关闭最低 fd（3）腾出一个空槽，再用不含 `OPEN_CREATE` 的 `OPEN_READ` 打开同一路径，如果之前错误地创建了文件，这次应成功；实际应返回 `(uint32)-1`，证明文件不存在。
4. **最低空闲 fd 复用**：释放 fd 3 后，重新带 `OPEN_CREATE` 打开应复用最低空闲槽 3；测试写入固定消息 `Lab9 fd reuse test`（18 字节），`sys_lseek(fd, 0, LSEEK_SET)` 后读回 18 字节并逐字节核对；读前把读缓冲区填充为 `0xAA`，检查 `read` 仅写入 18 字节、不自动追加 NUL，且 `fstat` 的 `size` 与 `offset` 均为 18。
5. **清理与恢复**：关闭新文件、`sys_unlink("/fd_full_test")`、确认只读打开失败、关闭剩余 dup fd 后，再次 `sys_dup(STDOUT)` 应返回最低空闲 fd 3；stdout/stderr 的最终写入仍成功。`sys_exit(0)` 让 `initcode` 的 `wait` 回收成功并打印 `test sucess`。

`stderr` 设备实现会在每次写入前输出 `ERROR: ` 前缀，因此日志中的 `ERROR: stderr_ready` 与 `ERROR: stderr_final_ok` 是正常的标准错误设备演示，不是测试错误或内核 panic。

## 7. 测试步骤及预期结果

| 步骤 | 操作 | 预期结果 |
|---|---|---|
| 1 | 输出测试开始标志；以 `OPEN_READ` 打开不存在的 `/fd_full_test`；分别写 stdout 与 stderr | `FD_FULL_TEST_START argc=1`；只读打开返回 `(uint32)-1`；stdout/stderr 写入返回准确字节数并输出 `PASS initial_absent_and_stdio` |
| 2 | 循环 `sys_dup(STDOUT)` 直到失败，保存每次返回值并检查无重复、范围 `< 10` | 恰好获得 7 个 fd，依次为 3～9；`PASS fd_fill count=7 first=3 last=9` |
| 3 | 通过 `sys_fstat(STDOUT)` 与 `sys_fstat(fds[0])` 比较 inode 号与设备类型，并向 `fds[0]` 写入 | 两个 fd 共享同一 stdout inode 且类型为设备；写入长度正确；`PASS existing_fd_usable` |
| 4 | 满表时连续 16 次 `sys_dup(STDOUT)`，并再次 fstat 检查已有 fd | 16 次全部返回 `(uint32)-1`；已有 fd 仍可用；`PASS dup_full_fail count=16 existing_fd_ok` |
| 5 | 满表时调用 `sys_open("/fd_full_test", OPEN_CREATE\|OPEN_READ\|OPEN_WRITE)` | 返回 `(uint32)-1`；`PASS open_full_create_fail` |
| 6 | 关闭最低非标准 fd（3），记录释放值，再以 `OPEN_READ` 打开 `/fd_full_test` | `sys_close(3)==0` 输出 `PASS release_fd=3`；只读打开仍返回 `(uint32)-1`；`PASS open_without_create_still_fails` |
| 7 | 再次带 `OPEN_CREATE\|OPEN_READ\|OPEN_WRITE` 打开 `/fd_full_test` | 成功且返回 3（复用最低空闲 fd）；`PASS open_create_reused_fd=3` |
| 8 | 写入 `Lab9 fd reuse test`，`LSEEK_SET 0`，读入 32 字节缓冲区并逐字节比较，再 `fstat` | 写入返回 18；lseek 返回 0；读取返回 18 且内容完全匹配；缓冲区第 18 字节哨兵 `0xAA` 未被改写（无自动 NUL）；`size=18, offset=18`；输出对应 PASS |
| 9 | 关闭文件、unlink `/fd_full_test`、只读打开确认不存在；关闭其余 dup fd；再次 dup 并关闭；最后写入 stdout/stderr | 文件已删除；dup 返回 fd 3；stdout/stderr 写入成功；输出 `PASS cleanup_file_removed`、`PASS cleanup_dup_fds`、`PASS reuse_fd_after_cleanup=3`、`PASS stdout_stderr_recovered` |
| 10 | 输出 `FD_FULL_TEST_PASS` 并 `sys_exit(0)` | 子进程退出状态 0，`initcode` 父进程 `wait` 返回目标 pid 并输出 `======== test sucess ========` |

## 8. 完整测试程序源码

以下为临时副本中实际编译并运行的 `src/user/test_fd_full.c` 完整源码（正式仓库未保留）：

```c
#include "help.h"

static const char test_path[] = "/fd_full_test";
static const char test_msg[] = "Lab9 fd reuse test";

/* 输出失败步骤、预期值和实际值后以退出码 1 结束 */
static void fail_step(const char *step, int expected, int actual)
{
    fprintf(STDERR, "FD_FULL_TEST_FAIL step=%s expected=%d actual=%d\n",
            step, expected, actual);
    fprintf(STDOUT, "FD_FULL_TEST_FAIL step=%s expected=%d actual=%d\n",
            step, expected, actual);
    sys_exit(1);
}

void main(int argc, char *argv[])
{
    uint32 fds[10];
    uint32 fd, r, i;
    int n = 0;
    uint32 released_fd;
    file_stat_t stat1, stat3;
    char read_buf[32];

    fprintf(STDOUT, "FD_FULL_TEST_START argc=%d\n", argc);

    /* 1. 初始状态：目标文件不存在，stdout/stderr 可写 */
    r = sys_open((char *)test_path, OPEN_READ);
    if (r != (uint32)-1)
        fail_step("initial_path_absent", -1, (int)r);
    r = sys_write(STDOUT, sizeof("stdout_ready\n") - 1, (void *)"stdout_ready\n");
    if (r != sizeof("stdout_ready\n") - 1)
        fail_step("stdout_ready", (int)(sizeof("stdout_ready\n") - 1), (int)r);
    r = sys_write(STDERR, sizeof("stderr_ready\n") - 1, (void *)"stderr_ready\n");
    if (r != sizeof("stderr_ready\n") - 1)
        fail_step("stderr_ready", (int)(sizeof("stderr_ready\n") - 1), (int)r);
    fprintf(STDOUT, "PASS initial_absent_and_stdio\n");

    /* 2. 填满进程 fd 表：N_OPEN_FILE_PER_PROC=10，标准 fd 占 0..2 */
    for (;;) {
        fd = sys_dup(STDOUT);
        if (fd == (uint32)-1)
            break;
        if (fd >= 10 || n >= 10)
            fail_step("fd_fill_range", 0, (int)fd);
        for (int j = 0; j < n; j++) {
            if (fds[j] == fd)
                fail_step("fd_fill_duplicate", 0, (int)fd);
        }
        fds[n++] = fd;
    }
    if (n != 7)
        fail_step("fd_fill_count", 7, n);
    for (i = 0; i < (uint32)n; i++) {
        if (fds[i] != 3 + i)
            fail_step("fd_fill_sequence", (int)(3 + i), (int)fds[i]);
    }
    fprintf(STDOUT, "PASS fd_fill count=%d first=%d last=%d\n",
            n, (int)fds[0], (int)fds[n - 1]);

    /* 已有 fd 仍可用：dup 得到的不同 fd 共享 stdout 对应 inode */
    if (sys_fstat(STDOUT, &stat1) != 0 || sys_fstat(fds[0], &stat3) != 0)
        fail_step("existing_fd_fstat", 0, -1);
    if (stat1.inode_num != stat3.inode_num || stat1.type != TYPE_DIVICE)
        fail_step("existing_fd_same_inode", (int)stat1.inode_num,
                  (int)stat3.inode_num);
    r = sys_write(fds[0], sizeof("fd_usable_ok\n") - 1, (void *)"fd_usable_ok\n");
    if (r != sizeof("fd_usable_ok\n") - 1)
        fail_step("existing_fd_write", (int)(sizeof("fd_usable_ok\n") - 1), (int)r);
    fprintf(STDOUT, "PASS existing_fd_usable\n");

    /* 3. fd 已满时连续 16 次 sys_dup 均失败，已有 fd 不受影响 */
    for (i = 0; i < 16; i++) {
        fd = sys_dup(STDOUT);
        if (fd != (uint32)-1)
            fail_step("dup_when_full", -1, (int)fd);
    }
    if (sys_fstat(fds[n - 1], &stat3) != 0 ||
        stat3.inode_num != stat1.inode_num)
        fail_step("dup_full_keeps_existing", (int)stat1.inode_num,
                  (int)stat3.inode_num);
    fprintf(STDOUT, "PASS dup_full_fail count=16 existing_fd_ok\n");

    /* 4. fd 满时带 CREATE 的 open 必须失败且不创建文件 */
    r = sys_open((char *)test_path, OPEN_CREATE | OPEN_READ | OPEN_WRITE);
    if (r != (uint32)-1)
        fail_step("open_full_create", -1, (int)r);
    fprintf(STDOUT, "PASS open_full_create_fail\n");

    if (sys_close(fds[0]) != 0)
        fail_step("close_release_lowest", 0, -1);
    released_fd = fds[0];
    fds[0] = (uint32)-1;
    fprintf(STDOUT, "PASS release_fd=%d\n", (int)released_fd);

    r = sys_open((char *)test_path, OPEN_READ);
    if (r != (uint32)-1)
        fail_step("open_no_create_after_full", -1, (int)r);
    fprintf(STDOUT, "PASS open_without_create_still_fails\n");

    /* 5. 复用最低空闲 fd 创建文件，并验证写入、lseek、读回内容 */
    fd = sys_open((char *)test_path, OPEN_CREATE | OPEN_READ | OPEN_WRITE);
    if (fd != released_fd)
        fail_step("open_create_reuse_fd", (int)released_fd, (int)fd);
    fprintf(STDOUT, "PASS open_create_reused_fd=%d\n", (int)fd);

    uint32 msg_len = sizeof(test_msg) - 1;
    r = sys_write(fd, msg_len, (void *)test_msg);
    if (r != msg_len)
        fail_step("write_len", (int)msg_len, (int)r);
    fprintf(STDOUT, "PASS write_len=%d\n", (int)r);

    r = sys_lseek(fd, 0, LSEEK_SET);
    if (r != 0)
        fail_step("lseek_zero", 0, (int)r);
    fprintf(STDOUT, "PASS lseek_zero=0\n");

    for (i = 0; i < sizeof(read_buf); i++)
        read_buf[i] = (char)0xAA;
    r = sys_read(fd, sizeof(read_buf), read_buf);
    if (r != msg_len)
        fail_step("read_len", (int)msg_len, (int)r);
    for (i = 0; i < msg_len; i++) {
        if ((uint8)read_buf[i] != (uint8)test_msg[i])
            fail_step("read_content", (int)(uint8)test_msg[i],
                      (int)(uint8)read_buf[i]);
    }
    if ((uint8)read_buf[msg_len] != (uint8)0xAA)
        fail_step("read_no_auto_nul", 0xAA, (int)(uint8)read_buf[msg_len]);
    if (sys_fstat(fd, &stat3) != 0 || stat3.size != msg_len ||
        stat3.offset != msg_len)
        fail_step("fstat_after_read", (int)msg_len, (int)stat3.size);
    fprintf(STDOUT, "PASS read_len=%d_content_match\n", (int)r);

    /* 6. 清理文件、临时 fd 并验证最低空闲 fd 与标准流恢复 */
    if (sys_close(fd) != 0)
        fail_step("close_created_file", 0, -1);
    if (sys_unlink((char *)test_path) != 0)
        fail_step("unlink_created_file", 0, -1);
    r = sys_open((char *)test_path, OPEN_READ);
    if (r != (uint32)-1)
        fail_step("path_absent_after_unlink", -1, (int)r);
    fprintf(STDOUT, "PASS cleanup_file_removed\n");

    for (i = 1; i < (uint32)n; i++) {
        if (fds[i] != (uint32)-1) {
            if (sys_close(fds[i]) != 0)
                fail_step("close_dup_fd", 0, -1);
            fds[i] = (uint32)-1;
        }
    }
    fprintf(STDOUT, "PASS cleanup_dup_fds\n");

    fd = sys_dup(STDOUT);
    if (fd != 3)
        fail_step("dup_after_cleanup_fd", 3, (int)fd);
    if (sys_close(fd) != 0)
        fail_step("close_reuse_check_fd", 0, -1);
    fprintf(STDOUT, "PASS reuse_fd_after_cleanup=%d\n", (int)fd);

    r = sys_write(STDOUT, sizeof("stdout_final_ok\n") - 1, (void *)"stdout_final_ok\n");
    if (r != sizeof("stdout_final_ok\n") - 1)
        fail_step("stdout_final", (int)(sizeof("stdout_final_ok\n") - 1), (int)r);
    r = sys_write(STDERR, sizeof("stderr_final_ok\n") - 1, (void *)"stderr_final_ok\n");
    if (r != sizeof("stderr_final_ok\n") - 1)
        fail_step("stderr_final", (int)(sizeof("stderr_final_ok\n") - 1), (int)r);
    fprintf(STDOUT, "PASS stdout_stderr_recovered\n");

    fprintf(STDOUT, "FD_FULL_TEST_PASS\n");
    sys_exit(0);
}
```

## 9. 临时 initcode.c 切换方法与复现命令

正式仓库的 `src/user/initcode.c` 保持不变；仅在独立临时副本中修改其 path/argv 为 `./test_fd_full` 对应参数（同时移除未使用的 arg1～arg3 以避免 `-Werror`）：

```c
	char path[] = "./test_fd_full";
	char arg0[] = "test_fd_full";
	char *argv[] = {arg0, 0};
```

复现步骤（全部临时操作位于 `/tmp` 下临时副本，不修改正式仓库）：

```bash
TMP=$(mktemp -d /tmp/huikernel-lab9-selftest.XXXXXX)
git archive HEAD | tar -xf - -C "$TMP"   # 基线 32bdf52

# 1. 在临时副本写入 src/user/test_fd_full.c（源码见第 8 节）
# 2. 按上述片段修改临时副本 src/user/initcode.c 的 path/argv

cd "$TMP"
make -s clean
make -s build                            # 默认工具链、完整 -Werror、CPUNUM=2

# 3. 项目 mkfs 直接索引单文件上限为 10 块（40960 字节），
#    test_fd_full.elf 含调试段超过该上限；仅在临时副本 strip 临时测试 ELF，
#    再用项目自身 mkfs 以全部测试 ELF 重新生成全新 disk.img：
riscv64-linux-gnu-strip --strip-all target/user/test_fd_full.elf
target/mkfs/mkfs target/mkfs/disk.img \
    target/user/test_1.elf target/user/test_2.elf \
    target/user/test_3.elf target/user/test_4.elf \
    target/user/test_fd_full.elf

make -s run                              # 默认双核 QEMU，等待 test sucess 后退出
```

实际运行使用 pexpect 驱动 `make -s run`，等待 `test sucess` 后发送 `Ctrl-A x` 退出 QEMU，并从原始 pty 输出中提取 `cpu 0 is booting!` 至 `======== test sucess ========` 的纯 QEMU 串口日志保存为 `docs/lab-9-test-logs/self-test.log`。构建日志 `/tmp/lab9_selftest_build.log`、mkfs 日志 `/tmp/lab9_selftest_mkfs.log` 与原始运行日志 `/tmp/lab9_selftest_raw_run.log` 分别保存。

## 10. 实际运行结果

`docs/lab-9-test-logs/self-test.log` 保存的完整真实串口输出如下：

```text
cpu 0 is booting!
cpu 1 is booting!

disk layout information:
1. super block:  block[0]
2. inode bitmap: block[1 - 2]
3. inode region: block[3 - 1026]
4. data bitmap:  block[1027 - 1066]
5. data region:  block[1067 - 1311786]
block size = 4096 Byte, total size = 5124 MB, total inode = 65536

run ./test_fd_full test_fd_full

======== test start  ========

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

实际运行中未出现 panic、assert、test fail 或非预期退出；`ERROR: stderr_ready` 与 `ERROR: stderr_final_ok` 为 `/dev/stderr` 设备层的固定前缀，属于正常输出。最终子进程打印 `FD_FULL_TEST_PASS` 并以 0 退出，`initcode` 的 `wait` 成功回收并显示 `======== test sucess ========`。

## 11. 测试截图

![自主测试截图](self-test.png)

## 12. 预期结果与实际结果对照表

| 检查项 | 预期结果 | 实际结果 | 结论 |
|---|---|---|---|
| 初始 `/fd_full_test` 不存在 | 只读打开返回 `(uint32)-1` | `PASS initial_absent_and_stdio` | 通过 |
| stdout/stderr 初始可用 | 写入返回正确长度，stderr 带 `ERROR: ` 前缀 | `stdout_ready`、`ERROR: stderr_ready`、`PASS initial_absent_and_stdio` | 通过 |
| fd 表填满 | 依次获得 7 个新 fd，值为 3～9，无重复越界 | `PASS fd_fill count=7 first=3 last=9` | 通过 |
| 已有 dup fd 可用 | fstat 与 fd1 同 inode、设备类型，写入成功 | `fd_usable_ok`、`PASS existing_fd_usable` | 通过 |
| 满表时继续 dup | 连续 16 次均返回 `(uint32)-1`，已有 fd 正常 | `PASS dup_full_fail count=16 existing_fd_ok` | 通过 |
| 满表时 open CREATE | 返回 `(uint32)-1` | `PASS open_full_create_fail` | 通过 |
| 释放最低非标准 fd | `sys_close(3)==0`，释放值为 3 | `PASS release_fd=3` | 通过 |
| 失败 CREATE 无创建副作用 | 释放 fd 后只读打开 `/fd_full_test` 仍返回 `(uint32)-1` | `PASS open_without_create_still_fails` | 通过 |
| 再次 CREATE 复用 fd | 成功并返回最低空闲 fd 3 | `PASS open_create_reused_fd=3` | 通过 |
| 文件写入/lseek/读回 | 写 18 字节、lseek 返回 0、读回 18 字节内容一致、无自动 NUL、size/offset 均为 18 | `PASS write_len=18`、`PASS lseek_zero=0`、`PASS read_len=18_content_match` | 通过 |
| 文件清理与路径移除 | close 与 unlink 成功，只读打开确认不存在 | `PASS cleanup_file_removed` | 通过 |
| 临时 fd 清理与复用 | 关闭全部 dup fd 后再次 dup 返回 3 | `PASS cleanup_dup_fds`、`PASS reuse_fd_after_cleanup=3` | 通过 |
| stdout/stderr 恢复 | 最终写入均成功并返回正确长度 | `stdout_final_ok`、`ERROR: stderr_final_ok`、`PASS stdout_stderr_recovered` | 通过 |
| 子进程退出与 wait | 输出 `FD_FULL_TEST_PASS`、退出码 0、父进程 wait 显示成功横幅 | `FD_FULL_TEST_PASS`、`======== test sucess ========` | 通过 |

## 13. 结果分析及测试局限性

### 结果分析

- **fd 表容量与顺序**：进程只继承 fd 0/1/2，7 次 `sys_dup(STDOUT)` 返回 3～9 且无重复，下一次开始返回 `(uint32)-1`，符合 `N_OPEN_FILE_PER_PROC = 10` 的容量限制及 `alloc_fd` 从低到高寻找空闲槽的实现。
- **dup 失败回滚**：满表后连续 16 次 `sys_dup` 全部返回 `(uint32)-1`，同时通过 `fstat` 比较得到已有 fd 的 inode 号保持一致、写入仍成功。源码中 `sys_dup` 在 `alloc_fd` 失败时调用 `file_close(new_file)`，抵消了此前 `file_dup(file)` 增加的 `file.ref`；由于用户态不能读取内核 `file_t.ref` 字段，本测试没有直接测量引用计数值，只能以已有 fd 的 inode 号与写入行为不变这一黑盒结果，结合源码回滚路径进行说明。
- **open 前置检查和创建副作用修复**：满表状态下带 `OPEN_CREATE` 的 `sys_open` 返回 `(uint32)-1`；释放 fd3 后以只读模式打开 `/fd_full_test` 仍然返回 `(uint32)-1`，说明失败的 CREATE 调用没有留下可访问的路径；结合修复后 `find_free_fd` 在 `file_open` 前返回失败的源码，可确认未进入路径创建流程。对比提交 `8ffe6ac` 与 `32bdf52`，修复前 `sys_open` 先调用可能创建文件的 `file_open` 再调用 `alloc_fd`，满表失败时文件已存在；修复后新增 `find_free_fd` 预检查并在调用 `file_open` 前返回失败，从而消除创建副作用。全局 `file_table` 耗尽则是另一层资源限制：`file_open` 先 `file_alloc()` 预留全局 128 个 file 槽，若全局槽位耗尽会在 `path_to_inode`/`path_create_inode` 之前返回 `NULL`，两层保护均保留。
- **fd 复用与文件读写**：释放 fd3 后，带 CREATE 的 open 返回 3；写入 18 字节后 `sys_lseek` 回到 0，`sys_read` 返回 18 且逐字节匹配，缓冲区第 18 字节仍为 `0xAA` 证明 read 不自动补 NUL；`fstat` 的 size/offset 均为 18，说明正常文件路径与共享 file offset 协议工作正常。
- **可观察的资源清理与恢复**：关闭新文件并 unlink 后，只读打开 `/fd_full_test` 返回 `(uint32)-1`，说明该路径已不可访问；关闭所有 dup fd 后再次 `sys_dup(STDOUT)` 返回最低空闲 fd3，说明进程 fd 槽可以重新分配；stdout/stderr 最终写入成功，说明标准流仍可正常使用。以上结论仅限用户态可观察行为，不能直接证明内核 `file.ref`、`inode.ref`、`nlink` 终值、磁盘 inode/data 位图或所有内部资源均无泄漏。

### 测试局限性

- 本测试是用户态黑盒验证，无法直接读取内核 `file.ref`、`inode.ref` 或 `nlink` 内部字段，也无法读取磁盘 inode/data 位图或枚举全部内核资源；`sys_dup` 失败回滚的引用计数行为主要依据源码路径（`file_dup → alloc_fd 失败 → file_close`）及已有 fd 仍可用的行为推导，不宣称已直接测量 `file.ref` 数值，也不宣称已直接证明所有内部资源无泄漏。
- 本测试不使用 `fork` 在多进程间共享 file，也不并发耗尽全局 `N_FILE = 128` 的 `file_table`；全局文件表耗尽保护与 fork 引用继承由其他阶段的内核级测试及官方测试覆盖，本自主测试聚焦单进程 `N_OPEN_FILE_PER_PROC = 10` 的 fd 表耗尽。
- 测试预期标准 fd 恰好为 0、1、2；当前 `initcode` 与 fork/exec 生命周期确实只继承这三个 fd，若未来标准流数量变化，测试中的 7 个新 fd 与起始编号 3 的预期需要同步调整。
- 临时构建中因项目 `mkfs` 单文件直接索引上限（10 块，40KB），对临时测试 ELF 执行了 strip 去除调试段后再重建镜像；这不改变测试代码、编译告警检查、内核镜像或 QEMU 行为，但复现时需按第 9 节步骤执行。
- 测试依赖 fresh 磁盘镜像中根目录不存在 `/fd_full_test`；若复用旧磁盘镜像，初始不存在检查可能失败。

## 14. 测试结论

自主测试全部通过（`FD_FULL_TEST_PASS`，日志最终显示 `======== test sucess ========`）。在本次覆盖的进程 fd 表耗尽、`sys_dup` 连续失败、`sys_open(..., OPEN_CREATE)` 提前失败无创建副作用、最低 fd 复用、文件写入/lseek/读回校验、临时文件与 fd 清理以及标准流恢复等场景中，实际行为均符合前置 Spec D1 对 file/inode/进程资源关系及失败回滚的约定；`sys_dup` 失败路径的 `file.ref` 回滚通过源码核对与行为测试相互印证，未直接读取内核内部引用计数字段。测试直接证明的是用户态可观察的 fd 复用、路径不可访问和标准流可用，内核引用计数、磁盘位图及所有内部资源是否无泄漏需结合源码审查或内核级检查另行验证。
