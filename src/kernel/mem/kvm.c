/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab2 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/mem/kvm.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-10-10  合并教师 Lab2 基础代码并完成内核页表基础实现。
 *   2026-12-19  为 Lab4 增加 trampoline 与首进程内核栈映射。
 *   2026-12-21  为 Lab6 增加每进程独立内核栈映射。
 *   2026-12-22  为 Lab7 增加 VirtIO 寄存器页映射。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "mod.h"

// CLINT和PLIC需要映射的寄存器区域大小
#define CLINT_SIZE 0x10000
#define PLIC_SIZE 0x400000

// 内核页表
static pgtbl_t kernel_pgtbl;

// in trampoline.S
extern char trampoline[];

// 根据pagetable,找到va对应的pte
// 若设置alloc=true 则在PTE无效时尝试申请一个物理页
// 成功返回PTE, 失败返回NULL
// 提示：使用 VA_TO_VPN + PTE_TO_PA + PA_TO_PTE
pte_t *vm_getpte(pgtbl_t pgtbl, uint64 va, bool alloc)
{
    // pgtbl 为 NULL 时使用内核页表, 供驱动等内核代码查询内核虚拟地址
    if (pgtbl == NULL)
        pgtbl = kernel_pgtbl;
    assert(pgtbl != NULL, "vm_getpte: pgtbl is NULL");
    assert(va < VA_MAX, "vm_getpte: va out of range");

    // 依次查询顶级、次级页表, 逐步下降到低级页表
    for (int level = 2; level > 0; level--)
    {
        pte_t *pte = &pgtbl[VA_TO_VPN(va, level)];

        if (*pte & PTE_V)
        {
            // 有效的PTE不能是叶子节点, 必须是下一级页表所在物理页
            assert(PTE_CHECK(*pte), "vm_getpte: non-leaf pte must be a page table");
            pgtbl = (pgtbl_t)PTE_TO_PA(*pte);
        }
        else if (alloc)
        {
            // 申请一个物理页作为下一级页表, 清空后填入当前PTE
            pgtbl_t new_pgtbl = (pgtbl_t)pmem_alloc(true);
            memset(new_pgtbl, 0, PGSIZE);
            *pte = PA_TO_PTE(new_pgtbl) | PTE_V;
            pgtbl = new_pgtbl;
        }
        else
        {
            return NULL;
        }
    }

    return &pgtbl[VA_TO_VPN(va, 0)];
}

// 在pgtbl中建立 [va, va + len) -> [pa, pa + len) 的映射
// 本质是找到va在页表对应位置的pte并修改它
// 检查: va pa 应当是 page-aligned, len(字节数) > 0, va + len <= VA_MAX
// 注意: perm 应该如何使用
void vm_mappages(pgtbl_t pgtbl, uint64 va, uint64 pa, uint64 len, int perm)
{
    assert(pgtbl != NULL, "vm_mappages: pgtbl is NULL");
    assert(va % PGSIZE == 0, "vm_mappages: va not page-aligned");
    assert(pa % PGSIZE == 0, "vm_mappages: pa not page-aligned");
    assert(len > 0, "vm_mappages: len must be positive");
    assert(va < VA_MAX && len <= VA_MAX - va, "vm_mappages: mapping out of va range");

    // 按4KB为单位逐页建立映射, len不足一页时也映射一页
    for (uint64 offset = 0; offset < len; offset += PGSIZE)
    {
        pte_t *pte = vm_getpte(pgtbl, va + offset, true);
        assert(pte != NULL, "vm_mappages: failed to get pte");

        // PTE_V标志位由函数负责设置, perm为调用者指定的读/写/执行权限
        *pte = PA_TO_PTE(pa + offset) | perm | PTE_V;
    }
}

// 解除pgtbl中[va, va+len)区域的映射
// 如果freeit == true则释放对应物理页, 默认是用户的物理页
void vm_unmappages(pgtbl_t pgtbl, uint64 va, uint64 len, bool freeit)
{
    assert(pgtbl != NULL, "vm_unmappages: pgtbl is NULL");
    assert(va % PGSIZE == 0, "vm_unmappages: va not page-aligned");
    assert(len > 0, "vm_unmappages: len must be positive");
    assert(va < VA_MAX && len <= VA_MAX - va, "vm_unmappages: mapping out of va range");

    for (uint64 offset = 0; offset < len; offset += PGSIZE)
    {
        pte_t *pte = vm_getpte(pgtbl, va + offset, false);
        assert(pte != NULL, "vm_unmappages: pte not found");
        assert(*pte & PTE_V, "vm_unmappages: page not mapped");
        assert(!PTE_CHECK(*pte), "vm_unmappages: pte must be a leaf");

        if (freeit)
            pmem_free(PTE_TO_PA(*pte), false);

        *pte = 0;
    }
}

// 完成UART、CLINT、PLIC、内核代码区、内核数据区、可分配区域的页表映射
// 相当于部分填充kernel_pgtbl
void kvm_init()
{
    // 申请一个物理页作为内核的顶级页表
    kernel_pgtbl = (pgtbl_t)pmem_alloc(true);
    memset(kernel_pgtbl, 0, PGSIZE);

    // 硬件寄存器区域(虚拟地址等于物理地址的直接映射, 只能读写)
    vm_mappages(kernel_pgtbl, UART_BASE, UART_BASE, PGSIZE, PTE_R | PTE_W);
    vm_mappages(kernel_pgtbl, CLINT_BASE, CLINT_BASE, CLINT_SIZE, PTE_R | PTE_W);
    vm_mappages(kernel_pgtbl, PLIC_BASE, PLIC_BASE, PLIC_SIZE, PTE_R | PTE_W);
    vm_mappages(kernel_pgtbl, VIRTIO_BASE, VIRTIO_BASE, PGSIZE, PTE_R | PTE_W);

    // 内核代码区 KERNEL_BASE ~ KERNEL_DATA, 可读可执行
    vm_mappages(kernel_pgtbl, KERNEL_BASE, KERNEL_BASE,
                (uint64)KERNEL_DATA - KERNEL_BASE, PTE_R | PTE_X);

    // 内核数据区 KERNEL_DATA ~ ALLOC_BEGIN, 可读可写
    vm_mappages(kernel_pgtbl, (uint64)KERNEL_DATA, (uint64)KERNEL_DATA,
                (uint64)ALLOC_BEGIN - (uint64)KERNEL_DATA, PTE_R | PTE_W);

    // 可用内存区域 ALLOC_BEGIN ~ ALLOC_END, 可读可写
    vm_mappages(kernel_pgtbl, (uint64)ALLOC_BEGIN, (uint64)ALLOC_BEGIN,
                (uint64)ALLOC_END - (uint64)ALLOC_BEGIN, PTE_R | PTE_W);

    // 跳板页高地址别名，与用户页表映射到同一物理页
    vm_mappages(kernel_pgtbl, TRAMPOLINE, (uint64)trampoline, PGSIZE, PTE_R | PTE_X);

    // 为每个PCB槽位预先建立独立的内核栈映射
    for (int i = 0; i < N_PROC; i++)
    {
        uint64 kstack_pa = (uint64)pmem_alloc(true);
        vm_mappages(kernel_pgtbl, KSTACK(i), kstack_pa, PGSIZE, PTE_R | PTE_W);
    }
}

// 每个CPU都需要调用, 从不使用页表切换到使用内核页表
// 切换后需要刷新TLB里面的缓存
void kvm_inithart()
{
    w_satp(MAKE_SATP(kernel_pgtbl));
    sfence_vma();
}

// 输出页表内容(for debug)
void vm_print(pgtbl_t pgtbl)
{
    // 顶级页表，次级页表，低级页表
    pgtbl_t pgtbl_2 = pgtbl, pgtbl_1 = NULL, pgtbl_0 = NULL;
    pte_t pte;

    printf("level-2 pgtbl: pa = %p\n", pgtbl_2);
    for (int i = 0; i < PGSIZE / sizeof(pte_t); i++)
    {
        pte = pgtbl_2[i];
        if (!((pte)&PTE_V))
            continue;
        assert(PTE_CHECK(pte), "vm_print: pte check fail (1)");
        pgtbl_1 = (pgtbl_t)PTE_TO_PA(pte);
        printf(".. level-1 pgtbl %d: pa = %p\n", i, pgtbl_1);

        for (int j = 0; j < PGSIZE / sizeof(pte_t); j++)
        {
            pte = pgtbl_1[j];
            if (!((pte)&PTE_V))
                continue;
            assert(PTE_CHECK(pte), "vm_print: pte check fail (2)");
            pgtbl_0 = (pgtbl_t)PTE_TO_PA(pte);
            printf(".. .. level-0 pgtbl %d: pa = %p\n", j, pgtbl_0);

            for (int k = 0; k < PGSIZE / sizeof(pte_t); k++)
            {
                pte = pgtbl_0[k];
                if (!((pte)&PTE_V))
                    continue;
                assert(!PTE_CHECK(pte), "vm_print: pte check fail (3)");
                printf(".. .. .. physical page %d: pa = %p flags = %d\n", k, (uint64)PTE_TO_PA(pte), (int)PTE_FLAGS(pte));
            }
        }
    }
}
