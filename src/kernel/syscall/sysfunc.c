/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab5 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/syscall/sysfunc.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-12-20  合入 Lab5/Lab6 骨架，实现 brk/mmap/munmap 与进程、时钟系统调用。
 *   2026-12-21  实现 Lab6 进程与时钟系统调用，合入 Lab7 骨架。
 *   2026-12-22  实现 Lab7 buffer/bitmap 测试接口与失败传播，修复用户栈拷贝与失败路径。
 *   2026-12-23  合入 Lab9 骨架，实现 exec、文件、目录、设备系统调用与用户地址检查，补充入口权限、fd 表耗尽及 nlink 边界修复。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "mod.h"
#include "../proc/method.h"

extern super_block_t sb;

/*
    用户堆空间伸缩
    uint64 new_heap_top (如果是0, 代表查询当前堆顶位置)
    成功返回new_heap_top, 失败返回-1
*/
uint64 sys_brk()
{
    proc_t *p = myproc();
    uint64 new_heap_top;
    arg_uint64(0, &new_heap_top);

    if (new_heap_top == 0)
        return p->heap_top;

    if (new_heap_top < p->heap_base || new_heap_top > MMAP_BEGIN)
        return (uint64)-1;

    uint64 old_heap_top = p->heap_top;
    if (new_heap_top == old_heap_top)
        return old_heap_top;

    if (new_heap_top > old_heap_top)
    {
        uint64 diff = new_heap_top - old_heap_top;
        if (diff > 0xfffffffful)
            return (uint64)-1;
        uint64 ret = uvm_heap_grow(p->pgtbl, old_heap_top, (uint32)diff, PTE_R | PTE_W);
        if (ret == (uint64)-1)
            return (uint64)-1;
        p->heap_top = ret;
        return ret;
    }
    else
    {
        uint64 diff = old_heap_top - new_heap_top;
        if (diff > 0xfffffffful)
            return (uint64)-1;
        uint64 ret = uvm_heap_ungrow(p->pgtbl, old_heap_top, (uint32)diff);
        if (ret == (uint64)-1)
            return (uint64)-1;
        p->heap_top = ret;
        return ret;
    }
}

/*
    增加一段内存映射
    uint64 start 起始地址
    uint32 len   范围 (字节,需检查是否是page-aligned)
    成功返回映射空间的起始地址, 失败返回-1
*/
uint64 sys_mmap()
{
    proc_t *p = myproc();
    uint64 start;
    uint32 len;
    arg_uint64(0, &start);
    arg_uint32(1, &len);

    if (len == 0 || len % PGSIZE != 0)
        return (uint64)-1;

    if (start == 0)
    {
        if ((uint64)len > MMAP_END - MMAP_BEGIN)
            return (uint64)-1;
    }
    else
    {
        if (start % PGSIZE != 0 || start < MMAP_BEGIN || start >= MMAP_END ||
            (uint64)len > MMAP_END - start)
            return (uint64)-1;

        uint64 end = start + len;
        for (mmap_region_t *tmp = p->mmap; tmp != NULL; tmp = tmp->next)
        {
            uint64 tmp_end = tmp->begin + (uint64)tmp->npages * PGSIZE;
            if (start < tmp_end && tmp->begin < end)
                return (uint64)-1;
        }
    }

    return uvm_mmap(start, len / PGSIZE, PTE_R | PTE_W);
}

/*
    解除一段内存映射
    uint64 start 起始地址
    uint32 len   范围 (字节, 需检查是否是page-aligned)
    成功返回0 失败返回-1
*/
uint64 sys_munmap()
{
    proc_t *p = myproc();
    uint64 start;
    uint32 len;
    arg_uint64(0, &start);
    arg_uint32(1, &len);

    if (len == 0 || len % PGSIZE != 0 || start % PGSIZE != 0 ||
        start < MMAP_BEGIN || start >= MMAP_END ||
        (uint64)len > MMAP_END - start)
        return (uint64)-1;

    uint64 end = start + len;
    bool covered = false;
    for (mmap_region_t *tmp = p->mmap; tmp != NULL; tmp = tmp->next)
    {
        uint64 tmp_end = tmp->begin + (uint64)tmp->npages * PGSIZE;
        if (tmp->begin <= start && end <= tmp_end)
        {
            covered = true;
            break;
        }
    }
    if (!covered)
        return (uint64)-1;

    uvm_munmap(start, len / PGSIZE);
    return 0;
}

/*
    进程复制
    返回子进程的pid
*/
uint64 sys_fork()
{
    int pid = proc_fork();
    return (uint64)pid;
}

/*
    等待子进程退出
    uint64 addr_exit_state
*/
uint64 sys_wait()
{
    uint64 addr;
    arg_uint64(0, &addr);
    int pid = proc_wait(addr);
    return (uint64)pid;
}

/*
    进程退出
    int exit_code
    不返回
*/
uint64 sys_exit()
{
    uint32 exit_code;
    arg_uint32(0, &exit_code);
    proc_exit((int)exit_code);
    return 0;
}

/*
    让进程睡眠一段时间
    uint64 ntick (1个tick大约0.1秒)
    成功返回0
*/
uint64 sys_sleep()
{
    uint64 ntick;
    arg_uint64(0, &ntick);
    timer_wait(ntick);
    return 0;
}

/*
    返回当前进程的pid
*/
uint64 sys_getpid()
{
    return (uint64)myproc()->pid;
}

/* 检查用户地址区间是否已映射且满足指定权限, 避免复制函数对非法地址 assert */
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

/* 检查用户地址区间是否已映射且可读 */
static bool user_range_readable(pgtbl_t pgtbl, uint64 addr, uint64 len)
{
    return user_range_accessible(pgtbl, addr, len, PTE_R);
}

/* 从旧用户页表复制容量内有 NUL 的有界字符串 */
static bool copy_user_string(pgtbl_t pgtbl, uint64 uaddr, char *dst, uint32 cap)
{
    if (pgtbl == NULL || dst == NULL || cap == 0 || uaddr == 0)
        return false;

    memset(dst, 0, cap);
    for (uint32 i = 0; i < cap; i++) {
        uint64 addr = uaddr + i;
        if (addr < uaddr || !user_range_readable(pgtbl, addr, 1))
            return false;
        uvm_copyin(pgtbl, (uint64)&dst[i], addr, 1);
        if (dst[i] == '\0')
            return true;
    }
    return false;
}

/* 从旧用户页表读取一个 uint64 指针 */
static bool copy_user_u64(pgtbl_t pgtbl, uint64 uaddr, uint64 *out)
{
    if (out == NULL || !user_range_readable(pgtbl, uaddr, sizeof(uint64)))
        return false;

    uint64 val = 0;
    uvm_copyin(pgtbl, (uint64)&val, uaddr, (uint32)sizeof(val));
    *out = val;
    return true;
}

/* 将第 n 个字符串参数有界复制到内核缓冲区 */
static bool copy_user_arg_string(int n, char *dst, uint32 cap)
{
    proc_t *p = myproc();
    if (p == NULL || p->pgtbl == NULL)
        return false;
    uint64 uaddr;
    arg_uint64(n, &uaddr);
    return copy_user_string(p->pgtbl, uaddr, dst, cap);
}

/*
    执行ELF文件以替换当前进程的内容
    char *path
    char **argv
    成功返回argc, 失败返回-1
*/
uint64 sys_exec()
{
    proc_t *p = myproc();
    pgtbl_t pgtbl = p->pgtbl;
    uint64 path_addr, argv_addr;
    arg_uint64(0, &path_addr);
    arg_uint64(1, &argv_addr);

    if (path_addr == 0 || argv_addr == 0)
        return (uint64)-1;

    char path[STR_MAXLEN + 1];
    if (!copy_user_string(pgtbl, path_addr, path, sizeof(path)))
        return (uint64)-1;

    char *argbuf = (char *)pmem_alloc(true);
    char *kargv[ELF_MAXARGS + 1];
    memset(kargv, 0, sizeof(kargv));
    int argc = 0;
    bool ok = true;

    for (int i = 0; i < ELF_MAXARGS; i++) {
        uint64 arg_ptr;
        uint64 elem_addr = argv_addr + (uint64)i * sizeof(uint64);
        if (!copy_user_u64(pgtbl, elem_addr, &arg_ptr)) {
            ok = false;
            break;
        }
        if (arg_ptr == 0) {
            argc = i;
            break;
        }
        char *slot = argbuf + i * ELF_MAXARG_LEN;
        if (!copy_user_string(pgtbl, arg_ptr, slot, ELF_MAXARG_LEN)) {
            ok = false;
            break;
        }
        kargv[i] = slot;
        argc = i + 1;
    }

    if (ok && argc == ELF_MAXARGS) {
        uint64 terminator = 0;
        uint64 elem_addr = argv_addr + (uint64)ELF_MAXARGS * sizeof(uint64);
        if (!copy_user_u64(pgtbl, elem_addr, &terminator) || terminator != 0)
            ok = false;
    }

    if (!ok) {
        pmem_free((uint64)argbuf, true);
        return (uint64)-1;
    }
    kargv[argc] = NULL;

    int ret = proc_exec(path, kargv);
    pmem_free((uint64)argbuf, true);
    return ret < 0 ? (uint64)-1 : (uint64)ret;
}

/* 查找进程 fd 表中的最低空闲槽位, 不修改文件表 */
static uint32 find_free_fd(proc_t *p)
{
    if (p == NULL)
        return (uint32)-1;

    for (uint32 i = 0; i < N_OPEN_FILE_PER_PROC; i++) {
        if (p->open_file[i] == NULL)
            return i;
    }
    return (uint32)-1;
}

/* 构建fd->file的映射, 返回fd */
static uint32 alloc_fd(file_t *file)
{
    proc_t *p = myproc();

    if (p == NULL || file == NULL)
        return (uint32)-1;

    uint32 fd = find_free_fd(p);
    if (fd != (uint32)-1)
        p->open_file[fd] = file;
    return fd;
}

/*
    打开或创建文件
    char *path
    uint32 open_mode
    成功返回fd, 失败返回-1
*/
uint64 sys_open()
{
    uint32 open_mode;
    char path[STR_MAXLEN + 1];

    if (!copy_user_arg_string(0, path, (uint32)sizeof(path)))
        return (uint64)-1;
    arg_uint32(1, &open_mode);

    proc_t *p = myproc();
    if (find_free_fd(p) == (uint32)-1)
        return (uint64)-1;

    file_t *file = file_open(path, open_mode);
    if (file == NULL)
        return (uint64)-1;

    uint32 fd = alloc_fd(file);
    if (fd == (uint32)-1) {
        file_close(file);
        return (uint64)-1;
    }
    return (uint64)fd;
}

/*
    关闭文件
    uint32 fd
    成功返回0, 失败返回-1
*/
uint64 sys_close()
{
    uint32 fd;
    file_t *file = NULL;

    if (arg_fd(0, &fd, &file) < 0)
        return (uint64)-1;

    proc_t *p = myproc();
    if (p == NULL || fd >= N_OPEN_FILE_PER_PROC)
        return (uint64)-1;
    p->open_file[fd] = NULL;
    file_close(file);
    return 0;
}

/*
    读取文件内容
    uint32 fd
    uint32 len
    uint64 addr
    成功返回读到的字节数, 失败返回0
*/
uint64 sys_read()
{
    file_t *file = NULL;
    uint32 len;
    uint64 addr;

    arg_uint32(1, &len);
    if (len == 0)
        return 0;
    if (arg_fd(0, NULL, &file) < 0)
        return 0;
    arg_uint64(2, &addr);

    proc_t *p = myproc();
    if (p == NULL || p->pgtbl == NULL ||
        !user_range_accessible(p->pgtbl, addr, len, PTE_W))
        return 0;
    return (uint64)file_read(file, len, addr, true);
}

/*
    写入文件内容
    uint32 fd
    uint32 len
    uint64 addr
    成功返回写入的字节数, 失败返回0
*/
uint64 sys_write()
{
    file_t *file = NULL;
    uint32 len;
    uint64 addr;

    arg_uint32(1, &len);
    if (len == 0)
        return 0;
    if (arg_fd(0, NULL, &file) < 0)
        return 0;
    arg_uint64(2, &addr);

    proc_t *p = myproc();
    if (p == NULL || p->pgtbl == NULL ||
        !user_range_accessible(p->pgtbl, addr, len, PTE_R))
        return 0;
    return (uint64)file_write(file, len, addr, true);
}

/*
    调整读写指针位置
    uint32 fd
    uint32 offset
    uint32 flag
    成功返回新的偏移量, 失败返回-1
*/
uint64 sys_lseek()
{
    file_t *file = NULL;
    uint32 offset, flag;

    if (arg_fd(0, NULL, &file) < 0)
        return (uint64)-1;
    arg_uint32(1, &offset);
    arg_uint32(2, &flag);

    uint32 ret = file_lseek(file, offset, flag);
    if (ret == (uint32)-1)
        return (uint64)-1;
    return (uint64)ret;
}

/*
    复制文件控制权
    uinr32 fd
    成功返回new_fd, 失败返回-1
*/
uint64 sys_dup()
{
    file_t *file = NULL;
    if (arg_fd(0, NULL, &file) < 0)
        return (uint64)-1;

    file_t *new_file = file_dup(file);
    if (new_file == NULL)
        return (uint64)-1;

    uint32 new_fd = alloc_fd(new_file);
    if (new_fd == (uint32)-1) {
        file_close(new_file);
        return (uint64)-1;
    }
    return (uint64)new_fd;
}

/*
    获取文件信息
    uint32 fd
    uint64 addr
    成功返回0, 失败返回-1
*/
uint64 sys_fstat()
{
    file_t *file = NULL;
    uint64 addr;

    if (arg_fd(0, NULL, &file) < 0)
        return (uint64)-1;
    arg_uint64(1, &addr);

    proc_t *p = myproc();
    if (p == NULL || p->pgtbl == NULL ||
        !user_range_accessible(p->pgtbl, addr, (uint64)sizeof(file_stat_t), PTE_W))
        return (uint64)-1;

    if (file_get_stat(file, addr) != 0)
        return (uint64)-1;
    return 0;
}

/*
    获取目录中的所有目录项信息
    uint32 fd
    uint64 addr
    uint32 buffer_len
    成功返回读到的字节数, 失败返回-1
*/
uint64 sys_get_dentries()
{
    file_t *file = NULL;
    uint64 addr;
    uint32 buf_len;

    if (arg_fd(0, NULL, &file) < 0)
        return (uint64)-1;
    arg_uint64(1, &addr);
    arg_uint32(2, &buf_len);

    if (file->ip == NULL || !file->readable)
        return (uint64)-1;
    if (buf_len != 0) {
        proc_t *p = myproc();
        if (p == NULL || p->pgtbl == NULL ||
            !user_range_accessible(p->pgtbl, addr, buf_len, PTE_W))
            return (uint64)-1;
    }

    inode_t *ip = file->ip;
    inode_lock(ip);
    if (ip->disk_info.type != INODE_TYPE_DIR) {
        inode_unlock(ip);
        return (uint64)-1;
    }

    uint32 got = 0;
    if (buf_len != 0)
        got = dentry_transmit(ip, addr, buf_len, true);
    inode_unlock(ip);
    return (uint64)got;
}

/*
    创建目录
    char *path
    成功返回0, 失败返回-1
*/
uint64 sys_mkdir()
{
    char path[STR_MAXLEN + 1];
    if (!copy_user_arg_string(0, path, (uint32)sizeof(path)))
        return (uint64)-1;

    inode_t *dir = path_create_inode(path, INODE_TYPE_DIR,
                                     INODE_MAJOR_DEFAULT, INODE_MINOR_DEFAULT);
    if (dir == NULL)
        return (uint64)-1;
    inode_put(dir);
    return 0;
}

/*
    修改当前工作目录
    char *new_path
    成功返回0, 失败返回-1
*/
uint64 sys_chdir()
{
    char path[STR_MAXLEN + 1];
    if (!copy_user_arg_string(0, path, (uint32)sizeof(path)))
        return (uint64)-1;

    inode_t *target = path_to_inode(path);
    if (target == NULL)
        return (uint64)-1;

    inode_lock(target);
    bool is_dir = (target->disk_info.type == INODE_TYPE_DIR);
    inode_unlock(target);
    if (!is_dir) {
        inode_put(target);
        return (uint64)-1;
    }

    proc_t *p = myproc();
    if (p == NULL) {
        inode_put(target);
        return (uint64)-1;
    }
    inode_t *old = p->cwd;
    p->cwd = target;
    if (old != NULL)
        inode_put(old);
    return 0;
}

/*
    打印当前工作目录的绝对路径
    成功返回0, 失败返回-1
*/
uint64 sys_print_cwd()
{
    proc_t *p = myproc();
    char *path = (char *)pmem_alloc(true);

    if (p == NULL || p->cwd == NULL) {
        pmem_free((uint64)path, true);
        return (uint64)-1;
    }

    uint32 offset = inode_to_path(p->cwd, path, (uint32)PGSIZE);
    if (offset == (uint32)-1 || offset >= (uint32)PGSIZE) {
        pmem_free((uint64)path, true);
        return (uint64)-1;
    }

    printf("current work directory = %s\n", path + offset);
    pmem_free((uint64)path, true);
    return 0;
}

/*
    新建链接
    char *old_path
    char *new_path
    成功返回0, 失败返回-1
*/
uint64 sys_link()
{
    char old_path[STR_MAXLEN + 1];
    char new_path[STR_MAXLEN + 1];

    if (!copy_user_arg_string(0, old_path, (uint32)sizeof(old_path)) ||
        !copy_user_arg_string(1, new_path, (uint32)sizeof(new_path)))
        return (uint64)-1;

    uint32 ret = path_link(old_path, new_path);
    return ret == 0 ? 0 : (uint64)-1;
}


/*
    删除链接 (可能触发删除文件)
    char *path
    成功返回0, 失败返回-1
*/
uint64 sys_unlink()
{
    char path[STR_MAXLEN + 1];
    if (!copy_user_arg_string(0, path, (uint32)sizeof(path)))
        return (uint64)-1;

    uint32 ret = path_unlink(path);
    return ret == 0 ? 0 : (uint64)-1;
}
