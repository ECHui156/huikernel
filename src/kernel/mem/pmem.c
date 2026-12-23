#include "mod.h"

// 内核空间和用户空间的可分配物理页分开描述
alloc_region_t kern_region, user_region;

// 初始化一个可分配区域: 填写边界信息并构建空闲页链表
// 链表按物理地址从小到大排列, 因此新页面的分配顺序是从低地址到高地址
static void region_init(alloc_region_t *region, uint64 begin, uint64 end, char *name)
{
    region->begin = begin;
    region->end = end;
    spinlock_init(&region->lk, name);
    region->allocable = (end - begin) / PGSIZE;

    page_node_t *prev = &region->list_head;
    for (uint64 pa = begin; pa < end; pa += PGSIZE)
    {
        page_node_t *node = (page_node_t *)pa;
        prev->next = node;
        prev = node;
    }
    prev->next = NULL;
}

// 物理内存的初始化
// 本质上就是填写kern_region和user_region, 包括基本数值和空闲链表
void pmem_init(void)
{
    uint64 begin = (uint64)ALLOC_BEGIN;
    uint64 end = (uint64)ALLOC_END;

    assert(begin % PGSIZE == 0, "pmem_init: ALLOC_BEGIN not page-aligned");
    assert(end % PGSIZE == 0, "pmem_init: ALLOC_END not page-aligned");
    assert(end > begin, "pmem_init: invalid allocatable region");
    assert((end - begin) / PGSIZE > KERN_PAGES, "pmem_init: not enough allocatable pages");

    // 可分配区域的前KERN_PAGES个物理页属于内核空间, 其余属于用户空间
    uint64 kern_end = begin + (uint64)KERN_PAGES * PGSIZE;
    region_init(&kern_region, begin, kern_end, "kern_region");
    region_init(&user_region, kern_end, end, "user_region");
}

// 尝试返回一个可分配的清零后的物理页
// 失败则panic锁死
void* pmem_alloc(bool in_kernel)
{
    alloc_region_t *region = in_kernel ? &kern_region : &user_region;

    spinlock_acquire(&region->lk);

    page_node_t *page = region->list_head.next;
    if (page == NULL)
    {
        spinlock_release(&region->lk);
        printf("pmem_alloc: %s has no free page\n", in_kernel ? "kern_region" : "user_region");
        panic("pmem_alloc: out of physical memory");
    }

    // 将链表头节点的后继节点摘出链表
    region->list_head.next = page->next;
    region->allocable--;

    spinlock_release(&region->lk);

    // 物理页在空闲时存放链表指针, 分配出去后需要清零
    memset(page, 0, PGSIZE);
    return page;
}

// 释放一个物理页
// 失败则panic锁死
void pmem_free(uint64 page, bool in_kernel)
{
    alloc_region_t *region = in_kernel ? &kern_region : &user_region;

    assert(page % PGSIZE == 0, "pmem_free: page not page-aligned");
    assert(page >= region->begin && page < region->end, "pmem_free: page out of region");

    spinlock_acquire(&region->lk);

    // 将物理页作为节点插入链表头节点的后面
    page_node_t *node = (page_node_t *)page;
    node->next = region->list_head.next;
    region->list_head.next = node;
    region->allocable++;

    spinlock_release(&region->lk);
}

// 获取可用内存信息
void pmem_stat(uint32 *free_pages_in_kernel, uint32 *free_pages_in_user)
{
    uint32 kern_free;
    uint32 user_free;

    spinlock_acquire(&kern_region.lk);
    kern_free = kern_region.allocable;
    spinlock_release(&kern_region.lk);

    spinlock_acquire(&user_region.lk);
    user_free = user_region.allocable;
    spinlock_release(&user_region.lk);

    if (free_pages_in_kernel != NULL)
        *free_pages_in_kernel = kern_free;
    if (free_pages_in_user != NULL)
        *free_pages_in_user = user_free;
}
