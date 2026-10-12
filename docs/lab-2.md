# LAB-2 实验报告：内存管理初步

## 1. 实验目标

1. 物理内存管理：把 `ALLOC_BEGIN ~ ALLOC_END` 切分为 4KB 物理页，按 `KERN_PAGES` 划分内核、用户两个 `alloc_region`，用空闲链表 + 自旋锁实现 `pmem_init / pmem_alloc / pmem_free`
2. 内核虚拟内存：遵循 SV39 规范实现三级页表的遍历与按需生长（`vm_getpte`）、映射（`vm_mappages`）、解映射（`vm_unmappages`）
3. 页表上线：`kvm_init` 为 UART/CLINT/PLIC 和 128MB 内存区建立直接映射，`kvm_inithart` 写入 `satp` 并刷新 TLB，让 OS 告别 `w_satp(0)` 的裸物理地址时代
4. 测试：运行两个阶段的测试用例，验证物理页申请/释放/计数/清零、映射/解映射/权限、内存耗尽时的 `panic`

## 2. 实现内容

| 文件 | 新增实现 |
| --- | --- |
| `src/kernel/mem/pmem.c` | `region_init / pmem_init / pmem_alloc / pmem_free`，维护内核、用户两个空闲页链表 |
| `src/kernel/mem/kvm.c` | `vm_getpte / vm_mappages / vm_unmappages / kvm_init`；`vm_print / kvm_inithart` 沿用骨架 |
| `src/kernel/mem/type.h` | 增加 `extern alloc_region_t kern_region, user_region;`，供 README 中的测试代码访问 |
| `src/kernel/main.c` | 双核初始化握手、两个 hart 开启 MMU、两阶段测试用例 |

### 2.1 物理内存管理

物理页是最基本的资源单位，空闲页用单链表组织在 `list_head` 之后：

- 空闲页的前 64bit 被复用为 `next` 指针，被分配出去后又恢复为普通空间，因此不需要额外的节点数组；
- `region_init` 从低地址向高地址逐页串链，`list_head.next` 指向最低地址页，所以首次分配的地址是递增的（与 `pictures/03.png` 一致）；释放采用头插，再次申请时呈现后进先出（与 `pictures/05.png` 的逆序重分配一致）。

`pmem_alloc`：加锁 → 摘除 `list_head.next` → `allocable--` → 解锁 → `memset` 清零 → 返回。清零放在锁外是安全的：页面已不在链表中，不会再被其他 CPU 取走。

`pmem_free`：先 `assert` 页对齐与区域归属，再加锁头插、`allocable++`。多核可以并行申请/释放，链表操作是「读-改-写」，必须用自旋锁保护。

物理页耗尽时，`pmem_alloc` 打印所属区域名并调用 `panic` 锁死，符合「失败则 panic」的约定。

### 2.2 页表操作

`vm_getpte` 是页表操作的核心，从顶级页表向下逐级下降：

1. 用 `VA_TO_VPN(va, level)` 取得当前级页表中的下标；
2. 若 PTE 有效，用 `assert(PTE_CHECK(*pte))` 保证它是中间页表而不是叶子，再用 `PTE_TO_PA` 得到下一级页表的物理地址；
3. 若 PTE 无效且 `alloc=true`，用 `pmem_alloc(true)` 申请一个物理页作为新页表，清零后写入 `PA_TO_PTE(pa) | PTE_V`；
4. 循环结束返回低级页表中对应的 PTE 指针；`alloc=false` 且中间页表缺失时返回 `NULL`。

`vm_mappages` 先做参数检查（`va`/`pa` 页对齐、`len > 0`、`va + len <= VA_MAX`），再按 4KB 为单位逐页填写 PTE：

```c
*pte = PA_TO_PTE(pa + offset) | perm | PTE_V;
```

`perm` 只包含调用者指定的 R/W/X 权限，`PTE_V` 由函数负责添加。不足一页的 `len`（用例中的 `PGSIZE / 2`、`PGSIZE - 1`）会映射覆盖到的整页。

`vm_unmappages` 与映射相反：查询 PTE 后 `assert` 映射存在且是叶子，`freeit=true` 时用 `pmem_free(PTE_TO_PA(*pte), false)` 把物理页归还用户区，最后将 PTE 清零。中间页表本身不回收（README 说明页表释放函数尚未实现）。

### 2.3 内核页表与 MMU

`kvm_init` 申请一个物理页作为 `kernel_pgtbl` 的顶级页表，然后建立全部为「虚拟地址 = 物理地址」的直接映射：

| 区域 | 起始地址 | 大小 | 权限 |
| --- | --- | --- | --- |
| UART | `0x10000000` | 4KB | R-W |
| CLINT | `0x02000000` | 64KB | R-W |
| PLIC | `0x0c000000` | 4MB | R-W |
| 内核代码区 | `0x80000000 ~ KERNEL_DATA` | 由链接脚本确定 | R-X |
| 内核数据区 | `KERNEL_DATA ~ ALLOC_BEGIN` | 由链接脚本确定 | R-W |
| 可分配内存区 | `ALLOC_BEGIN ~ ALLOC_END` | 128MB 减去内核占用 | R-W |

硬件寄存器区域是 QEMU 保留的「假地址」，只能读写；内核代码区不给写权限，数据区和可用内存区可读写。全部采用直接映射后，页表上线前后代码和数据的地址不变，切换过程不需要重定位。

`kvm_inithart` 把页表基址写入 `satp` 开启 MMU，并用 `sfence_vma` 刷新 TLB：

```c
w_satp(MAKE_SATP(kernel_pgtbl));
sfence_vma();
```

### 2.4 启动流程与测试组织

- cpu-0 依次执行 `print_init / pmem_init / kvm_init` 并开启 MMU，然后打印、置 `started = 1`；
- cpu-1 自旋等待 `started`（配合 `__sync_synchronize()`），确保内核页表就绪后才调用 `kvm_inithart`，让两个 hart 都开启页表；
- 测试分三部分：
  1. **cpu-0 串行测试**：先运行 README 用例 `test_case_2 → 第二阶段 test-1 → test_mapping_and_unmapping`（保证输出与图片一致），再运行补充用例 `test_vm_getpte → test_vm_boundaries → test_pmem_regions → test_pmem_order`。因为 `test_case_2` 的 `Expected allocable = 总页数 - TEST_CNT` 断言假设用户区没有被其他测试占用，所以它必须排在最前；
  2. **双核并发压力测试**（`test_pmem_concurrent`）：cpu-1 一直等到串行测试结束，然后与 cpu-0 一起申请/验证/释放用户区各 1024 页和内核区各 400 页，结束时断言两个区域的计数完全复原，专门检验锁；
  3. **负向测试**：验证各 panic 路径，通过宏 `NEGATIVE_TEST` 选择用例编号，默认 0 不运行。

## 3. 运行结果

`make build` 无警告通过。QEMU（`-m 128M -smp 2`）上实际输出节选如下：

**物理页管理（对应 `pictures/05.png`）**

```
=== test_case_2: Phase 1 - Allocate User Pages ===
Allocated user page[0] @ 80412000
Allocated user page[1] @ 80413000
...
Allocated user page[9] @ 8041b000
=== test_case_2: Phase 2 - Pre-free Check ===
Expected allocable: 31716, Actual: 31716
=== test_case_2: Phase 3 - Free Pages ===
...
=== test_case_2: Phase 4 - Post-free Check ===
Expected allocable: 31726, Actual: 31726
Free list head @ 8041b000
=== test_case_2: Phase 5 - Reallocate & Verify Zero ===
Reallocated page[0] @ 8041b000
Zero verification passed
Reallocated page[1] @ 8041a000
Zero verification passed
...
test_case_2 passed!
```

申请地址从低到高、释放后头插使重分配顺序逆序，且每个重分配的页面都通过清零验证，与图片完全一致。

**页表映射与解映射（对应 `pictures/04.png`）**

```
test-1

level-2 pgtbl: pa = 80059000
.. level-1 pgtbl 0: pa = 8005a000
.. .. level-0 pgtbl 0: pa = 8005b000
.. .. .. physical page 0: pa = 8041c000 flags = 3
.. .. .. physical page 10: pa = 8041d000 flags = 7
.. .. level-0 pgtbl 1: pa = 8005c000
.. .. .. physical page 0: pa = 8041e000 flags = 11
.. level-1 pgtbl 1: pa = 8005d000
.. .. level-0 pgtbl 0: pa = 8005e000
.. .. .. physical page 0: pa = 8041e000 flags = 11
.. level-1 pgtbl 255: pa = 8005f000
.. .. level-0 pgtbl 511: pa = 80060000
.. .. .. physical page 511: pa = 80420000 flags = 5

test-2

...
.. .. .. physical page 0: pa = 8041c000 flags = 5
.. .. level-0 pgtbl 1: pa = 8005c000
...
test_mapping_and_unmapping passed!
all tests passed!
```

- `flags = 3/7/11/5` 分别是 `V|R`、`V|R|W`、`V|R|X`、`V|W`，即映射的权限被完整写入；`VA_MAX - PGSIZE` 的映射落在了 `VPN[2]=255 / VPN[1]=511 / VPN[0]=511` 的地址空间最高页，边界路径正确；
- 解映射后 `PGSIZE*10` 和 `PGSIZE*512` 处的物理页消失、`va = 0` 的权限被覆盖为 `V|W`（即 test-2 中重映射），中间页表保留，与图片一致；
- 实际地址与图片略有不同（内核体积、分配历史不同），但结构、页表层级、标志位完全一致。`%p` 按 lab-1 中「32 位无符号十六进制」的定义输出，因此没有 `0x00000000` 前缀。

连续 5 次运行均为 `all tests passed!`，无 panic、无断言失败；cpu-1 的启动信息可能插入到 cpu-0 的输出之间，但每行都完整，说明 `printf` 的锁在开启 MMU 后依旧有效。

在 README 用例之外还补充了测试（见第 4 节），完整运行的结尾为：

```
test_case_2 passed!
test_mapping_and_unmapping passed!
test_vm_getpte passed!
test_vm_boundaries passed!
test_pmem_regions passed!
test_pmem_order passed!
test_pmem_concurrent passed!
all tests passed!
```

## 4. 补充测试

> README 的用例只是起点，以下为额外验证：正向测试在默认流程中运行，负向测试通过 `NEGATIVE_TEST` 选择，一次启动只验证一个 panic 路径。

### 4.1 正向测试

| 用例 | 覆盖点 |
| --- | --- |
| `test_pmem_concurrent` | 双核各申请 1024 个用户页 + 400 个内核页，写入带 CPU 编号的整页标记，等对方完成后互验内容（重复分配会立刻暴露），再全部释放并断言两个区域的计数完全复原 |
| `test_pmem_regions` | `ALLOC_BEGIN / ALLOC_END` 布局、内核/用户区域相邻且不重叠、分配页归属正确、整页读写完整性、释放后重分配得到同一页且清零 |
| `test_pmem_order` | 空闲链表「后释放先分配」的后进先出顺序 |
| `test_vm_getpte` | 中间页表缺失时返回 `NULL`、`alloc` 不影响已存在 PTE 的指针、同一 2MB 内复用低级页表、跨 2MB 恰好新增一个页表页 |
| `test_vm_boundaries` | `len = 3 * PGSIZE + 123` 的非整页多页映射（4 页）、部分解映射、覆盖映射（换物理页与权限）、长度不足一页时不越界映射 |

其中 `test_vm_boundaries` 需要 4 个连续物理页：前面的测试会产生少量碎片，所以从链表头开始申请并扫描连续片段；空闲链表的主体仍是连续升序，很快就能找到。

### 4.2 多核并发申请与释放

物理页链表是本实验唯一的共享可变状态，`pmem_alloc / pmem_free` 全程持锁。默认流程中的 `test_pmem_concurrent` 让两核各申请 1024 个用户页 + 400 个内核页，互验整页标记后全部释放，并在结束时断言两个区域的 `allocable` 完全复原。这里有一个细节：取基准值前需要先用屏障对齐两核，否则另一核可能抢在基准值读取之前就开始分配，造成「假泄漏」。

另外用 README 第一阶段 test-1 的原始代码单独启动验证（两核各申请 512 个内核页、赋值后等对方完成再全部释放），实际输出：

```
cpu 0 is booting!
cpu 1 is booting!
mem = 80007000, data = 16843009
mem = 80008000, data = 16843009
...
cpu 1 alloc over
cpu 0 alloc over
cpu 0 free over
cpu 1 free over
```

共输出 1024 条申请记录，去重后仍是 1024 个不同地址：没有重复分配、没有 panic，`data = 16843009`（即 `0x01010101`）与 `memset(mem[i], 1, PGSIZE)` 一致，两核能安全地并发申请和释放全部内核页。随后又把正式的测试流程连续运行 5 次，均以 `all tests passed!` 结束，说明锁与链表操作在多核下是可靠的。

### 4.3 负向测试（panic 路径）

按照「防御性编程」的要求，在各入口都放了检查，让错误在函数边界暴露。`negative_test` 覆盖全部检查点，把 `NEGATIVE_TEST` 置为编号后重新编译运行，15 个用例全部实际触发预期 panic：

| 编号 | 用例 | 实际 panic 信息 |
| --- | --- | --- |
| 1 | pmem_free 页未对齐 | `pmem_free: page not page-aligned` |
| 2 | pmem_free 页不属于目标区域 | `pmem_free: page out of region` |
| 3 | vm_mappages va 未对齐 | `vm_mappages: va not page-aligned` |
| 4 | vm_mappages pa 未对齐 | `vm_mappages: pa not page-aligned` |
| 5 | vm_mappages len 为 0 | `vm_mappages: len must be positive` |
| 6 | vm_mappages 范围超过 VA_MAX | `vm_mappages: mapping out of va range` |
| 7 | vm_mappages pgtbl 为空 | `vm_mappages: pgtbl is NULL` |
| 8 | vm_unmappages 解除未映射的页 | `vm_unmappages: pte not found` |
| 9 | vm_unmappages va 未对齐 | `vm_unmappages: va not page-aligned` |
| 10 | vm_unmappages 范围超过 VA_MAX | `vm_unmappages: mapping out of va range` |
| 11 | vm_getpte va 超过 VA_MAX | `vm_getpte: va out of range` |
| 12 | vm_getpte 中间 PTE 是叶子 | `vm_getpte: non-leaf pte must be a page table` |
| 13 | pmem_alloc 耗尽内核区 | `pmem_alloc: kern_region has no free page` + `panic!` |
| 14 | pmem_alloc 耗尽用户区 | `pmem_alloc: user_region has no free page` + `panic!` |
| 15 | vm_unmappages 页表存在但页未映射 | `vm_unmappages: page not mapped` |

编号 13/14 是内存耗尽用例，会打印区域名后 panic 锁死；其余用例若没有触发 panic，主函数会主动 `panic("negative_test: expected panic was not triggered")`，因此「不 panic」也会被判定为失败。

## 5. 实验总结

本次实验把内核对资源的认识从「串口」扩展到「内存」：物理内存被切成 4KB 页，用空闲链表 + 自旋锁管理，分配与释放分别对应链表的摘除与头插；页表把物理页组织成三级树，`vm_mappages / vm_unmappages` 负责拆装这棵树，MMU 则让所有后续访存都经过这棵树自动翻译。开启内核页表后，内核第一次拥有了「虚拟地址」的编程模型，为之后隔离用户进程打下基础。

实现过程中体会最深的两点：其一，物理页在「空闲」和「使用」两种身份下同一块内存有不同的解释方式（链表节点 / 普通空间），这是零开销链表的关键；其二，测试用例中的计数断言（`allocable`）和清零断言非常严格，配合 `panic / assert` 能快速定位问题，README 也强调「对你的代码负责」。

目前遗留的部分：中间页表页与已分配的页表尚未实现回收，`vm_unmappages` 默认只归还叶子物理页；`kvm_init` 中 CLINT、PLIC 的映射已经就位，等待下一次实验——中断和异常——把它们真正用起来。
