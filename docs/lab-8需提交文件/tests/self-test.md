# 自主测试：多级索引边界读写与资源回收测试

## 测试名称

多级索引边界读写与资源回收测试。

## 测试目的

对应前置 Spec **D1：逻辑块到物理块**，验证 inode 的直接索引、一级间接索引、二级间接索引映射以及删除时的资源回收，重点检查：

1. 逻辑块 0～9 直接索引、10～2057 一级间接索引、2058 起二级间接索引的映射边界；
2. 连续写入逻辑块 0～2058 后，文件大小应为 `2059 * 4096 = 8433664` 字节；
3. 元数据在 `unlock`、`put` 后通过原 inode 编号重新 `get`、`lock`，验证 inode 缓存失效后能够通过底层 buffer 接口重新加载一致的元数据；测试未主动清空 buffer cache，无法单独证明实际 VirtIO 磁盘 I/O；
4. 在逻辑块边界前 2 字节开始读取 4 字节，验证跨块读取数据与写入规律一致；
5. 索引分配应为 2059 个数据块和 4 个索引块（`index[10]`、`index[11]`、`index[12]` 顶部索引块及二级子索引块）；
6. 设置 `nlink = 0` 并通过最后一次 `put` 删除 inode 后，inode bitmap 与 data bitmap 恢复至测试前状态，且不打印数千个已分配块号。

## 对应 Spec 决策

- **D1 逻辑块映射**：逻辑块 0～9 直接读取 `index[0..9]`；10～2057 通过 `index[10..11]` 指向的一级索引块查找；2058 起通过 `index[12]` 指向的二级索引块及子索引块查找。
- **D1 扩展与索引块资源**：仅在文件末尾逐块扩展；进入一级/二级间接区时按需分配并清零索引块与数据块，索引块本身也占用 data bitmap。
- **D1 删除回收**：删除 inode 时不仅释放数据块，还必须自底向上释放一级/二级索引块，最后释放 inode bitmap 位；本测试在删除后对两个 bitmap 的状态进行恢复校验。

## 测试原理

### 逻辑块边界与索引结构

每个索引块有 `BLOCK_SIZE / sizeof(uint32) = 4096 / 4 = 1024` 个块号槽位：

- 直接索引：10 个逻辑块（0～9）；
- 一级间接索引：2 个索引块 × 1024 = 2048 个逻辑块（10～2057）；
- 二级间接索引：`index[12]` 指向顶部索引块，顶部块的 1024 个槽位指向子索引块，每个子索引块再容纳 1024 个数据块（2058 起）。

本测试写入 2059 个逻辑块（0～2058），因此理论分配：

- 数据块：10（直接）+ 2048（两个一级索引块）+ 1（二级首块）= 2059；
- 索引块：2 个一级索引块 + 1 个二级顶部索引块 + 1 个二级子索引块 = 4。

测试按逻辑块号生成规律字节：`pattern(block, offset) = ((block % 251 + offset) & 0xFF)`，写入每个逻辑块的完整 4096 字节。三个边界前 2 字节开始的 4 字节跨越两个不同逻辑块，用于验证跨块读取以及直接/一级/二级切换处的索引映射计算；由于写入阶段按逻辑块逐块完整写入，本测试不直接声称验证了单次跨块写入。

### 元数据回读与资源恢复校验

写入完成后持有 inode 的睡眠锁，保存内存索引现场，再执行 `inode_unlock`、`inode_put` 使 inode 缓存失效；随后通过原 inode 编号 `inode_get`、`inode_lock` 检查 `size`、`valid_info` 和三个索引槽位，验证 inode 缓存失效后能够通过底层 buffer 接口重新加载一致的元数据。需要说明，本测试没有主动清空 buffer cache，重新加载时底层 buffer 仍可能命中缓存，因此无法单独证明发生了实际 VirtIO 磁盘重读；源码中 `inode_write_data` 在大小增长时调用 `inode_rw(ip, true)` 并通过 `buffer_write` 显式写回，是该一致性检查的实现基础。测试使用静态 4096 字节缓冲区 `selftest_block_buf`，避免内核栈溢出。bitmap 状态通过统计已分配 bit 数并计算整个 bitmap 区域的 FNV-1a 哈希记录，不逐块打印大量编号；删除后哈希与位计数均应与初始值一致。

## 测试环境与配置

- 测试代码基准提交：`4097cec`，从未修改的临时副本构建；
- 系统工具：`riscv64-linux-gnu-gcc 11.4.0`、`qemu-system-riscv64 5.1.0`；
- QEMU 配置：项目原有 `Makefile`，`CPUNUM=2`，`-m 128M`；
- 每次使用 fresh `target/mkfs/disk.img`（逻辑大小 `5373079552` 字节）；
- 临时副本中在 `src/kernel/fs/fs.c` 的 `fs_init()` 之前插入辅助函数、在 `inode_init();` 之后插入测试主体；正式仓库 `fs.c` 未保留测试代码；
- 执行命令：

  ```bash
  make -s build
  timeout 180s make -s run
  ```

## 测试代码

以下为临时副本中实际使用的代码。辅助函数与静态缓冲区放在 `src/kernel/fs/fs.c` 的 `fs_init()` 之前：

```c
/* 自主测试辅助函数与静态缓冲区 */
static uint8 selftest_block_buf[BLOCK_SIZE];
static uint8 selftest_read_buf[4];

static uint8 selftest_pattern(uint32 block, uint32 offset)
{
	return (uint8)(((block % 251u) + offset) & 0xFFu);
}

static void selftest_bitmap_stat(bool data, uint32 *used, uint32 *hash)
{
	uint32 first = data ? sb.data_bitmap_firstblock : sb.inode_bitmap_firstblock;
	uint32 blocks = data ? sb.data_bitmap_blocks : sb.inode_bitmap_blocks;
	uint32 h = 2166136261u;
	uint32 count = 0;

	for (uint32 b = 0; b < blocks; b++) {
		buffer_t *buf = buffer_get(first + b);
		assert(buf != NULL, "self-test: bitmap buffer_get failed");
		for (uint32 i = 0; i < BLOCK_SIZE; i++) {
			uint8 v = buf->data[i];
			h ^= v;
			h *= 16777619u;
			for (uint32 bit = 0; bit < 8; bit++) {
				if (v & (1u << bit))
					count++;
			}
		}
		buffer_put(buf);
	}

	*used = count;
	*hash = h;
}

static uint32 selftest_count_entries(uint32 block_num)
{
	buffer_t *buf = buffer_get(block_num);
	assert(buf != NULL, "self-test: index buffer_get failed");
	uint32 *entries = (uint32 *)buf->data;
	uint32 count = 0;
	for (uint32 i = 0; i < BLOCK_SIZE / sizeof(uint32); i++) {
		if (entries[i] != 0)
			count++;
	}
	buffer_put(buf);
	return count;
}

static uint32 selftest_read_entry(uint32 block_num, uint32 index)
{
	buffer_t *buf = buffer_get(block_num);
	assert(buf != NULL, "self-test: index buffer_get failed");
	uint32 value = ((uint32 *)buf->data)[index];
	buffer_put(buf);
	return value;
}
```

测试主体放在 `fs_init()` 末尾的 `inode_init();` 之后：

```c
	printf("============= self-test begin =============\n");

	uint32 inode_used0, data_used0, inode_hash0, data_hash0;
	selftest_bitmap_stat(false, &inode_used0, &inode_hash0);
	selftest_bitmap_stat(true, &data_used0, &data_hash0);
	printf("[1] initial bitmaps: inode used=%d hash=%x, data used=%d hash=%x\n",
	       (int)inode_used0, inode_hash0, (int)data_used0, data_hash0);
	assert(inode_used0 == 3 && data_used0 == 7,
	       "self-test: unexpected initial bitmap");

	inode_t *ip = inode_create(INODE_TYPE_DATA, INODE_MAJOR_DEFAULT,
	                           INODE_MINOR_DEFAULT);
	uint32 inode_num = ip->inode_num;
	printf("[2] create data inode_num=%d, write logical blocks 0..2058\n",
	       (int)inode_num);
	assert(inode_num == 3, "self-test: unexpected inode_num");

	inode_lock(ip);
	for (uint32 block = 0; block < 2059u; block++) {
		for (uint32 off = 0; off < BLOCK_SIZE; off++)
			selftest_block_buf[off] = selftest_pattern(block, off);
		uint32 written = inode_write_data(ip, block * BLOCK_SIZE,
		                                  BLOCK_SIZE, selftest_block_buf, false);
		assert(written == BLOCK_SIZE, "self-test: block write failed");
	}
	printf("    write complete: size=%d\n", (int)ip->disk_info.size);

	uint32 cached_l1_0 = ip->disk_info.index[INODE_INDEX_1];
	uint32 cached_l1_1 = ip->disk_info.index[INODE_INDEX_1 + 1];
	uint32 cached_top = ip->disk_info.index[INODE_INDEX_2];
	uint32 cached_child = selftest_read_entry(cached_top, 0);
	printf("[3] cached index: index[10]=%d index[11]=%d index[12]=%d child=%d\n",
	       (int)cached_l1_0, (int)cached_l1_1, (int)cached_top, (int)cached_child);

	inode_unlock(ip);
	inode_put(ip);
	ip = inode_get(inode_num);
	inode_lock(ip);

	uint32 expected_size = 2059u * BLOCK_SIZE;
	printf("[4] reload inode_num=%d: valid=%d type=%d size=%d "
	       "index[10]=%d index[11]=%d index[12]=%d\n",
	       (int)ip->inode_num, (int)ip->valid_info, (int)ip->disk_info.type,
	       (int)ip->disk_info.size, (int)ip->disk_info.index[INODE_INDEX_1],
	       (int)ip->disk_info.index[INODE_INDEX_1 + 1],
	       (int)ip->disk_info.index[INODE_INDEX_2]);
	assert(ip->valid_info && ip->inode_num == inode_num,
	       "self-test: inode reload failed");
	assert(ip->disk_info.type == INODE_TYPE_DATA,
	       "self-test: reloaded type mismatch");
	assert(ip->disk_info.size == expected_size,
	       "self-test: size mismatch");
	assert(ip->disk_info.index[INODE_INDEX_1] == cached_l1_0 &&
	       ip->disk_info.index[INODE_INDEX_1 + 1] == cached_l1_1 &&
	       ip->disk_info.index[INODE_INDEX_2] == cached_top,
	       "self-test: index metadata mismatch after reload");

	uint32 direct_entries = 0;
	for (uint32 i = 0; i < INODE_INDEX_1; i++) {
		if (ip->disk_info.index[i] != 0)
			direct_entries++;
	}
	uint32 l1_0_entries = selftest_count_entries(ip->disk_info.index[INODE_INDEX_1]);
	uint32 l1_1_entries = selftest_count_entries(ip->disk_info.index[INODE_INDEX_1 + 1]);
	uint32 top_entries = selftest_count_entries(ip->disk_info.index[INODE_INDEX_2]);
	uint32 l2_child = selftest_read_entry(ip->disk_info.index[INODE_INDEX_2], 0);
	uint32 child_entries = selftest_count_entries(l2_child);
	uint32 data_blocks = direct_entries + l1_0_entries + l1_1_entries + child_entries;
	uint32 index_blocks = 0;
	if (ip->disk_info.index[INODE_INDEX_1] != 0)
		index_blocks++;
	if (ip->disk_info.index[INODE_INDEX_1 + 1] != 0)
		index_blocks++;
	if (ip->disk_info.index[INODE_INDEX_2] != 0)
		index_blocks++;
	if (l2_child != 0)
		index_blocks++;

	printf("[5] index check: direct=%d l1[10].entries=%d l1[11].entries=%d "
	       "top.entries=%d l2child.entries=%d -> data_blocks=%d index_blocks=%d\n",
	       (int)direct_entries, (int)l1_0_entries, (int)l1_1_entries,
	       (int)top_entries, (int)child_entries,
	       (int)data_blocks, (int)index_blocks);
	assert(direct_entries == 10 && l1_0_entries == 1024 && l1_1_entries == 1024 &&
	       top_entries == 1 && child_entries == 1,
	       "self-test: index entry count mismatch");
	assert(data_blocks == 2059 && index_blocks == 4,
	       "self-test: data/index block count mismatch");

	uint32 inode_used1, data_used1, inode_hash1, data_hash1;
	selftest_bitmap_stat(false, &inode_used1, &inode_hash1);
	selftest_bitmap_stat(true, &data_used1, &data_hash1);
	printf("    bitmaps after write: inode used=%d, data used=%d (delta=%d)\n",
	       (int)inode_used1, (int)data_used1, (int)(data_used1 - data_used0));
	assert(inode_used1 == inode_used0 + 1 &&
	       data_used1 == data_used0 + 2059u + 4u,
	       "self-test: bitmap allocation count mismatch");

	printf("[6] boundary reads (4 bytes starting 2 bytes before boundary):\n");
	uint32 boundaries[3] = {9u, 1033u, 2057u};
	for (uint32 bi = 0; bi < 3u; bi++) {
		uint32 left = boundaries[bi];
		uint32 start = (left + 1u) * BLOCK_SIZE - 2u;
		uint32 got = inode_read_data(ip, start, 4, selftest_read_buf, false);
		assert(got == 4, "self-test: boundary read length failed");

		uint32 expected[4];
		for (uint32 j = 0; j < 4u; j++) {
			uint32 abs = start + j;
			expected[j] = selftest_pattern(abs / BLOCK_SIZE, abs % BLOCK_SIZE);
			assert(selftest_read_buf[j] == (uint8)expected[j],
			       "self-test: boundary byte mismatch");
		}
		printf("    block %d->%d @%d bytes=%d,%d,%d,%d expected=%d,%d,%d,%d PASS\n",
		       (int)left, (int)(left + 1u), (int)start,
		       (int)selftest_read_buf[0], (int)selftest_read_buf[1],
		       (int)selftest_read_buf[2], (int)selftest_read_buf[3],
		       (int)expected[0], (int)expected[1], (int)expected[2], (int)expected[3]);
	}

	printf("[7] delete inode %d (nlink=0, unlock, put)\n", (int)inode_num);
	ip->disk_info.nlink = 0;
	inode_unlock(ip);
	inode_put(ip);

	uint32 inode_used2, data_used2, inode_hash2, data_hash2;
	selftest_bitmap_stat(false, &inode_used2, &inode_hash2);
	selftest_bitmap_stat(true, &data_used2, &data_hash2);
	printf("    bitmaps after delete: inode used=%d hash=%x (init=%x), "
	       "data used=%d hash=%x (init=%x)\n",
	       (int)inode_used2, inode_hash2, inode_hash0,
	       (int)data_used2, data_hash2, data_hash0);
	assert(inode_used2 == inode_used0 && inode_hash2 == inode_hash0,
	       "self-test: inode bitmap not restored");
	assert(data_used2 == data_used0 && data_hash2 == data_hash0,
	       "self-test: data bitmap not restored");
	printf("    inode bitmap restored: PASS\n");
	printf("    data bitmap restored: PASS\n");

	printf("self-test: ALL PASS\n");
	printf("============= test end =============\n");
	while (1);
```

## 测试步骤

1. 计算并记录 fresh 镜像的 inode bitmap 与 data bitmap 已分配 bit 数及字节哈希；
2. 调用 `inode_create(INODE_TYPE_DATA, ...)` 创建 inode，确认编号为 3；
3. 锁定 inode，循环生成逻辑块 0～2058 的规律数据并调用 `inode_write_data` 写入，检查每次返回 `BLOCK_SIZE`；
4. 保存内存中的 `index[10]`、`index[11]`、`index[12]` 及二级子索引块号；执行 `inode_unlock`、`inode_put`，再通过原编号 `inode_get`、`inode_lock`，检查 `valid_info`、类型、`size=8433664` 与索引槽位是否一致；
5. 统计直接项、两个一级索引块、顶部索引块、二级子索引块中的非零项，验证数据块 2059 个、索引块 4 个，并检查写入后 bitmap 增量与 2059+4=2063 一致；
6. 从逻辑块 9→10、1033→1034、2057→2058 三个边界前 2 字节处调用 `inode_read_data(..., 4, ...)`，逐字节对照规律数据；
7. 设置 `nlink = 0`，执行 `inode_unlock`、`inode_put` 触发删除；重新统计两个 bitmap 的 bit 数和哈希，与初始状态比较。

## 预期结果

- 初始 bitmap：inode 已分配 bit 数为 3，data 已分配 bit 数为 7；
- 写入完成后 `size = 8433664`；`index[10]`、`index[11]`、`index[12]` 指向有效索引块，二级子索引块有效；释放 inode 引用前保存的 `size`、类型、索引槽位与重新加载后的元数据一致；
- 直接索引 10 项，一级索引块各 1024 项，顶部索引块 1 项，二级子索引块 1 项，合计数据块 2059 个、索引块 4 个；
- 写入后 bitmap 增量为 2063 个 data 位（2059 数据块 + 4 索引块）及 1 个 inode 位；
- 三个边界读取 4 字节分别为 `7,8,10,11`、`27,28,30,31`、`47,48,50,51`；
- 删除后 inode bitmap 与 data bitmap 的 bit 数和哈希均恢复到初始值，最终输出 `self-test: ALL PASS`。

## 实际运行结果

在测试代码基准提交 `4097cec` 的独立临时副本中执行 `make -s build` 与 `make -s run`，`docs/lab-8-test-logs/self-test.log` 保存的完整实际串口输出如下：

```text
cpu 0 is booting!
cpu 1 is booting!

disk layout information:
1. super block:  block[0]
2. inode bitmap: block[1 - 2]
3. inode region: block[3 - 1026]
4. data bitmap:  block[1027 - 1066]
5. data region:  block[1067 - 1311786]
block size = 4096 Byte, total size = 5124 MB, total inode = 65536

============= self-test begin =============
[1] initial bitmaps: inode used=3 hash=3ee59dc2, data used=7 hash=1c009dba
[2] create data inode_num=3, write logical blocks 0..2058
    write complete: size=8433664
[3] cached index: index[10]=1084 index[11]=2109 index[12]=3134 child=3135
[4] reload inode_num=3: valid=1 type=0 size=8433664 index[10]=1084 index[11]=2109 index[12]=3134
[5] index check: direct=10 l1[10].entries=1024 l1[11].entries=1024 top.entries=1 l2child.entries=1 -> data_blocks=2059 index_blocks=4
    bitmaps after write: inode used=4, data used=2070 (delta=2063)
[6] boundary reads (4 bytes starting 2 bytes before boundary):
    block 9->10 @40958 bytes=7,8,10,11 expected=7,8,10,11 PASS
    block 1033->1034 @4235262 bytes=27,28,30,31 expected=27,28,30,31 PASS
    block 2057->2058 @8429566 bytes=47,48,50,51 expected=47,48,50,51 PASS
[7] delete inode 3 (nlink=0, unlock, put)
    bitmaps after delete: inode used=3 hash=3ee59dc2 (init=3ee59dc2), data used=7 hash=1c009dba (init=1c009dba)
    inode bitmap restored: PASS
    data bitmap restored: PASS
self-test: ALL PASS
============= test end =============
```

截图：

![自主测试截图](self-test.png)

## 结果分析

- 初始 bitmap 记录为 inode `3` 位、data `7` 位（hashes `3ee59dc2`、`1c009dba`）；写入 2059 个逻辑块后 inode bitmap 增至 `4` 位、data bitmap 增至 `2070` 位，增量为 `2070 - 7 = 2063 = 2059 + 4`，与理论上 2059 个数据块和 4 个索引块一致。
- 写入后实际索引值为 `index[10]=1084`、`index[11]=2109`、`index[12]=3134`，二级子索引块 `3135`；重新 `get`、`lock` 后 `valid_info=1`、类型 `DATA`、`size=8433664` 及索引槽位均与写入完成、释放 inode 引用前保存的状态一致，说明 inode 缓存失效后能够通过底层 buffer 接口重新加载一致的元数据。需要明确，本测试没有主动清空 buffer cache，无法单独证明重新加载时发生了实际 VirtIO 磁盘重读；源码中 `inode_write_data` 的 `inode_rw(ip, true)` 与 `buffer_write` 是显式写回机制。
- 索引结构统计得到直接项 `10`、一级索引项各 `1024`、顶部索引项 `1`、二级子索引项 `1`，换算数据块 `2059`、索引块 `4`，覆盖了直接→一级→二级的全部边界。
- 三个边界读取分别得到 `7,8,10,11`、`27,28,30,31`、`47,48,50,51`，与按逻辑块号生成的规律完全一致，说明跨块读取、块内偏移计算和三级索引映射均正确；写入阶段按逻辑块完整写入，本测试不直接声称验证了单次跨块写入。
- 删除后 inode bitmap 恢复为 `3` 位、哈希 `3ee59dc2`，data bitmap 恢复为 `7` 位、哈希 `1c009dba`，与初始记录完全相同，证明 2059 个数据块、4 个索引块和 inode 3 均已正确回收。
- 本测试直接覆盖 D1 的索引层级切换、跨块读取、inode 缓存失效后的元数据一致性及删除资源回收；写入阶段按逻辑块逐块完整写入，未直接验证单次跨块写入。未测试故障注入（如 buffer 耗尽、损坏索引指针）或并发删除/创建竞争，这些另行由专项修复和验证记录覆盖。

## 结论

自主测试全部通过（`self-test: ALL PASS`）。在本次测试覆盖的连续写入（按逻辑块逐块完整写入）、三级索引边界跨块读取、inode 缓存失效后的元数据加载一致性（测试未清空 buffer cache，不能单独证明实际 VirtIO 磁盘 I/O）和删除回收场景中，文件大小、数据块/索引块数量、跨块读取数据正确性及 inode/data bitmap 恢复均符合前置 Spec D1 的预期。
