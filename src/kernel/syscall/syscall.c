/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab5 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/syscall/syscall.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-12-20  合入 Lab5/Lab6 骨架并实现系统调用分发、参数读取与 tf 返回值写回。
 *   2026-12-22  合入 Lab7 阶段测试系统调用分发表项。
 *   2026-12-23  合入 Lab9 骨架，补齐 9–22 号系统调用分发表项并修复 exec 后 tf 刷新与表边界。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "mod.h"

// 跳转表: 系统调用号 -> 系统调用服务函数
static uint64 (*syscalls[SYS_MAX_NUM + 1])(void) = {
    [SYS_brk] sys_brk,
    [SYS_mmap] sys_mmap,
    [SYS_munmap] sys_munmap,
    [SYS_fork] sys_fork,
    [SYS_wait] sys_wait,
    [SYS_exit] sys_exit,
    [SYS_sleep] sys_sleep,
    [SYS_getpid] sys_getpid,
    [SYS_exec] sys_exec,
    [SYS_open] sys_open,
    [SYS_close] sys_close,
    [SYS_read] sys_read,
    [SYS_write] sys_write,
    [SYS_lseek] sys_lseek,
    [SYS_dup] sys_dup,
    [SYS_fstat] sys_fstat,
    [SYS_get_dentries] sys_get_dentries,
    [SYS_mkdir] sys_mkdir,
    [SYS_chdir] sys_chdir,
    [SYS_print_cwd] sys_print_cwd,
    [SYS_link] sys_link,
    [SYS_unlink] sys_unlink,
};

// 基于系统调用表的请求跳转
void syscall()
{
    proc_t *p = myproc();

    int sys_num = p->tf->a7;
    if (sys_num < 0 || sys_num > SYS_MAX_NUM) {
        printf("unknown syscall %d from pid = %d\n", sys_num, p->pid);
        panic("syscall");
    }
    if (syscalls[sys_num] == NULL) {
        printf("unknown syscall %d from pid = %d\n", sys_num, p->pid);
        panic("syscall");
    }
    uint64 ret = syscalls[sys_num]();
    p = myproc();
    p->tf->a0 = ret;
}

/*
    其他用于读取传入参数的函数
    参数分为两种,第一种是数据本身,第二种是指针
    第一种使用tf->ax传递
    第二种使用uvm_copyin 和 uvm_copyinstr 进行传递
*/

// 读取 n 号参数,它放在 an 寄存器中
static uint64 arg_raw(int n)
{
    proc_t *proc = myproc();
    
    switch (n)
    {
    case 0:
        return proc->tf->a0;
    case 1:
        return proc->tf->a1;
    case 2:
        return proc->tf->a2;
    case 3:
        return proc->tf->a3;
    case 4:
        return proc->tf->a4;
    case 5:
        return proc->tf->a5;
    default:
        panic("arg_raw: illegal arg num");
        return -1;
    }
}

// 读取 n 号参数, 作为 uint32 存储
void arg_uint32(int n, uint32 *ip)
{
    *ip = arg_raw(n);
}

// 读取 n 号参数, 作为 uint64 存储
void arg_uint64(int n, uint64 *ip)
{
    *ip = arg_raw(n);
}

// 读取 n 号参数指向的字符串到 buf, 字符串最大长度是 maxlen
void arg_str(int n, char *buf, int maxlen)
{
    proc_t *p = myproc();
    uint64 addr;
    arg_uint64(n, &addr);

    uvm_copyin_str(p->pgtbl, (uint64)buf, addr, maxlen);
}

// 返回 n 号参数对应的文件
int arg_fd(int n, uint32 *pfd, file_t **pfile)
{
    uint32 fd;
    file_t *file;
    arg_uint32(n, &fd);

    // 越界fd
    if (fd >= N_OPEN_FILE_PER_PROC)
        return -1;

    file = myproc()->open_file[fd];

    // 无效fd
    if (file == NULL)
        return -1;

    if (pfd) *pfd = fd;
    if (pfile) *pfile = file;

    return 0;
}
