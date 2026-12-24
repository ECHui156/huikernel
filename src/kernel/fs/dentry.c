/*
 * HuiKernel
 *
 * 基础来源：ECNU OSLab 2026 课程实验框架（Lab8 起阶段性框架）
 * 上游仓库：https://gitee.com/liu-yan-0221/ecnu-oslab-2026-task
 * 上游文件：src/kernel/fs/dentry.c（other/lab9 @ a5b97aa）
 * 参考版本：a5b97aa
 *
 * 本文件由 HuiKernel 项目组在上述基础上修改。
 * 修改记录（依据 Git 提交历史）：
 *   2026-12-22  合入教师 Lab8 骨架；实现目录项查找、创建、删除、遍历与绝对路径解析。
 *   2026-12-23  修复路径截断和目录项编号校验；实现相对路径、硬链接、父子目录 nlink、目录连续读逻辑偏移及已删除 cwd 边界。
 *   2026-12-24  补充来源及修改声明。
 *
 * 许可：GNU General Public License v2.0，见仓库根目录 LICENSE。
 * 详细来源及增量说明：docs/SOURCE-ATTRIBUTION.md
 */

#include "mod.h"

extern super_block_t sb;

/*
	出于简化目的的假设:
	如果inode_disk.type == INODE_TYPE_DIR
	那么inode_disk.size <= BLOCKSIZE (只有inode_disk.index[0]有效)
	也就是说, 单个目录最多包含BLOCKSIZE / sizeof(dentry)个目录项

	另外, INODE_TYPE_DATA要求数据之间没有空隙
	但是对于INODE_TYPE_DIR来说是无法做到的(目录项的删除很常见)
	因此, ip->size代表block中已经使用的空间大小
*/


/*----------------dentry的查找、增加、删除操作-----------------*/

/*
	在目录ip中查找是否存在名字为name的目录项
	如果找到了返回目录项中存储的inode_num
	如果没找到返回INVALID_INODE_NUM
	注意: 调用者需要持有ip->slk
*/
uint32 dentry_search(inode_t *ip, char *name)
{
	assert(ip != NULL, "dentry_search: ip is NULL");
	assert(sleeplock_holding(&ip->slk), "dentry_search: slk not held");
	assert(ip->disk_info.type == INODE_TYPE_DIR, "dentry_search: not dir");
	if (name == NULL || name[0] == '\0')
		return INVALID_INODE_NUM;
	if (ip->disk_info.index[0] == 0 || ip->disk_info.size == 0)
		return INVALID_INODE_NUM;

	buffer_t *buf = buffer_get(ip->disk_info.index[0]);
	assert(buf != NULL, "dentry_search: buffer_get failed");

	dentry_t *entries = (dentry_t *)buf->data;
	uint32 found = INVALID_INODE_NUM;
	for (uint32 i = 0; i < DENTRY_PER_BLOCK; i++) {
		if (entries[i].name[0] != '\0' &&
		    strncmp(entries[i].name, name, MAXLEN_FILENAME) == 0) {
			found = entries[i].inode_num;
			break;
		}
	}

	buffer_put(buf);
	return found;
}

/*
	在目录ip中查找是否存在序号为inode_num的目录项
	如果存在则将它的名字拷贝到name, 返回name_len
	如果不存在则返回-1
	注意: 调用者需要持有ip->slk
*/
uint32 dentry_search_2(inode_t *ip, uint32 inode_num, char *name)
{
	assert(ip != NULL, "dentry_search_2: ip is NULL");
	assert(sleeplock_holding(&ip->slk), "dentry_search_2: slk not held");
	assert(ip->disk_info.type == INODE_TYPE_DIR, "dentry_search_2: not dir");
	if (name == NULL)
		return (uint32)-1;
	if (ip->disk_info.index[0] == 0 || ip->disk_info.size == 0)
		return (uint32)-1;

	buffer_t *buf = buffer_get(ip->disk_info.index[0]);
	if (buf == NULL)
		return (uint32)-1;

	dentry_t *entries = (dentry_t *)buf->data;
	uint32 result = (uint32)-1;
	for (uint32 i = 0; i < DENTRY_PER_BLOCK; i++) {
		if (entries[i].name[0] == '\0')
			continue;
		if (entries[i].inode_num != inode_num)
			continue;

		uint32 name_len = 0;
		while (name_len < MAXLEN_FILENAME &&
		       entries[i].name[name_len] != '\0')
			name_len++;
		if (name_len == MAXLEN_FILENAME)
			name_len = MAXLEN_FILENAME - 1;
		memmove(name, entries[i].name, name_len);
		name[name_len] = '\0';
		result = name_len;
		break;
	}

	buffer_put(buf);
	return result;
}

/*
	在目录ip中寻找空闲槽位, 插入新的dentry
	如果成功插入则返回这个目录项的偏移量(还需要更新size)
	如果插入失败(没有空间/发生重名)返回-1
	注意: 调用者需要持有ip->slk
*/
uint32 dentry_create(inode_t *ip, uint32 inode_num, char *name)
{
	assert(ip != NULL, "dentry_create: ip is NULL");
	assert(sleeplock_holding(&ip->slk), "dentry_create: slk not held");
	assert(ip->disk_info.type == INODE_TYPE_DIR, "dentry_create: not dir");

	if (inode_num >= sb.total_inodes)
		return (uint32)-1;
	if (name == NULL)
		return (uint32)-1;

	int name_len = strlen(name);
	if (name_len <= 0 || name_len >= MAXLEN_FILENAME)
		return (uint32)-1;
	for (int i = 0; i < name_len; i++) {
		if (name[i] == '/')
			return (uint32)-1;
	}

	/* 空目录首次插入: 按需分配并清零目录数据块 */
	if (ip->disk_info.index[0] == 0) {
		uint32 block_num = bitmap_alloc_block();
		if (block_num == (uint32)-1)
			return (uint32)-1;

		buffer_t *buf = buffer_get(block_num);
		if (buf == NULL) {
			assert(bitmap_try_free_block(block_num),
			       "dentry_create: rollback free failed");
			return (uint32)-1;
		}

		memset(buf->data, 0, BLOCK_SIZE);
		dentry_t *entry = (dentry_t *)buf->data;
		memmove(entry->name, name, (uint32)name_len + 1);
		entry->inode_num = inode_num;
		buffer_write(buf);
		buffer_put(buf);

		ip->disk_info.index[0] = block_num;
		ip->disk_info.size = sizeof(dentry_t);
		inode_rw(ip, true);
		return 0;
	}

	buffer_t *buf = buffer_get(ip->disk_info.index[0]);
	assert(buf != NULL, "dentry_create: buffer_get failed");

	dentry_t *entries = (dentry_t *)buf->data;
	uint32 free_idx = DENTRY_PER_BLOCK;

	/* 优先复用最靠前的空槽, 同时检查完整名称是否重复 */
	for (uint32 i = 0; i < DENTRY_PER_BLOCK; i++) {
		if (entries[i].name[0] == '\0') {
			if (free_idx == DENTRY_PER_BLOCK)
				free_idx = i;
			continue;
		}
		if (strncmp(entries[i].name, name, MAXLEN_FILENAME) == 0) {
			buffer_put(buf);
			return (uint32)-1;
		}
	}

	if (free_idx == DENTRY_PER_BLOCK) {
		buffer_put(buf);
		return (uint32)-1;
	}

	uint32 offset = free_idx * (uint32)sizeof(dentry_t);
	memset(&entries[free_idx], 0, sizeof(dentry_t));
	memmove(entries[free_idx].name, name, (uint32)name_len + 1);
	entries[free_idx].inode_num = inode_num;
	buffer_write(buf);
	buffer_put(buf);

	uint32 new_size = offset + (uint32)sizeof(dentry_t);
	if (new_size > ip->disk_info.size) {
		ip->disk_info.size = new_size;
		inode_rw(ip, true);
	}
	return offset;
}

/*
	在目录ip下删除名称为name的dentry, 返回它的inode_num
	如果匹配失败或者遇到非法情况返回INVALID_INODE_NUM
	注意: 调用者需要持有ip->slk
*/
uint32 dentry_delete(inode_t *ip, char *name)
{
	assert(ip != NULL, "dentry_delete: ip is NULL");
	assert(sleeplock_holding(&ip->slk), "dentry_delete: slk not held");
	assert(ip->disk_info.type == INODE_TYPE_DIR, "dentry_delete: not dir");
	if (name == NULL || name[0] == '\0')
		return INVALID_INODE_NUM;
	if (ip->disk_info.index[0] == 0 || ip->disk_info.size == 0)
		return INVALID_INODE_NUM;

	buffer_t *buf = buffer_get(ip->disk_info.index[0]);
	assert(buf != NULL, "dentry_delete: buffer_get failed");

	dentry_t *entries = (dentry_t *)buf->data;
	uint32 found_idx = DENTRY_PER_BLOCK;
	uint32 result = INVALID_INODE_NUM;

	for (uint32 i = 0; i < DENTRY_PER_BLOCK; i++) {
		if (entries[i].name[0] != '\0' &&
		    strncmp(entries[i].name, name, MAXLEN_FILENAME) == 0) {
			found_idx = i;
			result = entries[i].inode_num;
			break;
		}
	}

	if (found_idx == DENTRY_PER_BLOCK) {
		buffer_put(buf);
		return result;
	}

	memset(&entries[found_idx], 0, sizeof(dentry_t));

	/* 保留中间空槽, 仅收缩末尾连续空槽对应的size */
	uint32 new_size = 0;
	for (uint32 i = DENTRY_PER_BLOCK; i > 0; i--) {
		if (entries[i - 1].name[0] != '\0') {
			new_size = i * (uint32)sizeof(dentry_t);
			break;
		}
	}

	buffer_write(buf);
	buffer_put(buf);

	if (new_size != ip->disk_info.size) {
		ip->disk_info.size = new_size;
		inode_rw(ip, true);
	}
	return result;
}

/*
	向缓冲区[dst, dst + len)中填充有效的dentry
	返回成功填充的数据量(字节)
	注意: 调用者需持有ip->slk
*/
uint32 dentry_transmit_from(inode_t *ip, uint32 offset, uint64 dst,
                            uint32 len, bool is_user_dst)
{
	assert(ip != NULL, "dentry_transmit_from: ip is NULL");
	assert(sleeplock_holding(&ip->slk), "dentry_transmit_from: slk not held");
	assert(ip->disk_info.type == INODE_TYPE_DIR, "dentry_transmit_from: not dir");
	if (dst == 0 || len < (uint32)sizeof(dentry_t) ||
	    (offset % (uint32)sizeof(dentry_t)) != 0)
		return 0;
	if (ip->disk_info.index[0] == 0 || ip->disk_info.size == 0)
		return 0;

	proc_t *p = NULL;
	if (is_user_dst) {
		p = myproc();
		assert(p != NULL && p->pgtbl != NULL,
		       "dentry_transmit_from: no current proc");
	}

	buffer_t *buf = buffer_get(ip->disk_info.index[0]);
	if (buf == NULL)
		return 0;

	dentry_t *entries = (dentry_t *)buf->data;
	uint32 skip = offset / (uint32)sizeof(dentry_t);
	uint32 copied = 0;
	for (uint32 i = 0; i < DENTRY_PER_BLOCK; i++) {
		if (entries[i].name[0] == '\0')
			continue;
		if (skip > 0) {
			skip--;
			continue;
		}
		if ((uint32)sizeof(dentry_t) > len - copied)
			break;
		if (is_user_dst)
			uvm_copyout(p->pgtbl, dst + copied,
			            (uint64)&entries[i], (uint32)sizeof(dentry_t));
		else
			memmove((void *)(dst + copied), &entries[i],
			        (uint32)sizeof(dentry_t));
		copied += (uint32)sizeof(dentry_t);
	}

	buffer_put(buf);
	return copied;
}

uint32 dentry_transmit(inode_t *ip, uint64 dst, uint32 len, bool is_user_dst)
{
	return dentry_transmit_from(ip, 0, dst, len, is_user_dst);
}

/*
	返回目录有效目录项组成的逻辑字节流大小
	调用者需要持有ip->slk
*/
uint32 dentry_logical_size(inode_t *ip)
{
	assert(ip != NULL, "dentry_logical_size: ip is NULL");
	assert(sleeplock_holding(&ip->slk), "dentry_logical_size: slk not held");
	assert(ip->disk_info.type == INODE_TYPE_DIR, "dentry_logical_size: not dir");

	if (ip->disk_info.index[0] == 0 || ip->disk_info.size == 0)
		return 0;

	buffer_t *buf = buffer_get(ip->disk_info.index[0]);
	if (buf == NULL)
		return 0;

	dentry_t *entries = (dentry_t *)buf->data;
	uint32 count = 0;
	for (uint32 i = 0; i < DENTRY_PER_BLOCK; i++) {
		if (entries[i].name[0] != '\0')
			count++;
	}

	buffer_put(buf);
	return count * (uint32)sizeof(dentry_t);
}

/* 以下 dentry_print 由 ECNU OSLab 2026 Lab8 框架提供。 */
/* 输出目录中所有有效目录项的信息 (for debug) */
void dentry_print(inode_t *ip)
{
	assert(sleeplock_holding(&ip->slk), "dentry_print: slk!");
	assert(ip->disk_info.type == INODE_TYPE_DIR, "dentry_print: not dir!");

	dentry_t *de;
	buffer_t *buf;

	if (ip->disk_info.index[0] == 0)
		panic("dentry_print: invalid index[0]!");
	
	printf("inode_num = %d, dentries:\n", ip->inode_num);

	buf = buffer_get(ip->disk_info.index[0]);
	for (de = (dentry_t*)(buf->data); de < (dentry_t*)(buf->data + BLOCK_SIZE); de++)
	{
		if (de->name[0] != 0) {
			printf("dentry: offset = %d, inode_num = %d, name = %s\n",
				(uint32)((uint8*)de - buf->data), de->inode_num, de->name);
		}
	}
	buffer_put(buf);

	printf("\n");
}

/* 以下 get_element 由 ECNU OSLab 2026 Lab8 框架提供；路径解析实现由 HuiKernel 项目组基于教师接口完成。 */
/*------------------从文件名到文件路径-----------------*/

/*
	Examples:
	get_element("a/bb/c", name) = "bb/c" + name = "a"
	get_element("///aa//bb", name) = "bb" + name = "aa"
	get_element("aaa", name) = "" + name = "aaa"
	get_element("", name) = NULL + name = ""
	get_element("//", name) = NULL + name = ""
*/
static char* get_element(char *path, char *name)
{
	/* 跳过前置的'/' */
    while (*path == '/')
		path++;

	/* 如果遇到末尾了则返回 */
    if (*path == 0) {
		name[0] = 0;
		return NULL;
	}

	/* 记录起点位置 */
    char *start = path;
    
	/* 推进path直到遇到'/'或者到达末尾 */
	while (*path != '/' && *path != 0)
        path++;

	/* 提取到的name的长度 */
    int len = path - start;
	len = MIN(len, MAXLEN_FILENAME-1);
	
	/* 设置name */
	memmove(name, start, len);
	name[len] = 0;

	/* 跳过后置的'/' */
    while (*path == '/') path++;

    return path;
}
/*
	根据文件路径(/A/B/C)查找对应inode(inode_B or inode_C)
	如果find_parent_inode == true, 返回父节点inode, name为下一级子节点的名字
	如果find_parent_inode == false, 返回子节点inode, name无意义
	如果失败返回NULL
*/
static inode_t* __path_to_inode(char *path, char *name, bool find_parent_inode)
{
	if (path == NULL || name == NULL || path[0] == '\0')
		return NULL;

	inode_t *cur;
	if (path[0] == '/') {
		cur = inode_get(ROOT_INODE);
	} else {
		proc_t *p = myproc();
		if (p == NULL || p->cwd == NULL)
			return NULL;
		cur = inode_dup(p->cwd);
	}

	while (1) {
		/* 检查原始路径分量长度, 避免get_element截断后误匹配 */
		const char *component = path;
		while (*component == '/')
			component++;
		const char *component_end = component;
		while (*component_end != '\0' && *component_end != '/')
			component_end++;
		if ((uint32)(component_end - component) >= MAXLEN_FILENAME) {
			inode_put(cur);
			return NULL;
		}

		char *rest = get_element(path, name);
		if (rest == NULL) {
			/* 根路径: 普通查找返回根, 父目录查找失败 */
			if (find_parent_inode) {
				inode_put(cur);
				return NULL;
			}
			return cur;
		}

		/* 父目录查找: 当前节点即父目录, 末级名称已写入name */
		if (find_parent_inode && *rest == '\0') {
			inode_lock(cur);
			bool is_dir = (cur->disk_info.type == INODE_TYPE_DIR);
			inode_unlock(cur);
			if (!is_dir) {
				inode_put(cur);
				return NULL;
			}
			return cur;
		}

		/* 普通逐层查找: 仅持有当前节点的睡眠锁 */
		inode_lock(cur);
		if (cur->disk_info.type != INODE_TYPE_DIR) {
			inode_unlock(cur);
			inode_put(cur);
			return NULL;
		}

		if (strncmp(name, ".", MAXLEN_FILENAME) == 0) {
			inode_unlock(cur);
			path = rest;
			continue;
		}

		uint32 next_inode_num;
		if (strncmp(name, "..", MAXLEN_FILENAME) == 0)
			next_inode_num = dentry_search(cur, "..");
		else
			next_inode_num = dentry_search(cur, name);

		if (next_inode_num == INVALID_INODE_NUM ||
		    next_inode_num >= sb.total_inodes) {
			inode_unlock(cur);
			inode_put(cur);
			return NULL;
		}

		inode_t *next = inode_get(next_inode_num);
		inode_unlock(cur);
		inode_put(cur);

		cur = next;
		path = rest;
	}
}
/*
	基于path寻找inode
	失败返回NULL
*/
inode_t* path_to_inode(char *path)
{
	char name[MAXLEN_FILENAME];
	return __path_to_inode(path, name, false);
}

/* 
	基于path寻找inode->parent, 将inode->name放入name
	失败返回NULL, 同时name无效
*/
inode_t* path_to_parent_inode(char *path, char *name)
{
	return __path_to_inode(path, name, true);
}


/* 检查路径末级名称是否可用于创建/链接/删除 */
static bool component_name_valid(const char *name)
{
	if (name == NULL || name[0] == '\0')
		return false;
	if (strncmp(name, ".", MAXLEN_FILENAME) == 0 ||
	    strncmp(name, "..", MAXLEN_FILENAME) == 0)
		return false;

	uint32 len = 0;
	while (name[len] != '\0') {
		if (len >= MAXLEN_FILENAME - 1 || name[len] == '/')
			return false;
		len++;
	}
	return true;
}

/* 判断已加锁目录是否为空, 忽略空槽以及.和.. */
static bool directory_is_empty_locked(inode_t *ip)
{
	assert(ip != NULL, "directory_is_empty_locked: ip is NULL");
	assert(sleeplock_holding(&ip->slk),
	       "directory_is_empty_locked: slk not held");
	assert(ip->disk_info.type == INODE_TYPE_DIR,
	       "directory_is_empty_locked: not dir");

	if (ip->disk_info.index[0] == 0)
		return true;

	buffer_t *buf = buffer_get(ip->disk_info.index[0]);
	if (buf == NULL)
		return false;

	dentry_t *entries = (dentry_t *)buf->data;
	bool empty = true;
	for (uint32 i = 0; i < DENTRY_PER_BLOCK; i++) {
		if (entries[i].name[0] == '\0')
			continue;
		if (strncmp(entries[i].name, ".", MAXLEN_FILENAME) == 0 ||
		    strncmp(entries[i].name, "..", MAXLEN_FILENAME) == 0)
			continue;
		empty = false;
		break;
	}

	buffer_put(buf);
	return empty;
}

/*
	将inode对应的完整路径填入path中(缓冲区长度为len)
	成功返回偏移量(从path+offset开始有效), 失败返回-1
*/
uint32 inode_to_path(inode_t *ip, char *path, uint32 len)
{
	if (ip == NULL || path == NULL || len == 0)
		return (uint32)-1;

	inode_t *cur = inode_dup(ip);
	if (cur->inode_num == ROOT_INODE) {
		inode_lock(cur);
		bool is_dir = (cur->disk_info.type == INODE_TYPE_DIR);
		inode_unlock(cur);
		inode_put(cur);
		if (!is_dir || len < 2)
			return (uint32)-1;
		path[len - 2] = '/';
		path[len - 1] = '\0';
		return len - 2;
	}

	if (len < 2) {
		inode_put(cur);
		return (uint32)-1;
	}

	uint32 start = len - 1;
	path[start] = '\0';
	uint32 max_steps = len / 2;
	if (max_steps > sb.total_inodes)
		max_steps = sb.total_inodes;
	uint32 steps = 0;

	while (1) {
		inode_lock(cur);
		if (cur->disk_info.type != INODE_TYPE_DIR) {
			inode_unlock(cur);
			break;
		}

		uint32 child_num = cur->inode_num;
		uint32 parent_num = dentry_search(cur, "..");
		inode_unlock(cur);

		if (parent_num == INVALID_INODE_NUM ||
		    parent_num >= sb.total_inodes ||
		    parent_num == child_num)
			break;

		inode_t *parent = inode_get(parent_num);
		inode_put(cur);
		cur = parent;

		if (++steps > max_steps)
			break;

		inode_lock(cur);
		if (cur->disk_info.type != INODE_TYPE_DIR) {
			inode_unlock(cur);
			break;
		}

		char name[MAXLEN_FILENAME];
		uint32 name_len = dentry_search_2(cur, child_num, name);
		if (name_len == (uint32)-1 || name_len == 0 ||
		    name_len >= MAXLEN_FILENAME || name_len + 1 > start) {
			inode_unlock(cur);
			break;
		}

		start -= name_len + 1;
		path[start] = '/';
		memmove(path + start + 1, name, name_len);

		if (cur->inode_num == ROOT_INODE) {
			inode_unlock(cur);
			inode_put(cur);
			return start;
		}
		inode_unlock(cur);
	}

	inode_put(cur);
	return (uint32)-1;
}

/*
	基于path创建新的inode
	成功返回inode, 失败返回NULL
*/
inode_t* path_create_inode(char *path, uint16 type, uint16 major, uint16 minor)
{
	char name[MAXLEN_FILENAME];
	if (path == NULL || path[0] == '\0')
		return NULL;

	inode_t *parent = path_to_parent_inode(path, name);
	if (parent == NULL)
		return NULL;
	if (!component_name_valid(name)) {
		inode_put(parent);
		return NULL;
	}

	inode_lock(parent);
	if (parent->disk_info.type != INODE_TYPE_DIR ||
	    parent->disk_info.nlink <= 0) {
		inode_unlock(parent);
		inode_put(parent);
		return NULL;
	}
	if (dentry_search(parent, name) != INVALID_INODE_NUM) {
		inode_unlock(parent);
		inode_put(parent);
		return NULL;
	}
	if (type == INODE_TYPE_DIR &&
	    parent->disk_info.nlink >= 0x7fff) {
		inode_unlock(parent);
		inode_put(parent);
		return NULL;
	}

	inode_t *child = inode_create(type, major, minor);
	inode_lock(child);

	bool dot_created = false;
	bool dotdot_created = false;
	if (type == INODE_TYPE_DIR) {
		if (dentry_create(child, child->inode_num, ".") == (uint32)-1)
			goto fail_child;
		dot_created = true;
		if (dentry_create(child, parent->inode_num, "..") == (uint32)-1)
			goto fail_child;
		dotdot_created = true;
	}

	if (dentry_create(parent, child->inode_num, name) == (uint32)-1)
		goto fail_child;
	if (type == INODE_TYPE_DIR) {
		parent->disk_info.nlink++;
		inode_rw(parent, true);
	}

	inode_unlock(child);
	inode_unlock(parent);
	inode_put(parent);
	return child;

fail_child:
	if (dotdot_created)
		dentry_delete(child, "..");
	if (dot_created)
		dentry_delete(child, ".");
	child->disk_info.nlink = 0;
	inode_rw(child, true);
	inode_unlock(child);
	inode_put(child);
	inode_unlock(parent);
	inode_put(parent);
	return NULL;
}

/*
	构建文件硬链接 (new_path 指向 old_path 指向的 inode)
	核心操作包括 nlink++ 和 dentry_create()
	注意: old_path指向的inode不能是目录类型的
	成功返回0, 失败返回-1
*/
uint32 path_link(char *old_path, char *new_path)
{
	char name[MAXLEN_FILENAME];
	if (old_path == NULL || old_path[0] == '\0' ||
	    new_path == NULL || new_path[0] == '\0')
		return (uint32)-1;

	inode_t *src = path_to_inode(old_path);
	if (src == NULL)
		return (uint32)-1;

	inode_t *parent = path_to_parent_inode(new_path, name);
	if (parent == NULL) {
		inode_put(src);
		return (uint32)-1;
	}
	if (!component_name_valid(name)) {
		inode_put(parent);
		inode_put(src);
		return (uint32)-1;
	}

	inode_lock(src);
	if (src->disk_info.type == INODE_TYPE_DIR ||
	    src->disk_info.nlink <= 0 || src->disk_info.nlink >= 0x7fff) {
		inode_unlock(src);
		inode_put(parent);
		inode_put(src);
		return (uint32)-1;
	}
	src->disk_info.nlink++;
	inode_rw(src, true);
	uint32 src_num = src->inode_num;
	inode_unlock(src);

	bool linked = false;
	inode_lock(parent);
	if (parent->disk_info.type == INODE_TYPE_DIR &&
	    parent->disk_info.nlink > 0 &&
	    dentry_search(parent, name) == INVALID_INODE_NUM) {
		if (dentry_create(parent, src_num, name) != (uint32)-1)
			linked = true;
	}
	inode_unlock(parent);

	if (!linked) {
		inode_lock(src);
		if (src->disk_info.nlink > 0) {
			src->disk_info.nlink--;
			inode_rw(src, true);
		}
		inode_unlock(src);
	}

	inode_put(parent);
	inode_put(src);
	return linked ? 0 : (uint32)-1;
}

/*
	解除文件硬链接
	成功返回0, 失败返回-1
*/
uint32 path_unlink(char *path)
{
	char name[MAXLEN_FILENAME];
	if (path == NULL || path[0] == '\0')
		return (uint32)-1;

	inode_t *parent = path_to_parent_inode(path, name);
	if (parent == NULL)
		return (uint32)-1;
	if (!component_name_valid(name)) {
		inode_put(parent);
		return (uint32)-1;
	}

	inode_lock(parent);
	if (parent->disk_info.type != INODE_TYPE_DIR) {
		inode_unlock(parent);
		inode_put(parent);
		return (uint32)-1;
	}

	uint32 target_num = dentry_search(parent, name);
	if (target_num == INVALID_INODE_NUM ||
	    target_num >= sb.total_inodes ||
	    target_num == ROOT_INODE ||
	    target_num == parent->inode_num) {
		inode_unlock(parent);
		inode_put(parent);
		return (uint32)-1;
	}

	inode_t *target = inode_get(target_num);
	inode_lock(target);
	bool is_dir = (target->disk_info.type == INODE_TYPE_DIR);
	bool ok = true;
	if (is_dir)
		ok = directory_is_empty_locked(target);
	if (ok && target->disk_info.nlink <= 0)
		ok = false;
	if (ok && is_dir && parent->disk_info.nlink < 2)
		ok = false;

	if (ok) {
		uint32 deleted = dentry_delete(parent, name);
		if (deleted != target_num) {
			ok = false;
		} else {
			target->disk_info.nlink--;
			inode_rw(target, true);
			if (is_dir) {
				parent->disk_info.nlink--;
				inode_rw(parent, true);
			}
		}
	}

	inode_unlock(target);
	inode_unlock(parent);
	inode_put(target);
	inode_put(parent);
	return ok ? 0 : (uint32)-1;
}
