# 自主测试：堆边界与 mmap/munmap 合法性边界

## 测试目的

覆盖 D2、D3 的多个边界条件，验证系统调用层对非法参数返回 `-1` 且不破坏已有状态，同时验证合法操作与自动选址正常工作：

1. `brk` 收缩到 `heap_base - 1` 必须失败返回 `-1`，原堆顶不变；
2. 失败后请求 `brk(heap_base)`（等值）仍成功，原代码/数据可正常访问；
3. 合法首次 `mmap` 返回指定地址；
4. 与已有映射重叠的 `mmap` 返回 `-1`；
5. 仅部分位于已映射区间的 `munmap` 返回 `-1`；
6. 合法 `munmap` 返回 `0`；
7. 解除映射后 `mmap(0, 10*PGSIZE)` 自动选址返回首个可用起点 `MMAP_BEGIN`。

## 测试改动

在临时构建副本中，将 `src/user/initcode.c` 临时替换为以下测试程序（保证 `main` 为用户镜像入口）：

```c
#include "sys.h"
#define PGSIZE 4096
#define VA_MAX (1ul << 38)
#define MMAP_END (VA_MAX - (16 * 256 + 2) * PGSIZE)
#define MMAP_BEGIN (MMAP_END - 64 * 256 * PGSIZE)

int main()
{
    long r;
    long h = syscall(SYS_brk, 0);
    r = syscall(SYS_brk, h - 1);
    syscall(SYS_copyinstr, r == -1 ? "brk_below_base: PASS" : "brk_below_base: FAIL");
    r = syscall(SYS_brk, h);
    syscall(SYS_copyinstr, r == h ? "brk_equal_after_reject: PASS" : "brk_equal_after_reject: FAIL");
    r = syscall(SYS_mmap, MMAP_BEGIN, 2 * PGSIZE);
    syscall(SYS_copyinstr, r == (long)MMAP_BEGIN ? "mmap_first: PASS" : "mmap_first: FAIL");
    r = syscall(SYS_mmap, MMAP_BEGIN + PGSIZE, 2 * PGSIZE);
    syscall(SYS_copyinstr, r == -1 ? "mmap_overlap: PASS" : "mmap_overlap: FAIL");
    r = syscall(SYS_munmap, MMAP_BEGIN + PGSIZE, 2 * PGSIZE);
    syscall(SYS_copyinstr, r == -1 ? "munmap_unmapped_part: PASS" : "munmap_unmapped_part: FAIL");
    r = syscall(SYS_munmap, MMAP_BEGIN, 2 * PGSIZE);
    syscall(SYS_copyinstr, r == 0 ? "munmap_valid: PASS" : "munmap_valid: FAIL");
    r = syscall(SYS_mmap, 0, 10 * PGSIZE);
    syscall(SYS_copyinstr, r == (long)MMAP_BEGIN ? "mmap_auto: PASS" : "mmap_auto: FAIL");
    while (1);
    return 0;
}
```

## 预期结果

- 7 条检查均输出 `PASS`；
- 失败的 `brk`/`mmap`/`munmap` 不改变原有堆顶、映射链与页表；
- 自动选址返回 `MMAP_BEGIN`；
- 所有字符串可通过 `SYS_copyinstr` 正常回显，用户程序继续运行。

## 实际结果

在临时副本执行 `make build` 与 `timeout 5s make -s run`，实际输出包含：

```text
get string for user: brk_below_base: PASS
get string for user: brk_equal_after_reject: PASS
get string for user: mmap_first: PASS
get string for user: mmap_overlap: PASS
get string for user: munmap_unmapped_part: PASS
get string for user: munmap_valid: PASS
get string for user: mmap_auto: PASS
```

- 结果：7 项边界检查全部 `PASS`，无 panic。
- 截图：`tests/self-test.png`。

## 结论

测试通过，验证了 D2 的初始堆边界拒绝规则、D3 的 mmap 重叠/未覆盖 munmap 拒绝规则以及自动选址返回实际起始地址的行为。
