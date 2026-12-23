# VI-Patch 1.9.5 与 LPZ Framegen 2.0

本分支针对 PPSA38500 01.002.001 的 payload。默认启用 VI-Patch 的视野调节，保留隐藏设置、VI-PATCH 标签页和迁移后的菜单布局。独立 XML 没有改动。升级前请彻底退出游戏。**使用 LPZ XRS 时，请先设置 `FOV=0` 并关闭两项 Ultrawide。**

## 冲突与新布局

以下地址均为 RVA，区间不含右端点。LPZ 的 `source/shared/ehcave.h` 和 `source/mihawk/main.c` 将只读段尾部 `[0x9EC8EC0, 0x9ECC000)` 用作代码区。主程序占用开头 6379 字节，后续代码还会从末尾反向找至少 3424 + 64 字节的连续零区。旧版菜单的 32 条写入会破坏零区检查，导致 LPZ 报出 “pad: area … em uso por outro patch”。旧版 FOV 即使没有写这里，也会把 LPZ 代码当作预设数据读取。

本版将整段 12608 字节登记给 LPZ 2.0。视野调节只读取本版的倍率，不再从这段区域读取 XML 的黑边和预设数据。游戏内存读写入口会拒绝与该段交叠的请求。旧版 LPZ 的 text 和 bss 记录在兼容报告中另列。

| own 块内的区间 | 用途 |
| --- | --- |
| `[0xE80F6D0, 0xE80FBD0)` | 行记录 7 到 22 |
| `[0xE810040, 0xE8103E0)` | 标签页描述、虚表、查找表和行记录 0 到 6 |
| `[0xE810400, 0xE812000)` | 名字池共 7168 字节，其中字符串可用 4632 字节 |
| `[0xE812000, 0xE814000)` | 轮转存档代码 |
| `[0xE814000, 0xE814100)` | 轮转存档状态 |

轮转存档与 NPC 功能共用脚本回调，两个开关相互独立。默认每 5 分钟静默写入一次，依次使用 `11 → 12 → 13 → 11 → 12 → 14 → 11 → 12 → 15`，确认成功才前进。设为其他连续五个槽时沿用此顺序，槽数不为五时按编号循环。L3 + 方向键下独立轮转 9–10 号槽，并提示快捷存档结果。按住 R3 时不会触发快捷存档。从旧版轮转存档测试包升级时请先完全退出游戏，旧版的存档状态区与本版菜单重叠。

陀螺仪、滤镜、电台和肢解模块均在 `0xE804000` 之前。NPC 代码和状态占用 `[0xE804000, 0xE80E000)`，与新布局分离。BSS 中的行块、ROWTAB 和各行的值保留原位。23 个行块内的 46 个绝对指针、名字池内的 231 个绝对指针及 23 个标题地址同步更新。两处代码区内共修正 5 条 RIP 相对引用，位于 `0x8F6955C`、`0x8F6B880`、`0x8F6B8D5`、`0x8F6B912` 和 `0x8F6B921`。重新导入上游补丁表时须保留这套布局。

## 初始化和简中

1. `patch_game()` 根据补丁表识别 own 块依赖，跳过整组菜单的早期检查和写入。own 未就绪时不读取新标题地址。此时打开设置只会看到游戏原来的界面。
2. 主菜单附近，时间循环修饰器表连续两次计数相同且大于零后，`own_tick()` 调用 `own_ensure()`。映射失败或 eboot 基址不是 `0x400000` 时跳过菜单，避免使用无效绝对指针。
3. `lang_group()` 返回已翻译的表或内置英文表。整组先校验，再逐条写入和回读。名字池、行记录和代码就绪后才写四处入口。若设置页已打开，关闭再进入，让游戏重建界面。
4. 使用本分支的 `src/lang/zh-Hans.txt`，对应主机路径 `/data/vi-patch/lang/zh-Hans.txt`。保留 `Unlock hidden settings=1`，语言用 `Language=zh-Hans` 或简中系统下的 `Language=auto`。新版预期日志为 `77 of 77 texts translated, 3418 of 4632 string bytes used`。这条日志只证明文本已打包，还需检查 `Unlock hidden settings: applied (own memory block)` 或已安装的日志。

## FOV 与超宽屏

`First person=1` 启用第一人称切换，按住 R3 再按方向键左。此快捷键与 `FOV` 独立。配置文件缺少 `FOV` 时默认启用，已有的 `FOV=0` 会保留。

在 16:9 下启用 `FOV=1` 后，两种视角可分别调节。

- 第一人称在「设置 → VI-PATCH → 镜头 → 第一人称视野」调节。0 沿用游戏设置，1–74 在游戏自带视野的基础上按 35%–400% 缩放，14 为 100%。档位保存在 `/data/vi-patch/fpfovrow.txt`。
- 第三人称读取 `/data/vi-patch/fov.txt` 的 `fov=100`，范围为 30%–400%，游戏中约每秒刷新一次。

超宽屏与 FOV 共用投影点 `0x196C03C`。从 16:9 切到超宽屏时，两个视角的倍率暂时归为 100%，切回后恢复各自的设置。若启动游戏时就启用了超宽屏，本次启动会跳过 FOV，关闭超宽屏后需重启游戏。切换前校验投影点、宽高比入口 `0xA7A30C` 和代码区，遇到未知跳转、部分匹配或读取失败时跳过。

LPZ 的 `source/boot3/mkfov.py` 和 `main.c` 中的 `apply_fov()` 与 VI-Patch FOV 共用 `0xA7A35B`、`0xA7A44C`、`0xA78625`、`0x196C03C`。LPZ XRS 已经占用投影点时，VI-Patch 会跳过 FOV 和超宽屏。两个程序之间没有原子互斥，离线校验无法排除同时安装的竞争。

## 复现与验证

在 `src/` 执行。宿主 Python 需要 Capstone。省略电台目录挂载和环境变量时，构建默认使用仓库自带头文件。

```sh
docker run --rm -v "$PWD":/w -w /w \
  -v /Users/zeke/workspace/github_work/VI-Patch-build/radio:/radio:ro \
  -e RADIO_HEADERS=/radio ps5-payload-sdk:0.45 \
  bash -c "bash npcstrip/build.sh && bash build.sh"
python3 -B check_caves.py --report --compat
python3 -B lang/langtool.py lang/zh-Hans.txt
python3 -B check_lpz.py vi-patch.elf
```

自检覆盖补丁行范围、绝对地址、短补丁的相对位移、拼接后的代码反汇编、菜单指针、中英文键集、视角快捷键与 FOV 跳转目标。传入 ELF 时还核对编译进产物的菜单、视角、FOV 和 NPC 补丁字节，以及 FOV 配置路径。它不能验证运行时生成的所有间接地址。

真机验证时请分别测试 VI-Patch 视野调节和 LPZ XRS。检查视角切换、读档后菜单、中文显示、两种视野倍率和超宽屏切换。还需回归 NPC、体感、滤镜、电台及肢解功能，特别是电台对名字查找入口的复用。
