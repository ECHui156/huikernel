# Lab8 AI 协作摘要（prompts.md）

- 使用工具：Claude Code（实际模型：DeepSeek-V4.1-Flash）。
- 其他 AI 辅助：本次 Lab8 还使用了 ChatGPT 的对话端进行辅助；本文件仅对可核实的 Claude Code/DeepSeek 台账交互作摘要，不对 ChatGPT 的具体模型或未归档的逐条交互作额外推断。
- 完整使用台账：`docs/ai-usage.md`。
- 说明：以下内容是对实际协作任务的摘要，不是逐字对话；实际用户提示、可见答复摘录和验证记录保存在台账对应编号中。不把教师提供的框架、类型定义和官方测试计为 AI 或本组原创实现。

## 1. 前置 Spec D1–D3 的制定、审查与提交（2026-12-22）

- **协作目标**：核对 Lab8 `前置Spec.md` 中 D1、D2、D3 六处学生填写区域内容是否与教师 README、类型定义及函数骨架一致，并在提交前确认 Spec 的边界与验证方法没有明显事实错误。
- **对应 Spec 决策**：D1 逻辑块直接/一级/二级间接映射与资源回收；D2 inode 生命周期、`ref`/`nlink`、`valid_info` 与锁协议；D3 dentry 与绝对路径查找。
- **提供的上下文**：`前置Spec.md`、`README.md`、`src/kernel/fs/type.h`、`inode.c`、`dentry.c`、`mkfs.c`、`bitmap.c`、`method.h`。
- **提示摘要（非逐字对话）**：用户要求检查其已填写的 Lab8 前置 Spec D1–D3 六处学生填写区域是否准确；AI 对照实际源码逐项核验并给出可选文字补强建议，不修改用户填写内容。
- **AI 实际修改**：未修改 `前置Spec.md` 或源码；AI 在答复中确认 D1 逻辑块范围 0–9、10–2057、2058 起及 0/1/2 个索引块与 `type.h` 宏一致，D2 的 `valid_info` 延迟加载、`ref`/`nlink` 删除条件和锁职责准确，D3 的逐层目录查找、`INVALID_INODE_NUM` 判断与父目录返回语义准确，并建议补充读取 EOF、`inode_create` 初始有效状态及父目录类型检查等精度说明。相关审查过程记录为 `AI-20261222-12`。
- **本组审查与验证依据**：用户保留自行填写的六处内容，并将 `前置Spec.md` 与生成的 `.gdbinit` 删除一起提交为 `a21c009`；`cmp`/差异检查确认仅修改 D1–D3 六处学生填写区域。AI 审查为静态核对，没有伪造测试或修改教师模板。
- **关联提交**：`a21c009`（填写前置 Spec；相关审查记录 `AI-20261222-12`）。

## 2. inode 生命周期、多级索引与文件数据读写实现（2026-12-22）

- **协作目标**：在已合入的 Teacher Lab8 骨架上完成 Lab8 阶段 1、2：实现 inode 缓存和生命周期管理、三级索引块映射及文件数据读写，保留 Lab7 已有 buffer/bitmap 接口。
- **对应 Spec 决策**：D1 逻辑块映射、按需扩展与删除回收；D2 `inode_get/create/dup/lock/unlock/put/delete` 的引用、锁和延迟加载协议。
- **提供的上下文**：`README.md`、`前置Spec.md`、`fs/type.h`、`inode.c` 骨架、`buf.c`/`bitmap.c` 和 `uvm_copyin`/`uvm_copyout` 接口，以及此前合并后的本地 Lab1–7 代码。
- **提示摘要（非逐字对话）**：
  - 阶段 1：实现 `inode_init/rw/get/create/dup/lock/unlock/put/delete` 和 `__free_data_blocks`，使用静态 `inode_cache`、`lk_inode_cache`、`valid_info` 延迟加载，保留真正并发引用与删除语义，避免持自旋锁阻塞。
  - 阶段 2：实现 `locate_or_add_block`、`inode_read_data`、`inode_write_data`，按直接 0–9、一级 10–2057、二级 2058 起划分逻辑块，分块读写并检查 EOF、禁止空洞、最大长度和整数溢出，用户/内核缓冲区分别复用复制接口。
- **AI 实际修改**：
  - `src/kernel/fs/inode.c`：实现 `inode_init`、`inode_cache_index`、`inode_rw`、`inode_get/create/dup/lock/unlock/put/delete`；引入 `inode_busy[]` 标记创建/删除过渡槽位，持 `slk` 进行延迟加载、写回与删除；实现 `__free_data_blocks` 的自底向上递归释放数据块和索引块；
  - `src/kernel/fs/inode.c`：实现 `locate_existing_block`、`locate_or_add_block`、`inode_alloc_zero_block`、`inode_free_new_block`、`inode_set_index_entry`、`inode_read_data`、`inode_write_data`，并处理索引块分配失败回滚、新数据块清零、`size` 写回与用户/内核复制方向；
  - `src/kernel/fs/fs.c`：在 `sb_print()` 之后调用 `inode_init()`。
- **本组审查与验证依据**：对照 `type.h` 宏逐项检查 1024 项索引块、直接/一级/二级定位公式、每次最多扩展一块和 `INODE_MAX_SIZE - offset` 溢出检查；检查 `lk_inode_cache` 与 `slk` 不互相阻塞持锁。`inode.c` 在实现全部阶段后以项目 `-Wall -Werror` 参数编译通过；后续 `AI-20261222-17` 在独立临时副本中运行 README 官方测试 1、2，输出与 `picture/test-1.png`、`picture/test-2.png` 对应，大文件测试等待完整结束。阶段 1/2 的完整修改记录见 `AI-20261222-13`、`AI-20261222-14`。
- **关联提交**：`8eb8a27`（阶段 1、2 实现；后续官方测试日志见 `0e35948`）。

## 3. 目录项管理与绝对路径解析实现（2026-12-22）

- **协作目标**：在 inode 生命周期与块映射基础上完成 Lab8 阶段 3、4：实现单 block 目录的 `dentry_search/create/delete` 以及绝对路径/父目录解析，不提前实现 Lab9 文件接口或相对路径。
- **对应 Spec 决策**：D3 `dentry_search` 返回 inode 号、`dentry_create/delete` 的空槽/重名/`size` 规则、`path_to_inode` 和 `path_to_parent_inode` 的引用与锁协议。
- **提供的上下文**：`前置Spec.md` D3、`README.md` 官方测试 3/4、`fs/type.h`（`dentry_t`/`DENTRY_PER_BLOCK`/`MAXLEN_FILENAME`）、`dentry.c` 骨架、`mkfs.c` 的根目录布局（`.`、`..`、`ABCD.txt`、`abcd.txt`）以及已实现的 inode 接口。
- **提示摘要（非逐字对话）**：
  - 阶段 3：实现 `dentry_search/create/delete`，使用目录 `index[0]` 单 block，按 `name[0] == 0` 判空槽（不能用 `inode_num == 0` 判空），优先复用空槽，删除时收缩末尾空槽、保留中间空槽，目录块和 inode 元数据按需写回。
  - 阶段 4：实现 `__path_to_inode`，复用教师 `get_element` 和路径包装函数，从 `inode_get(ROOT_INODE)` 开始逐层锁定目录、确认目录类型、调用 `dentry_search`，先取得下一引用再释放当前节点；父目录模式在最后分量处返回当前目录和末级名称；处理根路径、连续 `/`、缺失目录及非目录中间节点。
- **AI 实际修改**：
  - `src/kernel/fs/dentry.c`：实现 `dentry_search`（完整名称 `strncmp` 大小写敏感匹配、`name[0]` 空槽判断、buffer 释放）、`dentry_create`（空目录数据块分配/清零、名称合法性与重名检查、空槽复用与 `size` 维护）、`dentry_delete`（清空完整槽位、末尾收缩与中间空槽保留）；
  - `src/kernel/fs/dentry.c`：实现 `__path_to_inode` 的逐层遍历、目录类型检查、`INVALID_INODE_NUM` 判断、引用转移和失败清理；保留 `get_element`、`dentry_print`、`path_to_inode`、`path_to_parent_inode` 既有语义。
- **本组审查与验证依据**：核对根 inode 编号 0 的 `.`/`..` 项不会被当作空槽；检查 `dentry_search` 返回 inode 编号而非偏移；检查 `path_to_inode`/`path_to_parent_inode` 成功返回持引用未加锁对象，失败解锁并 `inode_put`。`dentry.c` 编译检查通过；后续 `AI-20261222-17` 在独立临时副本运行官方测试 3、4，输出分别匹配 `picture/test-3.png`、`picture/test-4.png`。阶段 3/4 记录见 `AI-20261222-15`、`AI-20261222-16`。
- **关联提交**：`2d1735c`（阶段 3、4 实现）。

## 4. inode 并发竞争、超长路径截断与非法编号边界修复（2026-12-23）

- **协作目标**：在官方测试已通过的基础上，检查并修复三类实现质量问题：inode 并发删除/创建时的编号复用竞争、`get_element` 截断导致的超长路径分量误匹配、目录项 inode 编号越界。
- **对应 Spec 决策**：D2 引用计数、缓存槽复用和删除条件；D3 路径分量完整匹配与失败释放。
- **提供的上下文**：`src/kernel/fs/inode.c` 的 `inode_create/inode_put/inode_delete/inode_busy[]`，`src/kernel/fs/dentry.c` 的 `dentry_create/__path_to_inode/get_element`，以及 `0e35948` 与工作区代码。
- **提示摘要（非逐字对话）**：
  - 并发修复：删除进程在 `inode_delete` 释放 inode bitmap 后、`inode_put` 尚未清除 busy 时，创建进程可能分配到相同编号并误触发 `duplicate inode in cache`。要求区分正在删除与真正活跃重复缓存；对同编号 `busy && ref==0` 的槽位参考 `inode_get` 释放 `lk_inode_cache` 后等待 `slk` 再重扫；等待期间保留已申请编号，不重复调用 `bitmap_alloc_inode`；保留真正异常重复检查并检查唤醒/死锁时序。
  - 路径截断修复：在 `__path_to_inode` 调用 `get_element` 前检查原始分量长度，长度 `>= MAXLEN_FILENAME` 时释放当前引用并返回 `NULL`，普通查找与父目录查找（含末级分量）均生效，保留 `get_element` 与其他语义。
  - 编号检查修复：`dentry_create` 在分配/修改前拒绝 `inode_num >= sb.total_inodes`；`__path_to_inode` 在 `inode_get` 前检查 `dentry_search` 结果为 `INVALID_INODE_NUM` 或越界时解锁并释放后返回 `NULL`；保留 `ROOT_INODE == 0` 合法且不增加 bitmap 扫描。
- **AI 实际修改**：
  - `src/kernel/fs/inode.c`：`inode_create()` 增加 `deleting_ip` 等待路径，保留真正 active 重复缓存 panic；`inode_create()`/`inode_put()` 将 `inode_busy[idx] = false` 移到释放 `slk` 之前；等待时先释放 `lk_inode_cache` 再调用 `sleeplock_acquire/release`；
  - `src/kernel/fs/dentry.c`：增加 `extern super_block_t sb;`，在 `dentry_create()` 开头检查 `inode_num >= sb.total_inodes`，在 `__path_to_inode()` 增加原始分量长度预检查和 `dentry_search` 返回值范围检查。
- **本组审查与验证依据**：
  - `AI-20261223-01`：使用 `/tmp/inode-race` 的本地宿主 pthread 测试桩直接编译实际 `inode.c` 修复前/后版本，fake `bitmap_try_free_inode` 在清除 inode 3 位后设置窗口标志并睡眠 200ms；修复前触发 `PANIC: inode_create: duplicate inode in cache` 退出 2，修复后输出 `race_test: PASS waited_ms=200 alloc_calls=2 inode_num=3` 退出 0。该证据是本地模拟并发窗口，不是 QEMU 官方测试。
  - `AI-20261223-02`：在 `/tmp/huikernel-longname-test` 临时内核 QEMU 副本验证 59 字节名称普通/父目录查找成功、60 字节同前缀路径均被拒绝，root 引用计数保持 1。
  - `AI-20261223-03`：在 `/tmp/huikernel-inodenum-test` 临时内核 QEMU 副本验证非法 inode 编号插入失败、根目录内容/size/bitmap 不变、空目录不分配数据块、`ROOT_INODE=0` 可正常插入、越界路径项查找失败且引用平衡。
  - `AI-20261223-04`：修复后在独立临时副本基于功能修复提交 `4097cec` 重跑 README 四组官方测试，均完整结束且串口日志与既有 `docs/lab-8-test-logs/test-1.log`～`test-4.log` 逐字节一致；同轮自主测试 `self-test: ALL PASS`。正式源码之外的定向测试均位于 `/tmp`，未加入仓库。
- **关联提交**：`4097cec`（三项修复；前序官方测试基线 `0e35948`）。
