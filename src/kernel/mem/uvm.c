/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab5 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/mem/uvm.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-12-20  合入教师 Lab5 骨架；实现用户/内核拷贝、堆栈扩展、mmap/munmap、页表复制与递归销毁。
 *   2026-12-22  修复用户栈按需扩展与内核拷贝路径、buffer 失败路径相关问题。
 *   2026-12-23  合入 Lab9 骨架并适配 uvm_heap_grow 权限参数。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "mod.h"

/*--------------------part-1: 关于内核空间<->用户空间的数据传递--------------------*/

/*
    获取内核拷贝目标页的PTE。
    若目标页属于当前进程合法但尚未映射的用户栈区间, 复用uvm_ustack_grow
    按需扩展并保持p->ustack_npage一致; 其他情况不扩栈, 交由调用者原有断言处理。
*/
static pte_t *uvm_copy_pte(pgtbl_t pgtbl, uint64 page_va)
{
    pte_t *pte = vm_getpte(pgtbl, page_va, false);
    if (pte != NULL && (*pte & PTE_V))
        return pte;

    proc_t *p = myproc();
    if (p == NULL || p->pgtbl != pgtbl || p->state != RUNNING)
        return pte;

    uint64 new_npage = uvm_ustack_grow(pgtbl, p->ustack_npage, page_va);
    if (new_npage == (uint64)-1)
        return pte;

    p->ustack_npage = new_npage;
    return vm_getpte(pgtbl, page_va, false);
}

// 用户态地址空间[src, src+len) 拷贝至 内核态地址空间[dst, dst+len)
// 注意: src dst 不一定是 page-aligned
void uvm_copyin(pgtbl_t pgtbl, uint64 dst, uint64 src, uint32 len)
{
    assert(pgtbl != NULL, "uvm_copyin: pgtbl is NULL");

    while (len > 0)
    {
        uint64 page_va = ALIGN_DOWN(src, PGSIZE);
        uint64 offset = src - page_va;
        uint32 chunk = PGSIZE - (uint32)offset;
        if (chunk > len)
            chunk = len;

        pte_t *pte = uvm_copy_pte(pgtbl, page_va);
        assert(pte != NULL && (*pte & PTE_V), "uvm_copyin: user page not mapped");
        assert(!PTE_CHECK(*pte), "uvm_copyin: user pte is not a leaf");
        assert(*pte & PTE_U, "uvm_copyin: user page lacks PTE_U");
        assert(*pte & PTE_R, "uvm_copyin: user page not readable");

        uint64 pa = (uint64)PTE_TO_PA(*pte) + offset;
        memmove((void *)dst, (void *)pa, chunk);

        dst += chunk;
        src += chunk;
        len -= chunk;
    }
}

// 内核态地址空间[src, src+len） 拷贝至 用户态地址空间[dst, dst+len)
// 注意: src dst 不一定是 page-aligned
void uvm_copyout(pgtbl_t pgtbl, uint64 dst, uint64 src, uint32 len)
{
    assert(pgtbl != NULL, "uvm_copyout: pgtbl is NULL");

    while (len > 0)
    {
        uint64 page_va = ALIGN_DOWN(dst, PGSIZE);
        uint64 offset = dst - page_va;
        uint32 chunk = PGSIZE - (uint32)offset;
        if (chunk > len)
            chunk = len;

        pte_t *pte = uvm_copy_pte(pgtbl, page_va);
        assert(pte != NULL && (*pte & PTE_V), "uvm_copyout: user page not mapped");
        assert(!PTE_CHECK(*pte), "uvm_copyout: user pte is not a leaf");
        assert(*pte & PTE_U, "uvm_copyout: user page lacks PTE_U");
        assert(*pte & PTE_W, "uvm_copyout: user page not writable");

        uint64 pa = (uint64)PTE_TO_PA(*pte) + offset;
        memmove((void *)pa, (void *)src, chunk);

        dst += chunk;
        src += chunk;
        len -= chunk;
    }
}

// 用户态字符串拷贝到内核态
// 最多拷贝maxlen字节, 中途遇到'\0'则终止
// 注意: src dst 不一定是 page-aligned
void uvm_copyin_str(pgtbl_t pgtbl, uint64 dst, uint64 src, uint32 maxlen)
{
    assert(pgtbl != NULL, "uvm_copyin_str: pgtbl is NULL");

    for (uint32 i = 0; i < maxlen; i++)
    {
        char c;
        uvm_copyin(pgtbl, (uint64)&c, src + i, 1);
        ((char *)dst)[i] = c;
        if (c == '\0')
            break;
    }
}

/*--------------------part-2: mmap_region相关--------------------*/

// 打印以mmap为首的mmap链
// for debug
void uvm_show_mmaplist(mmap_region_t *mmap)
{
    mmap_region_t *tmp = mmap;
    printf("\nalloced mmap_space:\n");
    if (tmp == NULL)
        printf("empty\n");
    while (tmp != NULL)
    {
        printf("alloced mmap_region: %p ~ %p\n", tmp->begin, tmp->begin + tmp->npages * PGSIZE);
        tmp = tmp->next;
    }
}

// 两个 mmap_region 区域合并
// 注意: 保留一个 释放一个 不操作 next 指针
// 由uvm_mmap调用
static void mmap_merge(mmap_region_t *mmap_1, mmap_region_t *mmap_2, bool keep_mmap_1)
{
    // 确保有效和紧临
    assert(mmap_1 != NULL && mmap_2 != NULL, "mmap_merge: NULL");
    assert(mmap_1->begin + mmap_1->npages * PGSIZE == mmap_2->begin, "mmap_merge: check fail");

    // merge
    if (keep_mmap_1) {
        mmap_1->npages += mmap_2->npages;
        mmap_region_free(mmap_2);
    } else {
        mmap_2->begin -= mmap_1->npages * PGSIZE;
        mmap_2->npages += mmap_1->npages;
        mmap_region_free(mmap_1);
    }
}

// 寻找一块足够大的区域(len), 作为 mmap_region
// 由uvm_mmap调用(处理begin==0的情况)
// 成功返回begin, 失败返回0
static uint64 uvm_mmap_find(mmap_region_t *head_mmap, uint64 len, mmap_region_t **p_last_mmap, mmap_region_t **p_tmp_mmap)
{
    assert(p_last_mmap != NULL && p_tmp_mmap != NULL, "uvm_mmap_find: null output");

    uint64 gap_begin = MMAP_BEGIN;
    mmap_region_t *prev = NULL;
    mmap_region_t *cur = head_mmap;

    while (cur != NULL)
    {
        uint64 cur_end = cur->begin + (uint64)cur->npages * PGSIZE;
        if (cur->begin >= gap_begin && cur->begin - gap_begin >= len)
        {
            *p_last_mmap = prev;
            *p_tmp_mmap = cur;
            return gap_begin;
        }
        if (cur_end > gap_begin)
            gap_begin = cur_end;
        prev = cur;
        cur = cur->next;
    }

    if (gap_begin <= MMAP_END && len <= MMAP_END - gap_begin)
    {
        *p_last_mmap = prev;
        *p_tmp_mmap = NULL;
        return gap_begin;
    }

    return 0;
}

// 在用户页表和进程mmap链里新增mmap区域 [begin, begin + npages * PGSIZE)
// 调用者保证begin是page-aligned的, 页面权限为perm
// 注意: 如果start==0, 意味着需要内核自主找一块足够大的空间
// 失败则panic卡死
uint64 uvm_mmap(uint64 begin, uint32 npages, int perm)
{
    proc_t *p = myproc();
    assert(p != NULL, "uvm_mmap: no current proc");
    assert(npages > 0, "uvm_mmap: invalid npages");

    uint64 len = (uint64)npages * PGSIZE;
    assert(len / PGSIZE == npages, "uvm_mmap: length overflow");
    assert(len <= MMAP_END - MMAP_BEGIN, "uvm_mmap: region too large");

    if (begin == 0)
    {
        mmap_region_t *last = NULL, *tmp = NULL;
        begin = uvm_mmap_find(p->mmap, len, &last, &tmp);
        if (begin == 0)
            panic("uvm_mmap: no free region");
    }
    else
    {
        if (begin % PGSIZE != 0)
            panic("uvm_mmap: begin not page-aligned");
        if (begin < MMAP_BEGIN || begin >= MMAP_END || len > MMAP_END - begin)
            panic("uvm_mmap: range out of mmap region");
    }

    // 找到插入位置并检查是否与已有映射重叠
    mmap_region_t *prev = NULL;
    mmap_region_t *cur = p->mmap;
    while (cur != NULL && cur->begin < begin)
    {
        prev = cur;
        cur = cur->next;
    }
    if (cur != NULL && cur->begin < begin + len)
        panic("uvm_mmap: overlaps next region");
    if (prev != NULL && prev->begin + (uint64)prev->npages * PGSIZE > begin)
        panic("uvm_mmap: overlaps previous region");

    mmap_region_t *new_mmap = mmap_region_alloc();
    new_mmap->begin = begin;
    new_mmap->npages = npages;
    new_mmap->next = cur;

    if (prev == NULL)
        p->mmap = new_mmap;
    else
        prev->next = new_mmap;

    // 与后一个相邻节点合并
    if (cur != NULL &&
        new_mmap->begin + (uint64)new_mmap->npages * PGSIZE == cur->begin)
    {
        mmap_region_t *after_next = cur->next;
        mmap_merge(new_mmap, cur, true);
        new_mmap->next = after_next;
    }

    // 与前一个相邻节点合并
    if (prev != NULL &&
        prev->begin + (uint64)prev->npages * PGSIZE == new_mmap->begin)
    {
        mmap_region_t *after_new = new_mmap->next;
        mmap_merge(prev, new_mmap, true);
        prev->next = after_new;
    }

    // 为请求区间申请物理页并建立用户映射
    for (uint64 va = begin; va < begin + len; va += PGSIZE)
    {
        uint64 pa = (uint64)pmem_alloc(false);
        vm_mappages(p->pgtbl, va, pa, PGSIZE, perm | PTE_U);
    }

    return begin;
}


// 在用户页表和进程mmap链里释放mmap区域 [begin, begin + npages * PGSIZE)
// 失败则panic卡死
void uvm_munmap(uint64 begin, uint32 npages)
{
    proc_t *p = myproc();
    assert(p != NULL, "uvm_munmap: no current proc");
    assert(npages > 0, "uvm_munmap: invalid npages");
    assert(begin % PGSIZE == 0, "uvm_munmap: begin not page-aligned");

    uint64 len = (uint64)npages * PGSIZE;
    uint64 end = begin + len;
    assert(end > begin && begin >= MMAP_BEGIN && end <= MMAP_END,
           "uvm_munmap: range out of mmap region");

    mmap_region_t *prev = NULL;
    mmap_region_t *cur = p->mmap;
    while (cur != NULL)
    {
        uint64 cur_end = cur->begin + (uint64)cur->npages * PGSIZE;
        if (cur->begin <= begin && end <= cur_end)
            break;
        prev = cur;
        cur = cur->next;
    }
    if (cur == NULL)
        panic("uvm_munmap: range not mapped");

    uint64 old_begin = cur->begin;
    uint64 old_end = old_begin + (uint64)cur->npages * PGSIZE;
    mmap_region_t *right_mmap = NULL;

    if (begin > old_begin && end < old_end)
        right_mmap = mmap_region_alloc();

    vm_unmappages(p->pgtbl, begin, len, true);

    if (begin == old_begin && end == old_end)
    {
        if (prev == NULL)
            p->mmap = cur->next;
        else
            prev->next = cur->next;
        mmap_region_free(cur);
    }
    else if (begin == old_begin)
    {
        cur->begin = end;
        cur->npages = (uint32)((old_end - end) / PGSIZE);
    }
    else if (end == old_end)
    {
        cur->npages = (uint32)((begin - old_begin) / PGSIZE);
    }
    else
    {
        cur->npages = (uint32)((begin - old_begin) / PGSIZE);
        right_mmap->begin = end;
        right_mmap->npages = (uint32)((old_end - end) / PGSIZE);
        right_mmap->next = cur->next;
        cur->next = right_mmap;
    }
}

/*------------------part-3: 用户空间heap和stack管理相关------------------*/

// 用户堆空间增加, 返回新的堆顶地址 (注意栈顶最大值限制)
uint64 uvm_heap_grow(pgtbl_t pgtbl, uint64 cur_heap_top, uint32 len, int flag)
{
    uint64 new_heap_top = cur_heap_top + len;
    if (new_heap_top < cur_heap_top || new_heap_top > MMAP_BEGIN)
        return (uint64)-1;

    uint64 start = ALIGN_UP(cur_heap_top, PGSIZE);
    uint64 end = ALIGN_UP(new_heap_top, PGSIZE);
    for (uint64 va = start; va < end; va += PGSIZE)
    {
        uint64 pa = (uint64)pmem_alloc(false);
        vm_mappages(pgtbl, va, pa, PGSIZE, flag | PTE_U);
    }
    return new_heap_top;
}

// 用户堆空间减少, 返回新的堆顶地址
uint64 uvm_heap_ungrow(pgtbl_t pgtbl, uint64 cur_heap_top, uint32 len)
{
    if ((uint64)len > cur_heap_top)
        return (uint64)-1;

    uint64 new_heap_top = cur_heap_top - len;
    uint64 start = ALIGN_UP(new_heap_top, PGSIZE);
    uint64 end = ALIGN_UP(cur_heap_top, PGSIZE);
    if (start < end)
        vm_unmappages(pgtbl, start, end - start, true);
    return new_heap_top;
}

// 处理函数栈增长导致的page fault事件
// 成功返回new_ustack_npage，失败返回-1
uint64 uvm_ustack_grow(pgtbl_t pgtbl, uint64 old_ustack_npage, uint64 fault_addr)
{
    if (pgtbl == NULL)
        return (uint64)-1;

    uint64 max_ustack_npage = (TRAPFRAME - MMAP_END) / PGSIZE;
    if (old_ustack_npage == 0 || old_ustack_npage > max_ustack_npage)
        return (uint64)-1;

    uint64 old_stack_bottom = TRAPFRAME - old_ustack_npage * PGSIZE;
    uint64 page_va = ALIGN_DOWN(fault_addr, PGSIZE);

    // 只允许扩展到 MMAP_END 以上、旧栈底以下的未映射栈页
    if (fault_addr >= old_stack_bottom || page_va < MMAP_END ||
        page_va >= old_stack_bottom)
        return (uint64)-1;

    uint64 new_ustack_npage = (TRAPFRAME - page_va) / PGSIZE;
    if (new_ustack_npage <= old_ustack_npage || new_ustack_npage > max_ustack_npage)
        return (uint64)-1;

    // 先确认缺失区间全部未映射，避免已有映射页权限错误被当作扩栈
    for (uint64 va = page_va; va < old_stack_bottom; va += PGSIZE)
    {
        pte_t *pte = vm_getpte(pgtbl, va, false);
        if (pte != NULL && (*pte & PTE_V))
            return (uint64)-1;
    }

    for (uint64 va = page_va; va < old_stack_bottom; va += PGSIZE)
    {
        uint64 pa = (uint64)pmem_alloc(false);
        vm_mappages(pgtbl, va, pa, PGSIZE, PTE_R | PTE_W | PTE_U);
    }

    return new_ustack_npage;
}

/*----------------------part-4: 用户页表管理相关----------------------*/

// 递归释放 页表占用的物理页 和 页表管理的物理页
// ps: 顶级页表level = 3
static void destroy_pgtbl(pgtbl_t pgtbl, uint32 level)
{
    for (int i = 0; i < PGSIZE / sizeof(pte_t); i++)
    {
        pte_t pte = pgtbl[i];
        if (!(pte & PTE_V))
            continue;

        if (PTE_CHECK(pte))
        {
            assert(level > 1, "destroy_pgtbl: invalid page table level");
            pgtbl_t child = (pgtbl_t)PTE_TO_PA(pte);
            destroy_pgtbl(child, level - 1);
        }
        else
        {
            pmem_free((uint64)PTE_TO_PA(pte), false);
        }
        pgtbl[i] = 0;
    }
    pmem_free((uint64)pgtbl, true);
}

// 页表销毁
void uvm_destroy_pgtbl(pgtbl_t pgtbl)
{
    vm_unmappages(pgtbl, TRAPFRAME, PGSIZE, true);   // 可以释放，因为trapframe是每个进程独有的
    vm_unmappages(pgtbl, TRAMPOLINE, PGSIZE, false); // 不能释放，因为所有进程共用区域
    destroy_pgtbl(pgtbl, 3);
}

// 连续虚拟空间的复制
// 在uvm_copy_pgtbl中使用
static void copy_range(pgtbl_t old, pgtbl_t new, uint64 begin, uint64 end)
{
    uint64 va, pa, page;
    int flags;
    pte_t *pte;

    for (va = begin; va < end; va += PGSIZE)
    {
        pte = vm_getpte(old, va, false);
        assert(pte != NULL, "uvm_copy_pgtbl: pte == NULL");
        assert((*pte) & PTE_V, "uvm_copy_pgtbl: pte not valid");

        pa = (uint64)PTE_TO_PA(*pte);
        flags = (int)PTE_FLAGS(*pte);

        page = (uint64)pmem_alloc(false);
        memmove((char *)page, (const char *)pa, PGSIZE);
        vm_mappages(new, va, page, PGSIZE, flags);
    }
}

// 拷贝页表 (拷贝并不包括 trapframe 和 trampoline)
// 拷贝的页表管理的物理页是原来页表的复制品
void uvm_copy_pgtbl(pgtbl_t old, pgtbl_t new, uint64 heap_top, uint64 ustack_npage, mmap_region_t *mmap)
{
    assert(old != NULL && new != NULL, "uvm_copy_pgtbl: null pgtbl");

    // 代码、数据及当前堆
    if (heap_top > USER_BASE)
        copy_range(old, new, USER_BASE, heap_top);

    // 已分配的用户栈
    if (ustack_npage > 0)
    {
        uint64 stack_bottom = TRAPFRAME - ustack_npage * PGSIZE;
        copy_range(old, new, stack_bottom, TRAPFRAME);
    }

    // 已分配的 mmap 区域
    for (mmap_region_t *tmp = mmap; tmp != NULL; tmp = tmp->next)
    {
        uint64 begin = tmp->begin;
        uint64 end = begin + (uint64)tmp->npages * PGSIZE;
        copy_range(old, new, begin, end);
    }
}
