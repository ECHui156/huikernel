#include "arch/mod.h"
#include "lib/mod.h"
#include "mem/mod.h"
#include "trap/mod.h"
#include "proc/mod.h"
#include "fs/mod.h"

// cpu-0完成所有初始化后置1, 两个CPU再各自继续
volatile static int started = 0;

int main()
{
    int cpuid = mycpuid();

    if (cpuid == 0)
    {
        print_init();
        printf("cpu %d is booting!\n", cpuid);

        // 物理内存 + 内核页表
        pmem_init();
        kvm_init();
        kvm_inithart();

        // 初始化 mmap 节点仓库，早于首次节点申请
        mmap_init();
        virtio_disk_init();

        // 初始化进程模块并创建第一个用户进程 proczero
        proc_init();
        proc_make_first();

        // trap初始化: PLIC、系统时钟(共享) 以及本CPU的中断入口(独有)
        trap_kernel_init();
        trap_kernel_inithart();

        __sync_synchronize();
        started = 1;
    }
    else
    {
        // 等待cpu-0完成内核页表、进程和trap的共享初始化
        while (started == 0)
            ;
        __sync_synchronize();

        // 每个CPU都要开启自己的MMU和中断
        kvm_inithart();
        printf("cpu %d is booting!\n", cpuid);
        trap_kernel_inithart();
    }

    // 之后的工作全部交给调度器
    proc_scheduler();

    panic("main: never back!");
    return 0;
}
