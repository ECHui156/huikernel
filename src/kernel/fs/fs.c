/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab7 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/fs/fs.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-12-21  合入教师 Lab7 骨架。
 *   2026-12-22  实现超级块读取校验、file 表初始化、inode 初始化接入及失败路径处理。
 *   2026-12-23  完成 Lab9 文件对象、设备分发与文件资源接口；修复目录连续读及全局 file 表耗尽创建顺序。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "mod.h"

super_block_t sb; /* 超级块 */

file_t file_table[N_FILE]; // 文件资源池
spinlock_t lk_file_table; // 保护它的锁

/* 初始化file_table (依赖后续阶段接通file操作) */
void file_init()
{
	memset(file_table, 0, sizeof(file_table));
	spinlock_init(&lk_file_table, "file_table");
}

/* 从file_table中获取1个空闲file */
file_t* file_alloc()
{
	spinlock_acquire(&lk_file_table);
	for (uint32 i = 0; i < N_FILE; i++) {
		if (file_table[i].ref == 0) {
			memset(&file_table[i], 0, sizeof(file_t));
			file_table[i].ref = 1;
			spinlock_release(&lk_file_table);
			return &file_table[i];
		}
	}
	spinlock_release(&lk_file_table);
	return NULL;
}

/* 校验文件打开模式 */
static bool file_open_mode_valid(uint32 open_mode)
{
	uint32 allowed = FILE_OPEN_CREATE | FILE_OPEN_READ | FILE_OPEN_WRITE;
	if ((open_mode & ~allowed) != 0)
		return false;
	if ((open_mode & (FILE_OPEN_READ | FILE_OPEN_WRITE)) == 0)
		return false;
	return true;
}

/*
	根据路径打开文件 (指定打开模式)
	成功返回file, 失败返回NULL
*/
file_t* file_open(char *path, uint32 open_mode)
{
	if (path == NULL || path[0] == '\0' || !file_open_mode_valid(open_mode))
		return NULL;

	file_t *file = file_alloc();
	if (file == NULL)
		return NULL;

	inode_t *ip = path_to_inode(path);
	if (ip == NULL) {
		if ((open_mode & FILE_OPEN_CREATE) == 0)
			goto fail;
		ip = path_create_inode(path, INODE_TYPE_DATA,
		                       INODE_MAJOR_DEFAULT, INODE_MINOR_DEFAULT);
		if (ip == NULL)
			goto fail;
	}

	inode_lock(ip);
	uint16 type = (uint16)ip->disk_info.type;
	uint16 major = (uint16)ip->disk_info.major;
	bool valid = true;
	if (type == INODE_TYPE_DIR) {
		if (open_mode & FILE_OPEN_WRITE)
			valid = false;
	} else if (type == INODE_TYPE_DIVICE) {
		if (!device_open_check(major, open_mode))
			valid = false;
	} else if (type != INODE_TYPE_DATA) {
		valid = false;
	}
	inode_unlock(ip);

	if (!valid)
		goto fail;

	file->ip = ip;
	file->readable = (open_mode & FILE_OPEN_READ) != 0;
	file->writbale = (open_mode & FILE_OPEN_WRITE) != 0;
	file->offset = 0;
	return file;

fail:
	if (ip != NULL)
		inode_put(ip);
	file_close(file);
	return NULL;
}

/* 关闭文件 */
void file_close(file_t *file)
{
	if (file == NULL)
		return;

	inode_t *ip = NULL;
	spinlock_acquire(&lk_file_table);
	assert(file->ref > 0, "file_close: ref is 0");
	file->ref--;
	if (file->ref == 0) {
		ip = file->ip;
		memset(file, 0, sizeof(file_t));
	}
	spinlock_release(&lk_file_table);

	if (ip != NULL)
		inode_put(ip);
}

/* 读取文件内容, 返回读到的字节数量 */
uint32 file_read(file_t* file, uint32 len, uint64 dst, bool is_user_dst)
{
	if (file == NULL || file->ip == NULL || !file->readable)
		return 0;
	if (len == 0 || dst == 0)
		return 0;

	inode_t *ip = file->ip;
	inode_lock(ip);
	uint16 type = (uint16)ip->disk_info.type;

	if (type == INODE_TYPE_DATA) {
		uint32 got = inode_read_data(ip, file->offset, len,
		                             (void *)dst, is_user_dst);
		if (got > 0)
			file->offset += got;
		inode_unlock(ip);
		return got;
	}

	if (type == INODE_TYPE_DIR) {
		uint32 got = dentry_transmit_from(ip, file->offset, dst, len,
		                                  is_user_dst);
		if (got > 0)
			file->offset += got;
		inode_unlock(ip);
		return got;
	}

	if (type == INODE_TYPE_DIVICE) {
		uint16 major = (uint16)ip->disk_info.major;
		inode_unlock(ip);
		return device_read_data(major, len, dst, is_user_dst);
	}

	inode_unlock(ip);
	return 0;
}

/* 写入文件内容, 返回写入的字节数量 */
uint32 file_write(file_t* file, uint32 len, uint64 src, bool is_user_src)
{
	if (file == NULL || file->ip == NULL || !file->writbale)
		return 0;
	if (len == 0 || src == 0)
		return 0;

	inode_t *ip = file->ip;
	inode_lock(ip);
	uint16 type = (uint16)ip->disk_info.type;

	if (type == INODE_TYPE_DATA) {
		uint32 put = inode_write_data(ip, file->offset, len,
		                              (void *)src, is_user_src);
		if (put > 0)
			file->offset += put;
		inode_unlock(ip);
		return put;
	}

	if (type == INODE_TYPE_DIVICE) {
		uint16 major = (uint16)ip->disk_info.major;
		inode_unlock(ip);
		return device_write_data(major, len, src, is_user_src);
	}

	/* 目录和未知类型不允许写入 */
	inode_unlock(ip);
	return 0;
}

/*
	读/写指针的移动
	对于不合理的lseek_offset, 只做尽力而为的移动
	返回新的file->offset
*/
uint32 file_lseek(file_t *file, uint32 lseek_offset, uint32 lseek_flag)
{
	if (file == NULL || file->ip == NULL)
		return (uint32)-1;
	if (lseek_flag != FILE_LSEEK_SET &&
	    lseek_flag != FILE_LSEEK_ADD &&
	    lseek_flag != FILE_LSEEK_SUB)
		return (uint32)-1;

	inode_t *ip = file->ip;
	inode_lock(ip);
	uint16 type = (uint16)ip->disk_info.type;
	uint32 size = (type == INODE_TYPE_DIR)
	              ? dentry_logical_size(ip)
	              : ip->disk_info.size;
	uint64 candidate;

	if (lseek_flag == FILE_LSEEK_SET) {
		candidate = lseek_offset;
	} else if (lseek_flag == FILE_LSEEK_ADD) {
		candidate = (uint64)file->offset + lseek_offset;
	} else {
		if (lseek_offset > file->offset)
			candidate = 0;
		else
			candidate = file->offset - lseek_offset;
	}

	if (candidate > size)
		candidate = size;
	if (type == INODE_TYPE_DIR)
		candidate -= candidate % (uint32)sizeof(dentry_t);
	file->offset = (uint32)candidate;
	uint32 result = file->offset;
	inode_unlock(ip);
	return result;
}

/* file->ref++ with lock protect */
file_t* file_dup(file_t* file)
{
	if (file == NULL)
		return NULL;

	spinlock_acquire(&lk_file_table);
	if (file->ref == 0) {
		spinlock_release(&lk_file_table);
		return NULL;
	}
	file->ref++;
	spinlock_release(&lk_file_table);
	return file;
}

/* 获取文件参数, 成功返回0, 失败返回-1 */
uint32 file_get_stat(file_t* file, uint64 user_dst)
{
	if (file == NULL || file->ip == NULL || user_dst == 0)
		return (uint32)-1;

	inode_t *ip = file->ip;
	file_stat_t stat;
	inode_lock(ip);
	stat.type = (uint16)ip->disk_info.type;
	stat.nlink = (uint16)ip->disk_info.nlink;
	stat.size = ip->disk_info.size;
	stat.inode_num = ip->inode_num;
	stat.offset = file->offset;
	inode_unlock(ip);

	proc_t *p = myproc();
	if (p == NULL || p->pgtbl == NULL)
		return (uint32)-1;
	uvm_copyout(p->pgtbl, user_dst, (uint64)&stat, (uint32)sizeof(file_stat_t));
	return 0;
}

/* 基于superblock输出磁盘布局信息 (for debug) */
static void sb_print()
{
	printf("\ndisk layout information:\n");
	printf("1. super block:  block[0]\n");
	printf("2. inode bitmap: block[%d - %d]\n", sb.inode_bitmap_firstblock,
		sb.inode_bitmap_firstblock + sb.inode_bitmap_blocks - 1);
	printf("3. inode region: block[%d - %d]\n", sb.inode_firstblock,
		sb.inode_firstblock + sb.inode_blocks - 1);
	printf("4. data bitmap:  block[%d - %d]\n", sb.data_bitmap_firstblock,
		sb.data_bitmap_firstblock + sb.data_bitmap_blocks - 1);
	printf("5. data region:  block[%d - %d]\n", sb.data_firstblock,
		sb.data_firstblock + sb.data_blocks - 1);
	printf("block size = %d Byte, total size = %d MB, total inode = %d\n\n", sb.block_size,
		(int)((unsigned long long)(sb.total_blocks) * sb.block_size / 1024 / 1024), sb.total_inodes);
}

/* 文件系统初始化 */
void fs_init()
{
	buffer_init();

	buffer_t *buf = buffer_get(FS_SB_BLOCK);
	assert(buf != NULL, "fs_init: failed to get superblock buffer");
	memmove(&sb, buf->data, sizeof(super_block_t));
	buffer_put(buf);

	assert(sb.magic_num == FS_MAGIC, "fs_init: invalid superblock magic");
	sb_print();

	inode_init();
	file_init();
	device_init();
}