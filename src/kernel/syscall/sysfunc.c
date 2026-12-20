#include "mod.h"

/*
    测试: 从用户空间传入一个int类型的数组
    uint64 addr 数组起始地址
    uint32 len  元素数量
    成功返回0
*/
uint64 sys_copyin()
{
    proc_t *p = myproc();
    uint64 addr;
    uint32 len;
    arg_uint64(0, &addr);
    arg_uint32(1, &len);

    int buf[32];
    uint32 done = 0;
    while (done < len)
    {
        uint32 n = len - done;
        if (n > 32)
            n = 32;
        uvm_copyin(p->pgtbl, (uint64)buf,
                   addr + (uint64)done * sizeof(int),
                   (uint32)(n * sizeof(int)));
        for (uint32 i = 0; i < n; i++)
            printf("get a number from user: %d\n", buf[i]);
        done += n;
    }
    return 0;
}

/*
    测试: 向用户空间传出一个int类型的数组
    uint64 addr 数组起始地址
    成功返回拷贝的元素数量
*/
uint64 sys_copyout()
{
    proc_t *p = myproc();
    uint64 addr;
    int data[5] = {1, 2, 3, 4, 5};

    arg_uint64(0, &addr);
    uvm_copyout(p->pgtbl, addr, (uint64)data,
                (uint32)sizeof(data));
    return 5;
}

/*
    测试: 从用户空间传入一个字符串
    uint64 addr 字符串起始地址
    成功返回0
*/
uint64 sys_copyinstr()
{
    proc_t *p = myproc();
    uint64 addr;
    char buf[STR_MAXLEN + 1];

    arg_uint64(0, &addr);
    memset(buf, 0, (uint32)sizeof(buf));
    uvm_copyin_str(p->pgtbl, (uint64)buf, addr, STR_MAXLEN);
    buf[STR_MAXLEN] = '\0';
    printf("get string for user: %s\n", buf);
    return 0;
}

static void brk_debug(proc_t *p, const char *event, uint64 heap_top)
{
    printf("%s event: ret_heap_top = %p\n", event, heap_top);
    vm_print(p->pgtbl);
    printf("\n");
}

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
    {
        brk_debug(p, "look", p->heap_top);
        return p->heap_top;
    }

    if (new_heap_top < p->heap_base || new_heap_top > MMAP_BEGIN)
        return (uint64)-1;

    uint64 old_heap_top = p->heap_top;
    if (new_heap_top == old_heap_top)
    {
        brk_debug(p, "equal", old_heap_top);
        return old_heap_top;
    }

    if (new_heap_top > old_heap_top)
    {
        uint64 diff = new_heap_top - old_heap_top;
        if (diff > 0xfffffffful)
            return (uint64)-1;
        uint64 ret = uvm_heap_grow(p->pgtbl, old_heap_top, (uint32)diff);
        if (ret == (uint64)-1)
            return (uint64)-1;
        p->heap_top = ret;
        brk_debug(p, "grow", ret);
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
        brk_debug(p, "ungrow", ret);
        return ret;
    }
}

static void mmap_debug(proc_t *p)
{
    uvm_show_mmaplist(p->mmap);
    vm_print(p->pgtbl);
    printf("\n");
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

    uint64 ret = uvm_mmap(start, len / PGSIZE, PTE_R | PTE_W);
    mmap_debug(p);
    return ret;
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
    mmap_debug(p);
    return 0;
}