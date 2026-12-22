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
        uint64 ret = uvm_heap_grow(p->pgtbl, old_heap_top, (uint32)diff);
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
    打印一个字符串
    char *str
    成功返回0
*/
uint64 sys_print_str()
{
    proc_t *p = myproc();
    uint64 addr;
    char buf[STR_MAXLEN + 1];

    arg_uint64(0, &addr);
    memset(buf, 0, (uint32)sizeof(buf));
    uvm_copyin_str(p->pgtbl, (uint64)buf, addr, STR_MAXLEN);
    buf[STR_MAXLEN] = '\0';
    printf("%s", buf);
    return 0;
}

/*
    打印一个32位整数
    int num
    成功返回0
*/
uint64 sys_print_int()
{
    uint32 num;
    arg_uint32(0, &num);
    printf("num = %d\n", (int)num);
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

/*
    从data_bitmap申请1个block (测试data_bitmap_alloc)
    返回block序号
*/
uint64 sys_alloc_block()
{
    uint32 block_num = bitmap_alloc_block();
    if (block_num == (uint32)-1)
        return (uint64)-1;
    return (uint64)block_num;
}

/*
    向data_bitmap释放1个block (测试data_bitmap_free)
    uint32 block_num (目标block序号)
    成功返回0
*/
uint64 sys_free_block()
{
    uint32 block_num;
    arg_uint32(0, &block_num);

    return bitmap_try_free_block(block_num) ? 0 : (uint64)-1;
}

/*
    从inode_bitmap申请1个inode (测试inode_bitmap_alloc)
    返回block序号
*/
uint64 sys_alloc_inode()
{
    uint32 inode_num = bitmap_alloc_inode();
    if (inode_num == (uint32)-1)
        return (uint64)-1;
    return (uint64)inode_num;
}

/*
    向inode_bitmap释放1个inode (测试inode_bitmap_free)
    uint32 inode_num (目标inode序号)
    成功返回0
*/
uint64 sys_free_inode()
{
    uint32 inode_num;
    arg_uint32(0, &inode_num);

    return bitmap_try_free_inode(inode_num) ? 0 : (uint64)-1;
}

/*
    输出目标bitmap的状态
    uint32 choose_bitmap (0->data_bitmap 1->inode_bitmap)
    成功返回0, 失败返回-1
*/
uint64 sys_show_bitmap()
{
    uint32 choose_bitmap;
    arg_uint32(0, &choose_bitmap);

    if (choose_bitmap == 0)
        return bitmap_try_print(true) ? 0 : (uint64)-1;
    else if (choose_bitmap == 1)
        return bitmap_try_print(false) ? 0 : (uint64)-1;
    else
        return (uint64)-1;
}

/*
    获取1个描述block的buffer (测试buffer_get)
    uint32 block_num 目标block的序号
    成功返回buffer地址, 失败返回-1
*/
uint64 sys_get_block()
{
    uint32 block_num;
    arg_uint32(0, &block_num);

    if (block_num >= sb.total_blocks)
        return (uint64)-1;

    buffer_t *buf = buffer_get(block_num);
    if (buf == NULL)
        return (uint64)-1;
    return (uint64)buf;
}

/*
    释放1个描述block的buffer (测试buffer_put)
    uint64 addr_buf 即将被释放的buffer
    成功返回0
*/
uint64 sys_put_block()
{
    uint64 addr_buf;
    arg_uint64(0, &addr_buf);

    buffer_t *buf = (buffer_t *)addr_buf;
    if (!buffer_is_held(buf))
        return (uint64)-1;
    buffer_put(buf);
    return 0;
}

/*
    将buf->data拷贝到用户空间 (测试buffer_read)
    uint64 addr_buf 使用的buffer
    uint64 addr_data 用户数据区 (copy dst)
    成功返回0
*/
uint64 sys_read_block()
{
    uint64 addr_buf, addr_data;
    arg_uint64(0, &addr_buf);
    arg_uint64(1, &addr_data);

    proc_t *p = myproc();
    buffer_t *buf = (buffer_t *)addr_buf;
    assert(p != NULL && p->pgtbl != NULL, "sys_read_block: no current proc");
    if (!buffer_is_held(buf))
        return (uint64)-1;

    uvm_copyout(p->pgtbl, addr_data, (uint64)buf->data, BLOCK_SIZE);
    return 0;
}

/*
    将用户空间数据同步到内核空间, 并通过buffer写入block (测试buffer_write)
    uint64 addr_buf 使用的buffer
    uint64 addr_data 用户数据区 (copy src)
    成功返回0
*/
uint64 sys_write_block()
{
    uint64 addr_buf, addr_data;
    arg_uint64(0, &addr_buf);
    arg_uint64(1, &addr_data);

    proc_t *p = myproc();
    buffer_t *buf = (buffer_t *)addr_buf;
    assert(p != NULL && p->pgtbl != NULL, "sys_write_block: no current proc");
    if (!buffer_is_held(buf))
        return (uint64)-1;

    uvm_copyin(p->pgtbl, (uint64)buf->data, addr_data, BLOCK_SIZE);
    buffer_write(buf);
    return 0;
}

/*
    输出buffer链表的状态
    成功返回0
*/
uint64 sys_show_buffer()
{
    buffer_print_info();
    return 0;
}

/*
    释放非活跃链表中buffer持有的物理内存资源
    uint32 buffer_count (希望释放的buffer数量)
    成功返回0
*/
uint64 sys_flush_buffer()
{
    uint32 buffer_count;
    arg_uint32(0, &buffer_count);

    buffer_freemem(buffer_count);
    return 0;
}
