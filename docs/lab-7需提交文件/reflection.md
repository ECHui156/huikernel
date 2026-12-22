# Lab7 反思：内核拷贝路径对用户栈按需扩展的假设遗漏

## 1. 问题背景

Lab5 已在用户页表初始化时只映射一页用户栈 `[TRAPFRAME - PGSIZE, TRAPFRAME)`，并通过用户态缺页异常处理实现按需扩栈：用户在 U-mode 访问合法但尚未映射的更低栈页时，`trap_user_handler` 调用 `uvm_ustack_grow()`，分配并映射缺失页面后更新 `p->ustack_npage`。

Lab7 的官方测试 3 在 `main` 中声明了两个 4096 字节的局部数组：

```c
char data[PGSIZE], tmp[PGSIZE];
```

程序先向 `data` 写入 `ABCDEFGH`，通过 `syscall(SYS_write_block, buffer[0], data)` 写入 block 5000，再通过 `syscall(SYS_read_block, buffer[0], tmp)` 从 buffer 复制 4096 字节回 `tmp` 并打印比较结果。这些系统调用最后都会进入内核的 `uvm_copyin` 或 `uvm_copyout`。

## 2. 失败现象与复现条件

在部分 GCC 版本的栈布局下（已有记录中为 GCC 14 的栈布局诊断），官方测试 3 可能在 `SYS_read_block` 或 `SYS_write_block` 的内核拷贝路径触发：

```text
panic! uvm_copyout: user page not mapped
```

当前开发环境实际安装的是 `riscv64-linux-gnu-gcc 11.4.0`（记录中的 GCC 14 环境未安装，不能声称在当前机器直接运行过 GCC 14）。为了独立验证根因，在未修复的基线 `8d65597` 临时副本中构造了一个用户态回归测试：通过 `SYS_read_block` 向 `TRAPFRAME - 2*PGSIZE` 对应的合法但尚未映射的用户栈页复制 4096 字节。该测试在当前 GCC 11.4 基线上同样实际触发：

```text
panic! uvm_copyout: user page not mapped
```

这证明问题并不依赖某一个特定编译器的“错误”，而是内核拷贝路径对合法未映射栈页的假设存在缺口。不同编译器只是改变了局部数组和栈帧的布局，使某些数组页的首次访问经过内核拷贝而不是用户态普通访问。

## 3. 原因分析

### 3.1 用户态缺页路径与内核拷贝路径不同

用户态访问未映射页时，硬件产生 load/store page fault（原因码 13 或 15），`trap_user_handler` 识别后调用 `uvm_ustack_grow` 完成扩栈，再返回用户态重试指令。可是 `sys_read_block` 作为系统调用在内核态执行，内核通过 `uvm_copyin`/`uvm_copyout` 用软件方式遍历页表并访问物理页：

```c
pte_t *pte = vm_getpte(pgtbl, page_va, false);
assert(pte != NULL && (*pte & PTE_V), "uvm_copyout: user page not mapped");
```

内核代码访问的是内核虚拟地址中的物理页，不会因为用户页表缺少目标页而触发现有用户态缺页处理路径。因此，只要目标栈页尚未被用户态访问过，内核拷贝就会直接触发断言。

### 3.2 用户栈的初始映射与 fork 继承

`proc_make_first` 创建 `proczero` 时只映射 `TRAPFRAME - PGSIZE` 一页用户栈，并设置 `proczero->ustack_npage = 1`。`proc_fork` 并不会把子进程栈重置为一页，而是通过 `uvm_copy_pgtbl(parent->pgtbl, child->pgtbl, parent->heap_top, parent->ustack_npage, parent->mmap)` 复制父进程当前已有的用户栈映射，并执行 `child->ustack_npage = parent->ustack_npage`，因此子进程继承父进程的当前栈页数，可能多于一项。局部数组 8192 字节加上函数栈帧可能跨越多个页面，访问顺序由编译器生成的栈帧和指令次序决定。某些布局下，第一次访问某个较低栈页恰好发生在 `SYS_write_block`/`SYS_read_block` 的内核拷贝中，导致上述 panic。

### 3.3 为什么不能通过修改测试或编译器规避

- 增加固定的初始栈页数或修改测试数组布局只是让测试在当前编译器下碰巧不触发问题，没有修复内核 `uvm_copyin`/`uvm_copyout` 对合法未映射栈页的处理；
- 更换编译器或调整优化等级会掩盖真实接口缺口，且不能保证其他用户程序或后续实验不遇到相同场景；
- 删除页表断言会掩盖非法内存访问：页表断言用于在运行时拒绝未映射或权限错误的页，删除后错误访问可能被静默放过；
- 关闭 `-Werror` 只降低编译阶段的警告检查严格程度，无法改变运行时页表映射行为，也不能解决该 panic。

因此应当在内核拷贝路径本身复用已有的合法扩栈机制。

## 4. 问题分类与判断依据

该问题主要属于 **AI 生成实现中的边界假设遗漏（代码质量问题）**，同时带有接口约定说明不够充分的因素：

- 从实现角度，AI 实现了用户态缺页分支的 `uvm_ustack_grow`，但把“用户栈按需扩展”局限在 `trap_user_handler` 路径；在实现 `uvm_copyin`/`uvm_copyout` 时直接假设所有传入的用户页已经映射，遗漏了内核拷贝也可访问合法未映射栈页这一接口场景。
- 从 Spec 角度，Lab5 的 D3 已明确用户栈按需扩展和 `ustack_npage` 维护规则，但没有明确说明内核态 `uvm_copyin`/`uvm_copyout` 是否应在遇到合法未映射栈页时复用扩栈；这属于接口边界补充，不需要修改前置 Spec 答案来迁就错误代码。
- 从复现证据看，原始问题与 GCC 栈布局有关，但不是 GCC 编译器 bug；同一基线上合法未映射栈页的内核拷贝测试即可稳定复现，说明是内核实现与内存拷贝接口假设的问题。

## 5. 修复方案

修复提交为 `de42acf`，核心是在 `src/kernel/mem/uvm.c` 中增加静态辅助函数 `uvm_copy_pte`：

```c
static pte_t *uvm_copy_pte(pgtbl_t pgtbl, uint64 page_va)
{
    pte_t *pte = vm_getpte(pgtbl, page_va, false);
    if (pte != NULL && (*pte & PTE_V))
        return pte;

    proc_t *p = myproc();
    if (p == NULL || p->pgtbl != pgtbl || p->state != RUNNING)
        return pte;

    uint64 new_npage = uvm_ustack_grow(pgtbl, p->ustack_npage, page_va);
    if (new_npage == (uint64)-1)
        return pte;

    p->ustack_npage = new_npage;
    return vm_getpte(pgtbl, page_va, false);
}
```

`uvm_copyin` 与 `uvm_copyout` 都改为调用 `uvm_copy_pte`，并保留原有断言：检查 `pte != NULL && (*pte & PTE_V)`（页表项有效）、`!PTE_CHECK(*pte)`（必须为叶子页表项）、`*pte & PTE_U`（用户访问权限），以及 `uvm_copyin` 的 `*pte & PTE_R`（可读权限）与 `uvm_copyout` 的 `*pte & PTE_W`（可写权限）。修复同时加固 `uvm_ustack_grow`：

- 检查 `pgtbl` 非空、旧页数不超过 `(TRAPFRAME - MMAP_END) / PGSIZE`；
- 检查 `page_va` 位于 `MMAP_END` 以上且在旧栈底以下，且 `fault_addr` 确实低于旧栈底；
- 检查新页数增大且不超过最大栈页数；
- 仅当缺失区间全部未映射时分配并映射 `PTE_R | PTE_W | PTE_U` 页面；
- 不把已映射页的权限错误或其他进程页表当作扩栈请求。

这样，内核在合法未映射栈页上进行 `uvm_copyin`/`uvm_copyout` 时复用既有的用户栈按需扩展机制，与 `trap_user_handler` 共享 `ustack_npage` 边界；不改变用户程序、测试数组布局、编译参数或断言。

## 6. 回归测试

1. **基线复现**：在未修改源码的临时副本中，使用 `SYS_read_block` 向合法未映射栈页复制 4096 字节，复现 `panic! uvm_copyout: user page not mapped`。
2. **修复后官方回归**：GCC 11.4 独立临时副本 clean build 通过；官方测试 1 输出完整布局与 `hello, world!`；官方测试 3 输出 `state-1`～`state-6` 和 `write data: ABCDEFGH`/`read data: ABCDEFGH`（过程中保留合法栈增长打印 `ustack_npage: 1 -> 2/3`）；官方测试 2 输出正常。
3. **栈拷贝专项测试**：临时用户测试在 `SYS_read_block`/`SYS_write_block` 中访问合法未映射栈页，随后 `fork` 子进程并检查扩展页内容，输出 `stack_copy_regression: PASS`，证明 `ustack_npage` 与页表映射一致且复制路径可扩展多页。
4. **前序实验回归**：Lab5 用户栈多页扩展测试输出 `ustack_npage: 1 -> 4`；Lab6 测试 3 输出 `child proc: hello!`、`MMAP_REGION`、`HEAP_REGION`、`STACK_REGION`、`parent proc: hello!`、`num = 2`、`good boy!`，未破坏原有内存管理。

## 7. 经验与反思

1. **“用户态缺页处理”与“内核代用户访问用户内存”是两条路径。** 只实现缺页处理并不意味着所有用户地址访问都自动扩栈；内核拷贝通过页表直接访问物理页，必须显式处理合法未映射边界。
2. **跨编译器验证不能依赖栈布局巧合。** GCC 版本、优化选项和局部数组布局都会改变首次访问的路径；应使用合法未映射栈页、跨页拷贝和 `fork` 后页表一致性等边界测试，而不是修改测试或更换编译器来规避现象。
3. **扩栈逻辑应集中复用并严格校验范围。** `uvm_copy_pte` 复用同一 `uvm_ustack_grow`，同时只允许当前运行进程的当前页表在合法栈区间扩栈，拒绝权限错误页或非法地址，避免把其他错误误处理成扩栈。
4. **AI 生成代码需要通过接口审查补全隐含假设。** 本次问题不是靠官方测试输出就能在任一环境发现，必须结合调用链、页表断言和真实失败复现核对；保留断言、`-Werror` 和已有测试，并用最小修复与回归验证才有助于发现同类边界遗漏。
