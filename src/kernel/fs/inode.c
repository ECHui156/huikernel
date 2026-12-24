/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab8 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/fs/inode.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-12-22  合入教师 Lab8 骨架；实现 inode 缓存、索引块分配回收、生命周期管理与数据读写。
 *   2026-12-23  修复 inode 并发删除、编号复用竞争及边界检查。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "mod.h"

extern super_block_t sb;

/* 教师 Lab8 框架提供本文件接口与 free_data_blocks 外层遍历骨架；其余实现及修复由 HuiKernel 项目组完成。 */
/* 内存中的inode资源集合 */
static inode_t inode_cache[N_INODE];
static spinlock_t lk_inode_cache;
/* lk_inode_cache保护: 创建初始化或删除期间禁止复用/匹配该槽位 */
static bool inode_busy[N_INODE];

static uint32 inode_cache_index(inode_t *ip)
{
	assert(ip != NULL, "inode_cache_index: ip is NULL");

	uint64 addr = (uint64)ip;
	uint64 base = (uint64)&inode_cache[0];
	assert(addr >= base && addr < base + sizeof(inode_cache) &&
	       (addr - base) % sizeof(inode_t) == 0,
	       "inode_cache_index: invalid inode pointer");

	return (uint32)((addr - base) / sizeof(inode_t));
}

/* inode_cache初始化 */
void inode_init()
{
	spinlock_init(&lk_inode_cache, "inode_cache");

	for (int i = 0; i < N_INODE; i++) {
		inode_cache[i].inode_num = INVALID_INODE_NUM;
		inode_cache[i].valid_info = false;
		inode_cache[i].ref = 0;
		memset(&inode_cache[i].disk_info, 0, sizeof(inode_disk_t));
		sleeplock_init(&inode_cache[i].slk, "inode");
		inode_busy[i] = false;
	}
}

/*--------------------关于inode->index的增删查操作-----------------*/

/* 
	供free_data_blocks使用
	递归删除inode->index中的一个元素
	返回删除过程中是否遇到空的block_num (文件末尾)
*/
static bool __free_data_blocks(uint32 block_num, uint32 level)
{
	if (block_num == 0)
		return true;

	if (level == 0) {
		assert(bitmap_try_free_block(block_num),
		       "__free_data_blocks: free data block failed");
		return false;
	}

	buffer_t *buf = buffer_get(block_num);
	assert(buf != NULL, "__free_data_blocks: buffer_get failed");

	uint32 *index = (uint32 *)buf->data;
	uint32 index_count = BLOCK_SIZE / sizeof(uint32);
	bool meet_empty = false;

	for (uint32 i = 0; i < index_count; i++) {
		if (__free_data_blocks(index[i], level - 1)) {
			meet_empty = true;
			break;
		}
	}

	buffer_put(buf);
	assert(bitmap_try_free_block(block_num),
	       "__free_data_blocks: free index block failed");
	return meet_empty;
}

/* 
	释放inode管理的blocks
*/
static void free_data_blocks(uint32 *inode_index)
{
	unsigned int i;
	bool meet_empty = false;

	/* step-1: 释放直接映射的block */
	for (i = 0; i < INODE_INDEX_1; i++)
	{
		meet_empty = __free_data_blocks(inode_index[i], 0);
		if (meet_empty) return;
	}

	/* step-2: 释放一级间接映射的block */
	for (; i < INODE_INDEX_2; i++)
	{
		meet_empty = __free_data_blocks(inode_index[i], 1);
		if (meet_empty) return;
	}

	/* step-3: 释放二级间接映射的block */
	for (; i < INODE_INDEX_3; i++)
	{
		meet_empty = __free_data_blocks(inode_index[i], 2);
		if (meet_empty) return;		
	}

	panic("free_data_blocks: impossible!");
}

/* 每个索引块可容纳的块号数量 */
#define INODE_INDEX_ENTRIES (BLOCK_SIZE / sizeof(uint32))

/*
	查找一个已经存在的逻辑块映射, 不分配新块
	未映射或逻辑块号越界返回0
*/
static uint32 locate_existing_block(uint32 *inode_index, uint32 logical_block_num)
{
	if (logical_block_num < INODE_INDEX_1)
		return inode_index[logical_block_num];

	if (logical_block_num < INODE_BLOCK_INDEX_2) {
		uint32 rel = logical_block_num - INODE_INDEX_1;
		uint32 slot = INODE_INDEX_1 + rel / INODE_INDEX_ENTRIES;
		uint32 inner = rel % INODE_INDEX_ENTRIES;
		uint32 index_block_num = inode_index[slot];

		if (index_block_num == 0)
			return 0;

		buffer_t *buf = buffer_get(index_block_num);
		assert(buf != NULL, "locate_existing_block: buffer_get failed");
		uint32 data_block_num = ((uint32 *)buf->data)[inner];
		buffer_put(buf);
		return data_block_num;
	}

	if (logical_block_num < INODE_BLOCK_INDEX_3) {
		uint32 rel = logical_block_num - INODE_BLOCK_INDEX_2;
		uint32 outer = rel / INODE_INDEX_ENTRIES;
		uint32 inner = rel % INODE_INDEX_ENTRIES;
		uint32 top_block_num = inode_index[INODE_INDEX_2];

		if (top_block_num == 0)
			return 0;

		buffer_t *top_buf = buffer_get(top_block_num);
		assert(top_buf != NULL, "locate_existing_block: buffer_get failed");
		uint32 child_block_num = ((uint32 *)top_buf->data)[outer];
		buffer_put(top_buf);

		if (child_block_num == 0)
			return 0;

		buffer_t *child_buf = buffer_get(child_block_num);
		assert(child_buf != NULL, "locate_existing_block: buffer_get failed");
		uint32 data_block_num = ((uint32 *)child_buf->data)[inner];
		buffer_put(child_buf);
		return data_block_num;
	}

	return 0;
}

/*
	申请并清零一个block
	write_back为true时立即写回磁盘 (索引块使用)
*/
static uint32 inode_alloc_zero_block(bool write_back)
{
	uint32 block_num = bitmap_alloc_block();
	if (block_num == (uint32)-1)
		return (uint32)-1;

	buffer_t *buf = buffer_get(block_num);
	if (buf == NULL) {
		assert(bitmap_try_free_block(block_num),
		       "inode_alloc_zero_block: rollback free failed");
		return (uint32)-1;
	}

	memset(buf->data, 0, BLOCK_SIZE);
	if (write_back)
		buffer_write(buf);
	buffer_put(buf);
	return block_num;
}

/* 释放刚申请但尚未挂入inode索引树的block */
static void inode_free_new_block(uint32 block_num)
{
	if (block_num == 0 || block_num == (uint32)-1)
		return;
	assert(bitmap_try_free_block(block_num),
	       "inode_free_new_block: free failed");
}

/* 设置索引块中的一项并写回索引块 */
static bool inode_set_index_entry(uint32 index_block_num, uint32 entry, uint32 value)
{
	buffer_t *buf = buffer_get(index_block_num);
	if (buf == NULL)
		return false;

	((uint32 *)buf->data)[entry] = value;
	buffer_write(buf);
	buffer_put(buf);
	return true;
}

/*
	获取inode第logical_block_num个block的物理序号block_num
	调用者保证输入的logical_block_num只有两种情况:
	1. 属于已经分配的区域 (返回block_num)
	2. 将已经分配出去的区域往外扩展1个block (申请block并返回block_num)
	成功返回block_num, 失败返回-1
*/
static uint32 locate_or_add_block(uint32 *inode_index, uint32 logical_block_num)
{
	if (logical_block_num >= INODE_BLOCK_INDEX_3)
		return (uint32)-1;

	if (logical_block_num < INODE_INDEX_1) {
		if (inode_index[logical_block_num] != 0)
			return inode_index[logical_block_num];

		uint32 data_block_num = inode_alloc_zero_block(false);
		if (data_block_num == (uint32)-1)
			return (uint32)-1;
		inode_index[logical_block_num] = data_block_num;
		return data_block_num;
	}

	if (logical_block_num < INODE_BLOCK_INDEX_2) {
		uint32 rel = logical_block_num - INODE_INDEX_1;
		uint32 slot = INODE_INDEX_1 + rel / INODE_INDEX_ENTRIES;
		uint32 inner = rel % INODE_INDEX_ENTRIES;
		uint32 index_block_num = inode_index[slot];

		if (index_block_num != 0) {
			buffer_t *buf = buffer_get(index_block_num);
			if (buf == NULL)
				return (uint32)-1;
			uint32 data_block_num = ((uint32 *)buf->data)[inner];
			buffer_put(buf);

			if (data_block_num != 0)
				return data_block_num;

			data_block_num = inode_alloc_zero_block(false);
			if (data_block_num == (uint32)-1)
				return (uint32)-1;
			if (!inode_set_index_entry(index_block_num, inner, data_block_num)) {
				inode_free_new_block(data_block_num);
				return (uint32)-1;
			}
			return data_block_num;
		}

		uint32 new_index_block = inode_alloc_zero_block(true);
		if (new_index_block == (uint32)-1)
			return (uint32)-1;
		uint32 new_data_block = inode_alloc_zero_block(false);
		if (new_data_block == (uint32)-1) {
			inode_free_new_block(new_index_block);
			return (uint32)-1;
		}
		if (!inode_set_index_entry(new_index_block, inner, new_data_block)) {
			inode_free_new_block(new_data_block);
			inode_free_new_block(new_index_block);
			return (uint32)-1;
		}
		inode_index[slot] = new_index_block;
		return new_data_block;
	}

	uint32 rel = logical_block_num - INODE_BLOCK_INDEX_2;
	uint32 outer = rel / INODE_INDEX_ENTRIES;
	uint32 inner = rel % INODE_INDEX_ENTRIES;
	uint32 top_block_num = inode_index[INODE_INDEX_2];

	if (top_block_num == 0) {
		uint32 new_top_block = inode_alloc_zero_block(true);
		if (new_top_block == (uint32)-1)
			return (uint32)-1;
		uint32 new_child_block = inode_alloc_zero_block(true);
		if (new_child_block == (uint32)-1) {
			inode_free_new_block(new_top_block);
			return (uint32)-1;
		}
		uint32 new_data_block = inode_alloc_zero_block(false);
		if (new_data_block == (uint32)-1) {
			inode_free_new_block(new_child_block);
			inode_free_new_block(new_top_block);
			return (uint32)-1;
		}
		if (!inode_set_index_entry(new_child_block, inner, new_data_block)) {
			inode_free_new_block(new_data_block);
			inode_free_new_block(new_child_block);
			inode_free_new_block(new_top_block);
			return (uint32)-1;
		}
		if (!inode_set_index_entry(new_top_block, outer, new_child_block)) {
			inode_free_new_block(new_data_block);
			inode_free_new_block(new_child_block);
			inode_free_new_block(new_top_block);
			return (uint32)-1;
		}
		inode_index[INODE_INDEX_2] = new_top_block;
		return new_data_block;
	}

	buffer_t *top_buf = buffer_get(top_block_num);
	if (top_buf == NULL)
		return (uint32)-1;
	uint32 child_block_num = ((uint32 *)top_buf->data)[outer];
	buffer_put(top_buf);

	if (child_block_num == 0) {
		uint32 new_child_block = inode_alloc_zero_block(true);
		if (new_child_block == (uint32)-1)
			return (uint32)-1;
		uint32 new_data_block = inode_alloc_zero_block(false);
		if (new_data_block == (uint32)-1) {
			inode_free_new_block(new_child_block);
			return (uint32)-1;
		}
		if (!inode_set_index_entry(new_child_block, inner, new_data_block)) {
			inode_free_new_block(new_data_block);
			inode_free_new_block(new_child_block);
			return (uint32)-1;
		}
		if (!inode_set_index_entry(top_block_num, outer, new_child_block)) {
			inode_free_new_block(new_data_block);
			inode_free_new_block(new_child_block);
			return (uint32)-1;
		}
		return new_data_block;
	}

	buffer_t *child_buf = buffer_get(child_block_num);
	if (child_buf == NULL)
		return (uint32)-1;
	uint32 data_block_num = ((uint32 *)child_buf->data)[inner];
	buffer_put(child_buf);

	if (data_block_num != 0)
		return data_block_num;

	data_block_num = inode_alloc_zero_block(false);
	if (data_block_num == (uint32)-1)
		return (uint32)-1;
	if (!inode_set_index_entry(child_block_num, inner, data_block_num)) {
		inode_free_new_block(data_block_num);
		return (uint32)-1;
	}
	return data_block_num;
}

/*---------------------关于inode的管理: get dup lock unlock put----------------------*/

/* 
	磁盘里的inode <-> 内存里的inode
	调用者需要持有ip->slk并设置合理的inode_num
*/
void inode_rw(inode_t *ip, bool write)
{
	assert(ip != NULL, "inode_rw: ip is NULL");
	assert(sleeplock_holding(&ip->slk), "inode_rw: slk not held");
	assert(ip->inode_num < sb.total_inodes, "inode_rw: invalid inode_num");

	uint32 block_num = sb.inode_firstblock + ip->inode_num / INODE_PER_BLOCK;
	uint32 byte_offset = (ip->inode_num % INODE_PER_BLOCK) * sizeof(inode_disk_t);
	assert(byte_offset + sizeof(inode_disk_t) <= BLOCK_SIZE,
	       "inode_rw: byte_offset out of block");

	buffer_t *buf = buffer_get(block_num);
	assert(buf != NULL, "inode_rw: buffer_get failed");

	if (write) {
		memmove(buf->data + byte_offset, &ip->disk_info, sizeof(inode_disk_t));
		buffer_write(buf);
	} else {
		memmove(&ip->disk_info, buf->data + byte_offset, sizeof(inode_disk_t));
	}
	buffer_put(buf);
}

/*
	尝试在inode_cache里寻找是否存在目标inode
	如果不存在则申请一个空闲的inode
	如果没有空闲位置直接panic
	核心逻辑: ref++
*/
inode_t *inode_get(uint32 inode_num)
{
	assert(inode_num < sb.total_inodes, "inode_get: invalid inode_num");

	for (;;) {
		inode_t *free_ip = NULL;
		inode_t *busy_ip = NULL;
		inode_t *freeing_ip = NULL;

		spinlock_acquire(&lk_inode_cache);

		/* 优先命中已有且活跃的缓存对象 */
		for (uint32 i = 0; i < N_INODE; i++) {
			if (!inode_busy[i] && inode_cache[i].ref > 0 &&
			    inode_cache[i].inode_num == inode_num) {
				inode_cache[i].ref++;
				spinlock_release(&lk_inode_cache);
				return &inode_cache[i];
			}
		}

		/* 寻找空闲槽; 若同一inode正在创建/删除则等待其完成 */
		for (uint32 i = 0; i < N_INODE; i++) {
			if (inode_busy[i]) {
				if (inode_cache[i].inode_num == inode_num && busy_ip == NULL)
					busy_ip = &inode_cache[i];
				if (inode_cache[i].ref == 0 && freeing_ip == NULL)
					freeing_ip = &inode_cache[i];
			} else if (inode_cache[i].ref == 0 && free_ip == NULL) {
				free_ip = &inode_cache[i];
			}
		}

		if (busy_ip == NULL && free_ip != NULL) {
			free_ip->inode_num = inode_num;
			free_ip->ref = 1;
			free_ip->valid_info = false;
			spinlock_release(&lk_inode_cache);
			return free_ip;
		}

		if (busy_ip == NULL && free_ip == NULL)
			busy_ip = freeing_ip;

		if (busy_ip == NULL) {
			spinlock_release(&lk_inode_cache);
			panic("inode_get: inode cache is full");
		}

		spinlock_release(&lk_inode_cache);
		sleeplock_acquire(&busy_ip->slk);
		sleeplock_release(&busy_ip->slk);
	}
}

/*
	在磁盘里创建1个新的inode
	1. 查询和修改inode_bitmap
	2. 填充inode_region对应位置的inode
	注意: 返回的inode未上锁
*/
inode_t *inode_create(uint16 type, uint16 major, uint16 minor)
{
	uint32 inode_num = bitmap_alloc_inode();
	assert(inode_num != (uint32)-1, "inode_create: no free inode");

	inode_t *ip = NULL;
	uint32 idx = 0;

	for (;;) {
		inode_t *free_ip = NULL;
		uint32 free_idx = 0;
		inode_t *freeing_ip = NULL;
		inode_t *deleting_ip = NULL;
		bool duplicate = false;

		spinlock_acquire(&lk_inode_cache);

		for (uint32 i = 0; i < N_INODE; i++) {
			if (inode_busy[i]) {
				if (inode_cache[i].inode_num == inode_num) {
					if (inode_cache[i].ref == 0) {
						if (deleting_ip == NULL)
							deleting_ip = &inode_cache[i];
					} else {
						/* 同编号仍在活跃使用中, 属于异常的重复缓存 */
						duplicate = true;
					}
				}
				if (inode_cache[i].ref == 0 && freeing_ip == NULL)
					freeing_ip = &inode_cache[i];
			} else if (inode_cache[i].ref > 0 &&
				   inode_cache[i].inode_num == inode_num) {
				duplicate = true;
			} else if (inode_cache[i].ref == 0 && free_ip == NULL) {
				free_ip = &inode_cache[i];
				free_idx = i;
			}
		}

		if (duplicate) {
			spinlock_release(&lk_inode_cache);
			panic("inode_create: duplicate inode in cache");
		}

		/* 同编号槽位正在删除: 等待删除完成后再重新扫描 */
		if (deleting_ip != NULL) {
			spinlock_release(&lk_inode_cache);
			sleeplock_acquire(&deleting_ip->slk);
			sleeplock_release(&deleting_ip->slk);
			continue;
		}

		if (free_ip != NULL) {
			free_ip->inode_num = inode_num;
			free_ip->ref = 1;
			free_ip->valid_info = false;
			inode_busy[free_idx] = true;
			ip = free_ip;
			idx = free_idx;
			spinlock_release(&lk_inode_cache);
			break;
		}

		if (freeing_ip == NULL) {
			spinlock_release(&lk_inode_cache);
			panic("inode_create: inode cache is full");
		}

		spinlock_release(&lk_inode_cache);
		sleeplock_acquire(&freeing_ip->slk);
		sleeplock_release(&freeing_ip->slk);
	}

	sleeplock_acquire(&ip->slk);
	memset(&ip->disk_info, 0, sizeof(inode_disk_t));
	ip->disk_info.type = type;
	ip->disk_info.major = major;
	ip->disk_info.minor = minor;
	ip->disk_info.nlink = 1;
	ip->disk_info.size = 0;
	inode_rw(ip, true);
	ip->valid_info = true;
	/* 先清除忙标记再释放slk, 唤醒等待者时不会读到旧的busy状态 */
	spinlock_acquire(&lk_inode_cache);
	inode_busy[idx] = false;
	spinlock_release(&lk_inode_cache);
	sleeplock_release(&ip->slk);

	return ip;
}

/*
	ip->ref++ with lock proctect
*/
inode_t* inode_dup(inode_t* ip)
{
	assert(ip != NULL, "inode_dup: ip is NULL");
	uint32 idx = inode_cache_index(ip);

	spinlock_acquire(&lk_inode_cache);
	assert(ip->ref > 0, "inode_dup: ref is 0");
	assert(!inode_busy[idx], "inode_dup: inode slot is busy");
	ip->ref++;
	spinlock_release(&lk_inode_cache);

	return ip;
}

/*
	锁住inode
	如果inode->disk_info无效则更新一波
*/
void inode_lock(inode_t* ip)
{
	assert(ip != NULL, "inode_lock: ip is NULL");

	sleeplock_acquire(&ip->slk);
	if (!ip->valid_info) {
		inode_rw(ip, false);
		ip->valid_info = true;
	}
}

/*
	解锁inode
*/
void inode_unlock(inode_t *ip)
{
	assert(ip != NULL, "inode_unlock: ip is NULL");
	sleeplock_release(&ip->slk);
}

/*
	与inode_get相对应, 调用者释放inode资源
	如果达成某些条件, 可能触发彻底删除
*/
void inode_put(inode_t* ip)
{
	assert(ip != NULL, "inode_put: ip is NULL");
	uint32 idx = inode_cache_index(ip);

	spinlock_acquire(&lk_inode_cache);
	assert(ip->ref > 0, "inode_put: ref is 0");
	assert(!inode_busy[idx], "inode_put: inode slot is busy");
	ip->ref--;
	if (ip->ref > 0) {
		spinlock_release(&lk_inode_cache);
		return;
	}
	inode_busy[idx] = true;
	spinlock_release(&lk_inode_cache);

	/* 最后一个引用: 在slk保护下检查并执行删除, 随后失效缓存 */
	assert(!sleeplock_holding(&ip->slk), "inode_put: slk still held");
	sleeplock_acquire(&ip->slk);
	if (ip->valid_info && ip->disk_info.nlink == 0)
		inode_delete(ip);
	ip->valid_info = false;
	/* 删除与失效全部完成后才清除忙标记并释放slk唤醒等待者 */
	spinlock_acquire(&lk_inode_cache);
	inode_busy[idx] = false;
	spinlock_release(&lk_inode_cache);
	sleeplock_release(&ip->slk);
}

/*
	在磁盘里删除1个inode
	1. 修改inode_bitmap释放inode_region资源
	2. 修改block_bitmap释放block_region资源
	注意: 调用者需要持有ip->slk
*/
void inode_delete(inode_t *ip)
{
	assert(ip != NULL, "inode_delete: ip is NULL");
	assert(sleeplock_holding(&ip->slk), "inode_delete: slk not held");
	assert(ip->valid_info, "inode_delete: invalid disk_info");
	assert(ip->inode_num < sb.total_inodes, "inode_delete: invalid inode_num");

	free_data_blocks(ip->disk_info.index);
	assert(bitmap_try_free_inode(ip->inode_num),
	       "inode_delete: free inode failed");

	ip->valid_info = false;
}

/*----------------------基于inode的数据读写操作--------------------*/

/*
	基于inode的数据读取
	inode管理的数据空间逻辑上是一个连续的数组data
	需要拷贝data[offset,offset+len)到dst(用户态地址/内核态地址)
	返回读取的数据量(字节)
*/
uint32 inode_read_data(inode_t *ip, uint32 offset, uint32 len, void *dst, bool is_user_dst)
{
	assert(ip != NULL, "inode_read_data: ip is NULL");
	assert(sleeplock_holding(&ip->slk), "inode_read_data: slk not held");

	if (len == 0)
		return 0;
	assert(dst != NULL, "inode_read_data: dst is NULL");

	uint32 size = ip->disk_info.size;
	if (offset >= size)
		return 0;
	if (len > size - offset)
		len = size - offset;

	pgtbl_t pgtbl = NULL;
	if (is_user_dst) {
		proc_t *p = myproc();
		assert(p != NULL && p->pgtbl != NULL,
		       "inode_read_data: no current proc");
		pgtbl = p->pgtbl;
	}

	uint32 done = 0;
	while (done < len) {
		uint32 pos = offset + done;
		uint32 logical_block_num = pos / BLOCK_SIZE;
		uint32 block_offset = pos % BLOCK_SIZE;
		uint32 chunk = BLOCK_SIZE - block_offset;
		if (chunk > len - done)
			chunk = len - done;

		uint32 block_num = locate_existing_block(ip->disk_info.index,
		                                        logical_block_num);
		assert(block_num != 0 && block_num != (uint32)-1,
		       "inode_read_data: missing data block");

		buffer_t *buf = buffer_get(block_num);
		assert(buf != NULL, "inode_read_data: buffer_get failed");

		if (is_user_dst)
			uvm_copyout(pgtbl, (uint64)dst + done,
			            (uint64)(buf->data + block_offset), chunk);
		else
			memmove((uint8 *)dst + done, buf->data + block_offset, chunk);

		buffer_put(buf);
		done += chunk;
	}
	return done;
}

/*
	基于inode的数据写入
	inode管理的数据空间逻辑上是一个连续的数组data
	需要拷贝src(用户态地址/内核态地址)到data[offset,offset+len)
	返回写入的数据量(字节)
*/
uint32 inode_write_data(inode_t *ip, uint32 offset, uint32 len, void *src, bool is_user_src)
{
	assert(ip != NULL, "inode_write_data: ip is NULL");
	assert(sleeplock_holding(&ip->slk), "inode_write_data: slk not held");

	if (len == 0)
		return 0;
	assert(src != NULL, "inode_write_data: src is NULL");

	uint32 old_size = ip->disk_info.size;
	if (offset > old_size)
		return 0;
	if (len > INODE_MAX_SIZE - offset)
		return 0;

	pgtbl_t pgtbl = NULL;
	if (is_user_src) {
		proc_t *p = myproc();
		assert(p != NULL && p->pgtbl != NULL,
		       "inode_write_data: no current proc");
		pgtbl = p->pgtbl;
	}

	uint32 done = 0;
	while (done < len) {
		uint32 pos = offset + done;
		uint32 logical_block_num = pos / BLOCK_SIZE;
		uint32 block_offset = pos % BLOCK_SIZE;
		uint32 chunk = BLOCK_SIZE - block_offset;
		if (chunk > len - done)
			chunk = len - done;

		uint32 block_num = locate_or_add_block(ip->disk_info.index,
		                                      logical_block_num);
		if (block_num == (uint32)-1)
			break;

		buffer_t *buf = buffer_get(block_num);
		assert(buf != NULL, "inode_write_data: buffer_get failed");

		/* 仅紧邻旧文件末尾之后的新块需要清零 */
		if (pos - block_offset >= old_size)
			memset(buf->data, 0, BLOCK_SIZE);

		if (is_user_src)
			uvm_copyin(pgtbl, (uint64)(buf->data + block_offset),
			           (uint64)src + done, chunk);
		else
			memmove(buf->data + block_offset, (uint8 *)src + done, chunk);

		buffer_write(buf);
		buffer_put(buf);
		done += chunk;
	}

	if (done > 0 && offset + done > ip->disk_info.size) {
		ip->disk_info.size = offset + done;
		inode_rw(ip, true);
	}
	return done;
}

static char *inode_type_list[] = {"DATA", "DIR", "DEVICE"};

/* 输出inode信息(for debug) */
void inode_print(inode_t *ip, char* name)
{
	assert(sleeplock_holding(&ip->slk), "inode_print: slk");

	spinlock_acquire(&lk_inode_cache);

	printf("inode %s:\n", name);
	printf("ref = %d, inode_num = %d, valid_info = %d\n", ip->ref, ip->inode_num, ip->valid_info);
	printf("type = %s, major = %d, minor = %d, nlink = %d, size = %d\n", inode_type_list[ip->disk_info.type],
		ip->disk_info.major, ip->disk_info.minor, ip->disk_info.nlink, ip->disk_info.size);

	printf("index_list = [ ");
	for (int i = 0; i < INODE_INDEX_1; i++)
		printf("%d ", ip->disk_info.index[i]);
	printf("] [ ");
	for (int i = INODE_INDEX_1; i < INODE_INDEX_2; i++)
		printf("%d ", ip->disk_info.index[i]);
	printf("] [ ");
	for (int i = INODE_INDEX_2; i < INODE_INDEX_3; i++)
		printf("%d ", ip->disk_info.index[i]);
	printf("]\n\n");

	spinlock_release(&lk_inode_cache);
}
