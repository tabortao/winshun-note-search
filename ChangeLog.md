# 变更日志

本文件格式基于 [Keep a Changelog 中文版](https://keepachangelog.com/zh-CN/1.1.0/)，
版本号遵循[语义化版本](https://semver.org/lang/zh-CN/)。

## [Unreleased]

## [0.5.1] - 2026-12-21

### Changed

- 设置窗口改为页签：当前生效 / 思源笔记 / Obsidian / Dinox / ArcMD / 文件内容 / Memos / 通用 / 测试连接，窗口高度从 1020 降到 660。
- 「当前生效」默认只显示启用来源、搜索方式的简单摘要；点「详情」图标按钮展开或收起完整的地址、命令行与仓库探测结果。
- 点「测试连接」自动切到测试连接页签；切换页签时会保留其他页签里还没保存的修改。
- 自测补充页签结构、详情展开与测试页签切换断言。
- 通过 GitHub Actions 在线构建并发布 0.5.1 正式版（`tabortao.note-search-0.5.1.wsplugin`）。

### Fixed

- 修复「当前生效」页点「详情」看不到内容：改为展开时重新渲染页面并放入详细结果，收起时移除，不再依赖宿主的静态节点可见性。

## [0.5.0] - 2026-12-21

### Added

- 结果边搜边出：答得快的来源（思源内核、本地文件内容）先出现在列表里，慢的来源随后补上，不必等最慢的那一处。
- ArcMD 的空间列表缓存两分钟，多个空间同时搜索。

### Changed

- Obsidian 没启动时直接显示「Obsidian 没有启动」，不再换命令重试。
- 自测新增「渐进式结果」与「Obsidian 没启动」两个离线场景。
- 通过 GitHub Actions 在线构建并发布 0.5.0 正式版（`tabortao.note-search-0.5.0.wsplugin`）。

## [0.4.0] - 2026-12-21

### Added

- 新增「文件内容」来源：复用 Win顺 搜索范围里的本地内容搜索范围（ws.exe grep），文本、Office 文档和 PDF 的命中一起出结果。
- 设置窗口新增文件内容分组（开关、ws.exe 路径）与「测试连接」的 文件内容 · ws 一行。
- 自测新增假 ws 的离线用例 `content` 与真机用例 `content-real`。

### Changed

- 结果按来源分组顺序变为思源 → Obsidian → Dinox → ArcMD → 文件内容 → Memos，每源上限改为按六等分。
- 命令说明、插件描述、设置窗口文案、README 和使用说明同步补充「搜索并展示 Win顺 搜索范围里的文件内容」。
- 使用说明与插件 README 补充 `Alt+P` 打开 Win顺 预览窗查看结果正文。
- 通过 GitHub Actions 在线构建并发布 0.4.0 正式版（`tabortao.note-search-0.4.0.wsplugin`）。

## [0.3.0] - 2026-12-21

### Added

- 新增 ArcMD 笔记来源：自动探测 ArcMD 命令行，按全部或指定空间搜索并可打开、复制与引用。
- 设置窗口新增 ArcMD 分组（开关、命令行路径、空间名）与「测试连接」的 ArcMD 一行。
- 自测新增假 arcmd 的离线用例与真机 `arcmd-real` 用例。

### Changed

- 结果按来源分组顺序变为思源 → Obsidian → Dinox → ArcMD → Memos，每源上限改为按五等分。
- 命令说明、设置窗口文案、README 和使用说明同步补充 ArcMD。

## [0.2.0] - 2026-12-21

### Added

- 新增 Memos 来源：填好实例地址和访问令牌后，即可和另外三个来源一起搜索并打开对应 memo。
- 设置窗口新增 Memos 分组（开关、地址、访问令牌）与对应的「测试连接」一行。
- 自测新增假 Memos 接口的离线用例与读取环境变量的真机用例。

### Changed

- 结果按来源分组顺序变为思源 → Obsidian → Dinox → Memos，每源上限改为按四等分。
- 命令说明、设置窗口文案、README 和使用说明同步提到 Memos。

## [0.1.1] - 2026-12-14

### Fixed

- 三个来源的 exe 自动定位不再扫盘符：思源只查 `%LOCALAPPDATA%`、`%ProgramFiles%`（含 `(x86)`）、`PATH` 和卸载登记里的安装目录；自动探测到的 `siyuan.exe`、`Obsidian.exe`、`Dinox.exe`、`node.exe`、`dinox.js`/`dinox.cmd` 还都要求落在固定盘上，插着 U 盘也不会被误跑（设置里手填的路径不受影响）。
- 从本机 `conf.json` 读到的 token 只发给本机地址（127.0.0.0/8、`::1`、`localhost`）；内核地址填的是另一台机器时不再把本机 token 发过去，测试连接会说明「token 没有发送」。
- 思源与 Dinox 的命令行把选项放在前面，搜索词放在 `--` 之后：`-卡片` 这类以减号开头的词不会再被当成命令行选项。
- 设置窗口标题下的版本号改从 `src/version.h` 的 `NS_VERSION` 读，和 `plugin.json`、exe 版本资源是同一份；`manifest` 用例会把三者比一遍，不一致就失败。
- 三个来源的连接缓存加锁：设置窗口的线程和搜索线程同时读它时不再有数据竞争，重建连接仍在锁外做。

### Changed

- 设置窗口里「内核地址」「API token」的说明写明了 token 只发本机、远程内核要自己填。
- 发布说明改成一版一段中文、一段英文，不再重复同一段文案。

## [0.1.0] - 2026-12-13

### Added

- 一个命令（`bjss` / `biji` / `notes` + 关键词）同时搜思源笔记、Obsidian、Dinox：三条路径各用独立线程与独立超时并行查询，结果合并成一个列表并按来源分组，组内按更新时间倒序；插件显示名为「笔记搜索」。
- 触发词 `bjss` / `biji` / `notes`，支持「关键字 + 空格」「关键字 + 冒号」「关键字紧跟中文」三种写法；因为 `note` 与 `笔记` 已被其它插件占用，改用这三个。
- 每条结果带来源标签（`[思源]` / `[Obsidian]` / `[Dinox]`）与「文档 · 笔记本/文件夹 · 更新时间」副标题，随行可看详情。
- `Enter` 按来源打开（`siyuan://blocks/<id>`、`obsidian open`、`dinoxapp://` 或启动 Dinox.exe），`Ctrl+Enter` 复制正文，`Shift+Enter` 复制引用链接。
- 单一来源失败、超时或被关掉时不隐藏其余结果，列表末尾给出原因与下一步，并附一个打开设置窗口的入口。
- 设置窗口：三个来源各一组开关与路径，思源地址/token/工作空间、Obsidian 仓库与 CLI 输出方式、Dinox 的 dino/node/Dinox.exe，通用条数与单源超时，以及一键「测试连接」分别报各来源的 ✓/✗ 与耗时。
- 自动探测：思源端口（`port.json`，再试 6806）、token（`conf.json`）、工作空间与 `siyuan.exe`；Obsidian 的 CLI 与仓库（注册表、安装目录、`obsidian.json`）；Dinox 的 `dinox.js`/`node.exe` 与 `Dinox.exe`（卸载登记里的 DisplayIcon、Program Files）。
- 思源内核 API 返回 0 条且关键词含中文时，再用 `siyuan.exe search` 确认一次，避免把内核索引的偶发空结果当成真的没有。
- 自测工具 `protocol-test` 覆盖清单、触发词正反例、文本处理、合并去重、部分失败、超时、禁用来源、动作、详情、设置窗口的保存/重置/测试连接，以及界面树是否符合宿主的控件白名单；`--offline` 子集用 `stub-cli.exe` 假命令行，无需安装三款笔记软件。
- 工程与发布：CMake + Ninja + 静态 CRT 的 C++17 原生插件，`build.bat` 自动定位工具链，`tools/pack.py` 按官方规则打包，GitHub Actions 在标签上构建、跑离线测试并附包到 Release。

### Fixed

- 设置窗口点不开：界面树里的分组节点只写了 `title` 和 `children`，缺 `type: "section"`，宿主的校验直接拒掉且不回显原因；现在每个节点都带 `type`，`ui_open` 失败的原因也会写进 `plugins.log`。
- 图标不显示：`icon.png` 重新导出为 256×256 的 RGBA PNG。之前那版是量化后的调色板图，透明度表被量化弄坏（几乎全透明），卡片上看起来就是没有图标。
- Obsidian 搜不到东西时误报失败：CLI 无匹配时输出的是 `No matches found.`（纯文本、退出码 0），以前被当成坏输出，列表里会多一行「Obsidian 这次没搜成」；现在认成 0 条的正常结果，也不再多余地重试一次 `search`。