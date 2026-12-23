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
uint32 dentry_transmit(inode_t *ip, uint64 dst, uint32 len, bool is_user_dst)
{

}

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
	if (path == NULL || name == NULL || path[0] != '/')
		return NULL;

	inode_t *cur = inode_get(ROOT_INODE);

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

		uint32 next_inode_num = dentry_search(cur, name);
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

/*
	将inode对应的完整路径填入path中(缓冲区长度为len)
	成功返回偏移量(从path+offset开始有效), 失败返回-1
*/
uint32 inode_to_path(inode_t *ip, char *path, uint32 len)
{

}

/*
	基于path创建新的inode
	成功返回inode, 失败返回NULL
*/
inode_t* path_create_inode(char *path, uint16 type, uint16 major, uint16 minor)
{

}

/*
	构建文件硬链接 (new_path 指向 old_path 指向的 inode)
	核心操作包括 nlink++ 和 dentry_create()
	注意: old_path指向的inode不能是目录类型的
	成功返回0, 失败返回-1
*/
uint32 path_link(char *old_path, char *new_path)
{

}

/*
	解除文件硬链接
	成功返回0, 失败返回-1
*/
uint32 path_unlink(char *path)
{

}
