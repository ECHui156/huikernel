/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab5 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/mem/mmap.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-12-20  合入教师 Lab5 骨架并实现 mmap 节点池初始化、分配与释放。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "mod.h"

// mmap_region_node_t 仓库(单向链表) + 链表头节点(不可分配) + 保护仓库的自旋锁
static mmap_region_node_t node_list[N_MMAP];
static mmap_region_node_t list_head;
static spinlock_t list_lk;

// 初始化上述三个数据结构
void mmap_init()
{
    spinlock_init(&list_lk, "mmap");

    memset(node_list, 0, (uint32)sizeof(node_list));
    list_head.next = &node_list[0];
    for (int i = 0; i < N_MMAP; i++)
    {
        if (i + 1 < N_MMAP)
            node_list[i].next = &node_list[i + 1];
        else
            node_list[i].next = NULL;
    }
}

// 从仓库申请一个 mmap_region_t
// 若仓库空了则 panic
mmap_region_t *mmap_region_alloc()
{
    spinlock_acquire(&list_lk);
    mmap_region_node_t *node = list_head.next;
    if (node == NULL)
    {
        spinlock_release(&list_lk);
        panic("mmap_region_alloc: no free node");
    }
    list_head.next = node->next;
    spinlock_release(&list_lk);

    node->next = NULL;
    node->mmap.begin = 0;
    node->mmap.npages = 0;
    node->mmap.next = NULL;
    return &node->mmap;
}

// 向仓库归还一个 mmap_region_t
void mmap_region_free(mmap_region_t *mmap)
{
    assert(mmap != NULL, "mmap_region_free: mmap is NULL");
    mmap_region_node_t *node = (mmap_region_node_t *)mmap;
    assert(node >= &node_list[0] && node < &node_list[N_MMAP],
           "mmap_region_free: invalid node");

    spinlock_acquire(&list_lk);
    node->next = list_head.next;
    list_head.next = node;
    spinlock_release(&list_lk);
}

// 输出可用的 mmap_region_node_t 链
// for debug
void mmap_show_nodelist()
{
    spinlock_acquire(&list_lk);

    mmap_region_node_t *tmp = list_head.next;
    int node = 0, index = 0;
    while (tmp)
    {
        index = tmp - &(node_list[0]);
        printf("node %d index = %d\n", node++, index);
        tmp = tmp->next;
    }

    spinlock_release(&list_lk);
}