/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab7 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/fs/buf.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-12-21  合入教师 Lab7 骨架。
 *   2026-12-22  实现 Buffer Cache 初始化、磁盘读写、active/inactive LRU，修复耗尽返回、失败路径与同进程自死锁检查。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "mod.h"

static buffer_node_t buf_cache[N_BUFFER];
static buffer_node_t buf_head_active, buf_head_inactive;
static spinlock_t lk_buf_cache;
static bool buf_valid[N_BUFFER];

/* 
	将一个节点拿出来并插入
	1. 活跃链表的头部 buf_head_active->next
	2. 活跃链表的尾部 buf_head_active->prev
	3. 不活跃链表的头部 buf_head_inactive->next
	4. 不活跃链表的尾部 buf_head_inactive->prev
*/
static void insert_node(buffer_node_t *node, bool insert_active, bool insert_next)
{
	/* 如果有需要, 让node先离开当前位置 */
	if (node->next != NULL && node->prev != NULL) {
		node->next->prev = node->prev;
		node->prev->next = node->next;
	}

	/* 选择目标双向循环链表 */
	buffer_node_t *head = &buf_head_inactive;
	if (insert_active)
		head = &buf_head_active;

	/* 然后将node插入head->next or head->prev */	
	if (insert_next) {
		node->next = head->next;
		node->next->prev = node;
		node->prev = head;
		head->next = node;
	} else {
		node->prev = head->prev;
		node->prev->next = node;
		node->next = head;
		head->prev = node;
	}
}

/* 由buffer指针取得对应node在buf_cache中的下标 */
static uint32 buffer_index(buffer_t *buf)
{
    assert(buf != NULL, "buffer_index: buf is NULL");
    return (uint32)((buffer_node_t *)buf - buf_cache);
}

/* 检查指针是否指向buf_cache中的合法buffer节点 */
static bool buffer_valid_ptr(buffer_t *buf)
{
    if (buf == NULL)
        return false;

    uint64 addr = (uint64)buf;
    uint64 base = (uint64)&buf_cache[0].buf;
    uint64 stride = sizeof(buffer_node_t);
    if (addr < base || addr >= base + stride * N_BUFFER)
        return false;
    return (addr - base) % stride == 0;
}

/* 检查buffer地址合法、当前进程持有其睡眠锁且处于活跃引用状态 */
bool buffer_is_held(buffer_t *buf)
{
    if (!buffer_valid_ptr(buf))
        return false;
    if (!sleeplock_holding(&buf->slk))
        return false;

    spinlock_acquire(&lk_buf_cache);
    bool held = (buf->ref > 0 && buf->block_num != BLOCK_NUM_UNUSED);
    spinlock_release(&lk_buf_cache);
    return held;
}

/*
	buffer系统初始化：
	1. 初始化全局的lk_buf_cache + buf_head_active + buf_head_inactive
	2. 初始化buf_cache中的所有node, 并将他们放在不活跃链表中
*/
void buffer_init()
{
    spinlock_init(&lk_buf_cache, "buf_cache");

    buf_head_active.next = &buf_head_active;
    buf_head_active.prev = &buf_head_active;
    buf_head_inactive.next = &buf_head_inactive;
    buf_head_inactive.prev = &buf_head_inactive;

    for (int i = 0; i < N_BUFFER; i++) {
        buffer_node_t *node = &buf_cache[i];
        node->buf.block_num = BLOCK_NUM_UNUSED;
        node->buf.ref = 0;
        node->buf.data = NULL;
        node->buf.disk = false;
        sleeplock_init(&node->buf.slk, "buffer");
        buf_valid[i] = false;
        node->next = NULL;
        node->prev = NULL;
        insert_node(node, false, true);
    }
}

/* 磁盘读取: block -> buf */
static void buffer_read(buffer_t *buf)
{
    assert(sleeplock_holding(&buf->slk), "buffer_read: lock not held");
    virtio_disk_rw(buf, false);
}

/* 磁盘写入: buf -> block */
void buffer_write(buffer_t *buf)
{
    assert(sleeplock_holding(&buf->slk), "buffer_write: lock not held");
    virtio_disk_rw(buf, true);
}

/* 从buf_cache中获取一个buf */
buffer_t* buffer_get(uint32 block_num)
{
    assert(block_num != BLOCK_NUM_UNUSED, "buffer_get: invalid block_num");

    buffer_node_t *node = NULL;
    bool hit = false;

    spinlock_acquire(&lk_buf_cache);

    // 1. 活跃链表命中: ref++并移至活跃链表头 head->next
    for (node = buf_head_active.next; node != &buf_head_active; node = node->next) {
        if (node->buf.block_num == block_num) {
            // 非递归睡眠锁, 拒绝当前进程重复获取
            if (sleeplock_holding(&node->buf.slk)) {
                spinlock_release(&lk_buf_cache);
                return NULL;
            }
            node->buf.ref++;
            insert_node(node, true, true);
            hit = true;
            break;
        }
    }

    // 2. 不活跃链表命中: ref由0变1, 移至活跃链表头 head->next
    if (!hit) {
        for (node = buf_head_inactive.next; node != &buf_head_inactive; node = node->next) {
            if (node->buf.block_num == block_num) {
                node->buf.ref++;
                insert_node(node, true, true);
                hit = true;
                break;
            }
        }
    }

    // 3. 未命中: 取不活跃链表尾 head->prev, 更新块号并移至活跃链表尾 head->prev
    if (!hit) {
        node = buf_head_inactive.prev;
        if (node == &buf_head_inactive) {
            // 没有空闲buffer属于可恢复的资源耗尽, 不修改原有活跃链表
            spinlock_release(&lk_buf_cache);
            return NULL;
        }
        assert(node->buf.ref == 0, "buffer_get: inactive buffer ref != 0");
        node->buf.block_num = block_num;
        node->buf.ref = 1;
        buf_valid[buffer_index(&node->buf)] = false;
        insert_node(node, true, false);
    }

    spinlock_release(&lk_buf_cache);

    buffer_t *buf = &node->buf;
    uint32 idx = buffer_index(buf);

    // 先取得引用再获取睡眠锁, 不持有全局自旋锁睡眠
    sleeplock_acquire(&buf->slk);

    if (!buf_valid[idx]) {
        if (buf->data == NULL)
            buf->data = (uint8 *)pmem_alloc(false);
        buffer_read(buf);
        buf_valid[idx] = true;
    }

    return buf;
}

/* 向buf_cache归还一个buf */
void buffer_put(buffer_t *buf)
{
    assert(buf != NULL, "buffer_put: buf is NULL");
    assert(sleeplock_holding(&buf->slk), "buffer_put: lock not held");

    sleeplock_release(&buf->slk);

    spinlock_acquire(&lk_buf_cache);
    assert(buf->ref > 0, "buffer_put: ref is 0");
    buf->ref--;
    if (buf->ref == 0) {
        buffer_node_t *node = (buffer_node_t *)buf;
        insert_node(node, false, true);
    }
    spinlock_release(&lk_buf_cache);
}

/*
	从后向前遍历非活跃链表, 尝试释放buffer_count个buffer持有的物理内存(data)
	返回成功释放资源的buffer数量
*/
uint32 buffer_freemem(uint32 buffer_count)
{
    uint32 freed = 0;
    spinlock_acquire(&lk_buf_cache);

    for (buffer_node_t *node = buf_head_inactive.prev;
         node != &buf_head_inactive && freed < buffer_count;
         node = node->prev) {
        if (node->buf.ref == 0 && node->buf.data != NULL) {
            pmem_free((uint64)node->buf.data, false);
            node->buf.data = NULL;
            node->buf.block_num = BLOCK_NUM_UNUSED;
            buf_valid[buffer_index(&node->buf)] = false;
            freed++;
        }
    }

    spinlock_release(&lk_buf_cache);
    return freed;
}

/* 输出buffer_cache的信息 (for test) */
void buffer_print_info()
{
	buffer_node_t *node;

	assert(N_BUFFER == N_BUFFER_TEST, "buffer_print_info: invalid N_BUFFER");

	spinlock_acquire(&lk_buf_cache);

	printf("buffer_cache information:\n");
	
	printf("1.active list:\n");
	for (node = buf_head_active.next; node != &buf_head_active; node = node->next) {
		printf("buffer %d(ref = %d): page(pa = %p) -> block[%d]\n",
			(int)(node - buf_cache), node->buf.ref, (uint64)node->buf.data, node->buf.block_num);
	}
	printf("over!\n");

	printf("2.inactive list:\n");
	for (node = buf_head_inactive.next; node != &buf_head_inactive; node = node->next) {
		printf("buffer %d(ref = %d): page(pa = %p) -> block[%d]\n",
			(int)(node - buf_cache), node->buf.ref, (uint64)node->buf.data, node->buf.block_num);
	}
	printf("over!\n");

	spinlock_release(&lk_buf_cache);
}
