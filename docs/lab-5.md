# LAB-5 实验报告：系统调用流程建立 + 用户态虚拟内存管理

## 1. 实验目标

1. 建立规范的系统调用流程：用户程序通过 `ecall` 进入 `trap_user_handler`，按 `a7` 中的系统调用号经 `syscall()` 跳转表分发，参数从 trapframe 中的 `a0`～`a5` 读取，返回值写回 `a0`
2. 打通用户态与内核态的数据迁移：实现 `uvm_copyin`、`uvm_copyout`、`uvm_copyin_str`，支持非页对齐地址与跨页复制，并检查用户页权限
3. 实现用户堆的手动伸缩与用户栈的自动扩展：
   - 堆：`sys_brk`、`uvm_heap_grow`、`uvm_heap_ungrow`，维护不可收缩的初始堆顶 `heap_base`
   - 栈：识别 13/15 号页故障，调用 `uvm_ustack_grow` 连续补齐缺失页
4. 实现 `mmap_region_node` 资源仓库与 `mmap`/`munmap`：
   - 节点池：`mmap_init`、`mmap_region_alloc`、`mmap_region_free`
   - 进程已分配区域链：`uvm_mmap_find`、`uvm_mmap`、`uvm_munmap`、`sys_mmap`、`sys_munmap`
5. 实现用户页表的复制与销毁：`uvm_copy_pgtbl`、`uvm_destroy_pgtbl`；正常启动路径在 `proc_make_first()` 前调用一次 `mmap_init()`

## 2. 实现内容

| 文件 | 新增实现 |
| --- | --- |
| `src/kernel/mem/mmap.c` | `mmap_init` 初始化空闲节点链与自旋锁；`mmap_region_alloc` 加锁摘取节点；`mmap_region_free` 加锁归还节点 |
| `src/kernel/mem/uvm.c` | 数据复制、堆/栈管理、mmap 区域查找/建立/解除、页表复制与递归销毁 |
| `src/kernel/syscall/sysfunc.c` | `sys_copyin/sys_copyout/sys_copyinstr/sys_brk/sys_mmap/sys_munmap` 服务函数与调试输出 |
| `src/kernel/mem/method.h` | 将 `uvm_mmap` 声明由 `void` 同步改为返回 `uint64` |
| `src/kernel/trap/trap_user.c` | `ecall` 分支调用 `syscall()`；13/15 号页故障调用 `uvm_ustack_grow` 并保持 `sepc` 重试 |
| `src/kernel/proc/type.h` | `proc_t` 增加 `heap_base`（与已有的 `mmap` 字段配合） |
| `src/kernel/proc/proc.c` | 首进程初始化 `heap_top`、`heap_base` 与 `mmap = NULL` |
| `src/kernel/main.c` | CPU0 在 `proc_make_first()` 前调用 `mmap_init()` |

### 2.1 用户态与内核态的数据迁移

用户地址由用户页表翻译，内核不能将用户虚拟地址当作普通指针直接解引用。`uvm_copyin` / `uvm_copyout` 都按“页”循环处理：

1. 用 `ALIGN_DOWN` 得到当前用户虚拟页 `page_va`，计算页内偏移与本轮可复制字节数 `chunk = min(len, PGSIZE - offset)`；
2. 通过 `vm_getpte(pgtbl, page_va, false)` 查找用户页表项，检查 `PTE_V`、叶子页（`!PTE_CHECK`）以及方向对应的权限：
   - `copyin`（用户→内核）检查 `PTE_U | PTE_R`；
   - `copyout`（内核→用户）检查 `PTE_U | PTE_W`；
3. 将虚拟页转换为物理页地址加上偏移后，用 `memmove` 复制 `chunk` 字节；
4. 推进源、目的与剩余长度，下一页重新翻译——连续虚拟页对应的物理页不一定连续，不能只翻译第一次地址。

`uvm_copyin_str` 按字节调用 `uvm_copyin`，最多复制 `maxlen` 字节，遇到 `\0` 时把终止符一并复制后停止；它返回 `void`，上限内未遇到 `\0` 时不保证终止。因此 `sys_copyinstr` 使用 `char buf[STR_MAXLEN + 1]`，调用时传入 `STR_MAXLEN`，再在自身容量内设置 `buf[STR_MAXLEN] = '\0'`，不会越界写 `dst[maxlen]`。

对应的测试系统调用：

- `sys_copyin`：从 `arg_uint64(0)` 取用户数组地址、`arg_uint32(1)` 取元素个数，按 `n * sizeof(int)` 换算字节数并分批复制，逐个输出 `get a number from user: ...`，成功返回 `0`；
- `sys_copyout`：向用户地址写入固定数组 `{1,2,3,4,5}`，返回拷贝的元素个数 `5`；
- `sys_copyinstr`：复制并输出用户字符串，成功返回 `0`。

### 2.2 系统调用分发

`trap_user_handler` 在确认 `scause == 8`（U-mode `ecall`）后，将保存的 `sepc` 加 4 越过当前 `ecall` 指令，然后调用 `syscall()`：

- `syscall()` 读取 `p->tf->a7` 得到系统调用号，通过跳转表调用对应 `sys_*` 函数，并将返回值写入 `p->tf->a0`；
- 参数读取辅助函数 `arg_uint32/arg_uint64/arg_str` 从 trapframe 的 `a0`～`a5` 读取参数，避免直接接触用户虚拟地址；
- 未知系统调用号打印信息后 panic。

### 2.3 堆的字节边界与用户栈自动扩展

**堆管理：**

- `proc_t` 增加 `heap_base`，在 `proc_make_first` 中记录不可收缩的初始堆顶 `USER_BASE + PGSIZE`，后续修改 `heap_top` 不影响它；
- `sys_brk(new_heap_top)`：
  - 参数为 0 时查询当前 `heap_top`（输出 `look event`）；
  - 拒绝 `new_heap_top < heap_base` 或 `> MMAP_BEGIN`，返回 `(uint64)-1` 且不修改状态；
  - 相等时不做任何页操作（输出 `equal event`）；
  - 增大或缩小时检查 64 位差值不超过 `uint32` 可表示范围，调用 `uvm_heap_grow` / `uvm_heap_ungrow`，更新 `heap_top` 并输出 `grow/ungrow event` 与 `vm_print`；
- `uvm_heap_grow` 按页边界计算需要新映射的页范围 `[ALIGN_UP(cur_top), ALIGN_UP(new_top))`，逐页 `pmem_alloc(false)` 并映射为 `PTE_R | PTE_W | PTE_U`；若新顶仍在已映射的末页内则不重复分配；
- `uvm_heap_ungrow` 只解除完整落在新堆顶以上的页，保留包含新堆顶非对齐字节的那一页，物理页由 `vm_unmappages(..., true)` 释放。

**用户栈扩展：**

- 用户栈顶端为 `TRAPFRAME`，当前已分配 `[TRAPFRAME - ustack_npage * PGSIZE, TRAPFRAME)`；
- `trap_user_handler` 对 `trap_id == 13 || trap_id == 15` 的 Load/Store Page Fault 打印 `page fault occured! trap id = ...`，调用 `uvm_ustack_grow(p->pgtbl, p->ustack_npage, stval)`；
- `uvm_ustack_grow` 将 `fault_addr` 向下页对齐，要求 `page_va >= MMAP_END` 且 `fault_addr < old_stack_bottom`，并先检查缺失区间所有页均未映射（避免把已映射页的权限错误当作扩栈）；随后从 `page_va` 到 `old_stack_bottom` 逐页申请物理页并映射为 `PTE_R | PTE_W | PTE_U`，返回新的页数；
- 成功时更新 `p->ustack_npage`，**不修改 `sepc`**，由 `sret` 重新执行触发缺页的指令；失败返回 `(uint64)-1` 后 panic。

### 2.4 mmap_region_node 仓库

`mmap.c` 维护 `node_list[N_MMAP]`、头节点 `list_head` 和自旋锁 `list_lk`：

- `mmap_init` 初始化锁，清空节点数组，按 `node_list[0] -> node_list[1] -> ... -> node_list[N_MMAP-1]` 建立空闲链；
- `mmap_region_alloc` 在锁内从 `list_head.next` 摘除一个节点，空池时 panic；返回前清空 `begin/npages/next`，返回内层 `mmap_region_t *`（与包装结构起始地址相同）；
- `mmap_region_free` 校验节点属于 `node_list` 后，在锁内头插回空闲链；
- 正常启动时由 CPU0 在 `proc_make_first()` 前调用一次 `mmap_init()`；节点池专项测试自行调用初始化。

### 2.5 mmap 与 munmap

进程的 `p->mmap` 链描述**已分配**区域，按 `begin` 递增且不重叠、不相邻：

- `uvm_mmap_find` 从 `MMAP_BEGIN` 开始扫描链，在每个已分配节点前的空隙以及最后一个节点到 `MMAP_END` 的尾部空间中寻找首个长度不小于 `len` 的区间，返回其起始地址；失败返回 0；
- `uvm_mmap(begin, npages, perm)` 返回 `uint64`：
  1. 校验页数、区域大小及显式 `begin` 的页对齐与范围；
  2. `begin == 0` 时调用 `uvm_mmap_find` 自动选址，失败则 panic；
  3. 在有序链中找到插入位置并检查重叠；
  4. 分配新节点插入链中，若与后一个节点相邻则调用 `mmap_merge(new, next, true)`，若与前一个节点相邻则调用 `mmap_merge(prev, new, true)`，正确处理 `next` 指针与节点释放；
  5. 为本次请求区间 `[begin, begin + npages * PGSIZE)` 的每一页申请用户物理页并以 `perm | PTE_U` 建立映射（测试中 `perm` 为 `PTE_R | PTE_W`，最终 PTE flags 为 23）；
- `uvm_munmap(begin, npages)` 校验参数与单节点覆盖后：
  - 对完整覆盖的节点：删除节点并归还仓库；
  - 裁剪左端或右端：修改 `begin` / `npages`；
  - 删除中间部分：先申请新节点保留右段，再修改原节点保留左段；
  - 通过 `vm_unmappages(..., true)` 清除目标页表并释放对应物理页；
- `sys_mmap` / `sys_munmap` 在系统调用层校验：
  - 长度非零且按页对齐、起始地址对齐且在 `[MMAP_BEGIN, MMAP_END)` 内、无地址溢出；
  - `sys_mmap` 检查与现有区域重叠，非法返回 `-1`，成功返回 `uvm_mmap` 选定的实际起始地址；
  - `sys_munmap` 检查目标区间完全位于某个已分配区域，非法返回 `-1`，成功返回 `0`；
  - 成功后按 README 要求输出 `uvm_show_mmaplist(p->mmap)`、`vm_print(p->pgtbl)` 与空行。

### 2.6 用户页表的复制与销毁

**销毁：**

- `uvm_destroy_pgtbl(pgtbl)` 先处理两个固定映射：
  - `vm_unmappages(pgtbl, TRAPFRAME, PGSIZE, true)`：释放进程私有 trapframe；
  - `vm_unmappages(pgtbl, TRAMPOLINE, PGSIZE, false)`：只解除映射，不释放共享跳板页；
- `destroy_pgtbl(pgtbl, 3)` 递归遍历三级页表：
  - 跳过无效 PTE；
  - `PTE_CHECK` 为真的中间页表项递归处理子表，并在调用结束后释放子页表页（来自内核区 `pmem_free(..., true)`）；
  - 叶子项释放其管理的用户物理页（来自用户区 `pmem_free(..., false)`）；
  - 最后释放当前页表页（`pmem_free(..., true)`）。

**复制：**

`uvm_copy_pgtbl(old, new, heap_top, ustack_npage, mmap)` 复用 `copy_range`：

- 复制 `[USER_BASE, heap_top)`：覆盖代码、数据及当前堆；
- 复制 `[TRAPFRAME - ustack_npage * PGSIZE, TRAPFRAME)`：已分配的用户栈；
- 遍历 `mmap` 链表，复制每个已分配 mmap 区域；
- `copy_range` 对每个虚拟页查出旧 PTE、申请新用户物理页、`memmove` 整页数据，并按原 `PTE_FLAGS` 建立新映射，因此副本与旧表物理页独立且权限一致；
- 不复制 trapframe 与 trampoline，它们由新进程页表初始化流程准备。

## 3. 运行结果

`make build` 无警告、无错误通过。以下输出均在临时副本中替换 `initcode.c` 或 `main.c` 后通过 QEMU 实际运行得到。

**测试 1：用户态与内核态的数据迁移**

```text
cpu 0 is booting!
get a number from user: 1
get a number from user: 2
get a number from user: 3
get a number from user: 4
get a number from user: 5
get string for user: hello, world
```

完整输出见 `docs/lab-5需提交文件/tests/official-test-1.png`。

**测试 2：堆与用户栈**

堆测试的调试输出：

```text
look event: ret_heap_top = 0x0000000000002000
grow event: ret_heap_top = 0x000000000000b000
equal event: ret_heap_top = 0x000000000000b000
ungrow event: ret_heap_top = 0x0000000000006000
```

对应页表变化：`look` 时只有代码页；`grow` 后新增堆物理页 2–10（flags 23）；`equal` 时页表不变；`ungrow` 后回收物理页 6–10，保留页 2–5。截图见 `official-test-2-01.png`、`official-test-2-02.png`。

栈测试输出：

```text
page fault occured! trap id = 15
ustack_npage: 1 -> 2
get string for user: hello
page fault occured! trap id = 15
ustack_npage: 2 -> 5
get string for user: world
```

两次合法缺页分别扩展了 1 页和 3 页，均能返回原指令继续执行并输出字符串；截图见 `official-test-2-03.png`。

**测试 3：mmap 节点池**

初始空闲链输出 `node 0..255` 且 `index = 0..255`；双核分别申请和释放一半节点后，最终 256 个节点仍覆盖 `index 0..255` 每个一次，无重复、遗漏或成环。完整输出共 512 行节点记录，按 8 张连续编号截图保存于 `official-test-3-01.png`～`official-test-3-08.png`。

**测试 4：mmap 与 munmap**

按 README 请求顺序执行 7 次 `sys_mmap` 与 7 次 `sys_munmap`，以相对 `MMAP_BEGIN` 的页区间表示，每个阶段后的进程 mmap 链如下：

| 阶段 | 操作 | 完成后的已分配区间 |
|---|---|---|
| 1 | mmap [4,7) | [4,7) |
| 2 | mmap [10,12) | [4,7)、[10,12) |
| 3 | mmap [2,4) | [2,7)、[10,12) |
| 4 | mmap [12,13) | [2,7)、[10,13) |
| 5 | mmap [7,10) | [2,13) |
| 6 | mmap [0,2) | [0,13) |
| 7 | mmap 自动选址 10 页 | [0,23)，返回 `MMAP_BEGIN + 13*PGSIZE` |
| 8 | munmap [10,15) | [0,10)、[15,23) |
| 9 | munmap [0,10) | [15,23) |
| 10 | munmap [17,19) | [15,17)、[19,23) |
| 11 | munmap [15,17) | [19,23) |
| 12 | munmap [19,21) | [21,23) |
| 13 | munmap [22,23) | [21,22) |
| 14 | munmap [21,22) | 空链 `empty` |

各阶段页表输出中，映射页 flags 为 23（`V|R|W|U`），解除后对应叶子 PTE 消失；14 个阶段分别保存为 `official-test-4-01.png`～`official-test-4-14.png`。

## 4. 补充测试

### 4.1 测试 5：页表复制与销毁自拟测试

在临时副本的 `main.c` 中构造两套用户页表：

- `old` 页表映射代码页、用户栈页与 2 页 mmap 区域，每页写入不同标记数据；通过 `proc_pgtbl_init` 分配独立 trapframe；
- 调用 `uvm_copy_pgtbl(old, new, USER_BASE + PGSIZE, 1, &mm)` 复制；
- 断言：
  - 新旧页表相同虚拟地址的数据一致，但物理页地址不同；
  - 修改新页表的代码页数据后，旧页表内容不变；
  - 新旧页表的 `TRAPFRAME` 分别指向各自的 trapframe 物理页，`TRAMPOLINE` 映射共享；
- 调用 `uvm_destroy_pgtbl(new)` 后再验证旧页表代码、栈与 mmap 数据仍完整，最后销毁旧页表无异常。

实际输出：

```text
lifecycle test passed
```

截图见 `official-test-5.png`。

### 4.2 边界条件自主测试

测试程序依次检查：

- `brk` 低于 `heap_base` 时返回 `-1`，原堆顶不变；
- 失败后 `brk(heap_base)` 等值请求仍成功且用户代码可继续执行；
- 合法首次 `mmap` 返回指定地址；
- 与已有映射重叠的 `mmap` 返回 `-1`；
- 仅部分位于已映射区间的 `munmap` 返回 `-1`；
- 合法 `munmap` 返回 `0`；
- 解除后 `mmap(0, 10*PGSIZE)` 自动选址返回 `MMAP_BEGIN`。

实际输出：

```text
get string for user: brk_below_base: PASS
get string for user: brk_equal_after_reject: PASS
get string for user: mmap_first: PASS
get string for user: mmap_overlap: PASS
get string for user: munmap_unmapped_part: PASS
get string for user: munmap_valid: PASS
get string for user: mmap_auto: PASS
```

详细说明见 `docs/lab-5需提交文件/tests/self-test.md`，截图见 `tests/self-test.png`。

## 5. 实验总结

本次实验在 Lab4 的单用户进程基础上补齐了用户态系统调用与虚拟内存管理：

- **数据迁移**必须通过用户页表逐页翻译并检查权限，不能直接解引用用户虚拟地址；跨页复制要按页边界分段并处理页内偏移；字符串复制接口返回 `void`，终止符存储由调用方在自己的缓冲区容量内保证；
- **系统调用分发**以 trapframe 为媒介：`ecall` 只负责进入内核，`syscall()` 负责按 `a7` 查表分派，参数和返回值通过 `a0`～`a5` 字段传递；
- **堆与栈**采用不同的边界模型：堆按字节边界记录 `heap_top` 并受初始 `heap_base` 与 `MMAP_BEGIN` 限制，收缩只回收完整页面；用户栈在 13/15 号缺页时自动向下连续扩展，成功后保持 `sepc` 重试原指令；
- **mmap/munmap** 需要同时维护页表映射、物理页和有序链表节点三类资源；相邻区域合并可减少节点占用，解除时的拆分可能反而需要申请新节点，任何失败路径都不能留下不一致状态；
- **页表复制与销毁**要区分私有资源与共享资源：私有用户页、trapframe 和页表页需要独立复制/释放，共享 trampoline 不复制、销毁时只解除映射不释放物理页。

本次实验也验证了正常启动路径中 `mmap_init()` 必须在 `proc_make_first()` 前初始化一次，以及 `uvm_mmap` 返回类型必须与 `sys_mmap` 返回实际映射起始地址的契约保持一致。至此，内核已具备用户态系统调用、堆/栈管理和离散映射能力，为后续 Lab6 多进程与 fork 打下基础。
