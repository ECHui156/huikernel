# 自主测试：连续 5 次 `SYS_helloworld`

## 测试目的

验证 D1 与 D2 的两条行为：

- D1：每次 U-mode `ecall` 返回时，保存的用户 PC 只前进 4 字节一次，既不会重复执行同一条 `ecall`，也不会跳过下一次调用。
- D2：连续多次 U→S→U 往返时，`user_vector`/`user_return` 对用户现场的保存与恢复仍然正确。

## 测试改动

在临时构建副本中，将 `src/user/initcode.c` 的 `main` 临时改为连续调用 5 次 `SYS_helloworld`，随后保持 `while (1);` 循环：

```c
#include "sys.h"

int main()
{
    syscall(SYS_helloworld);
    syscall(SYS_helloworld);
    syscall(SYS_helloworld);
    syscall(SYS_helloworld);
    syscall(SYS_helloworld);
    while (1)
        ;
    return 0;
}
```

仓库中的 `src/user/initcode.c` 保持官方测试的两调用版本不变。

## 预期结果

终端输出恰好 5 行 `proczero: hello world`，随后保持用户循环，不应继续重复输出。

## 实际结果

- 命令：在临时副本执行 `make run`（`TIMER_TEST=0`，QEMU `-nographic`）。
- 实际输出：

```text
cpu 0 is booting!
proczero: hello world
proczero: hello world
proczero: hello world
proczero: hello world
proczero: hello world
```

- 结果：恰好 5 行，之后无重复输出，程序保持在用户循环中。
- 截图：`tests/self-test.png`。

## 结论

测试通过，验证了 D1“ecall 只前进一次”和 D2“连续往返保存/恢复用户现场”的行为。
