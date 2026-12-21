# 笔记搜索（tabortao.note-search）

Win顺 的一个命令同时搜 **思源笔记 + Obsidian + Dinox + ArcMD + 本地文件内容 + Memos**，六处结果合并成一个列表，按来源分组。

## 怎么用

在 Win顺 里输入：

| 写法 | 例子 |
|---|---|
| 关键字 + 空格 | `bjss 项目管理`、`biji 周报`、`notes 旅行` |
| 关键字 + 冒号 | `bjss:项目管理` |
| 关键字紧跟中文 | `bjss项目管理`、`notes周报` |

`bjss` 是「笔记搜索」的拼音首字母。`note` 和 `笔记` 已经被别的插件占用（Obsidian 快速笔记），本插件用 `biji` 和 `notes` 代替。

结果：

- 标题前的 `[思源]` / `[Obsidian]` / `[Dinox]` / `[ArcMD]` / `[文件内容]` / `[Memos]` 说明它来自哪里；副标题是「文档 · 笔记本/文件夹/空间/标签 · 更新时间」，文件内容还会带行号或页码。
- `Enter` 在对应的软件里打开那一条（ArcMD 调 `arcmd open` 在桌面端打开，文件内容直接打开本地文件，Memos 在浏览器打开这条 memo）。
- `Ctrl+Enter` 复制正文（Obsidian 会现读整篇笔记；思源和 Dinox 复制命中块/摘要；ArcMD 复制整篇或命中段；文件内容复制文件正文或命中段；Memos 复制 memo 正文）。
- `Shift+Enter` 复制引用链接（思源的块引用、Obsidian 的 `[[文件名]]`、Dinox 的 `dinoxapp://` 链接、ArcMD 的 `[[标题]]` 双链、文件内容的完整路径、Memos 的页面地址）。
- 选中一行后按 `Alt+P` 打开 Win顺 的结果预览窗看完整正文（关键词高亮；文件内容显示文件正文或命中片段），按 `→` 或打开内容面板看详情；某个来源连不上时，其余结果照常显示，末尾会写明哪一处没搜成、下一步怎么办。

六个来源并行查询，每个最多等「单源超时」（默认 2500 ms），所以总耗时约等于最慢的那一处；结果是边搜边出的，快来源先显示、慢来源随后补上。任何一处没配好都不会影响另外五处：在设置里可以单独关掉它。

## 六个来源怎么接

| 来源 | 走什么 | 需要 |
|---|---|---|
| 思源笔记 | 主路是内核 HTTP API（`POST /api/search/fullTextSearchBlock`），连不上时用 `siyuan.exe search -w … -f json -s N -- 词` 直接读工作空间 | 思源在运行（API）或装了 siyuan.exe（后备）；token 留空会自动从 `conf/conf.json` 读，且只发给本机地址 |
| Obsidian | 官方命令行 `obsidian search:context query="…" format=json`（Obsidian 1.12.7+） | Obsidian 正在运行，且 设置 › 常规 里打开了「命令行界面」；没启动时直接提示「Obsidian 没有启动」，不重试 |
| Dinox | 本机 `dino`（`dino note search --format json --limit N -- 词`），用 node 直接跑 | 装了 `@dinoxx/dinox-cli` 并登录过 |
| ArcMD | 官方命令行（优先）：`arcmd spaces -json` 后逐空间 `arcmd space="名" search query=词 limit=N -json`；打开用 `arcmd open` | 装了 ArcMD 桌面端（自带 `arcmd` 命令行，自动找 `%LOCALAPPDATA%\Programs\ArcMD\ArcMD.exe` 或 PATH）；可不填空间名搜全部空间 |
| 文件内容 | Win顺 自带命令行 `bin\ws.exe grep --json -n N -- 词`，搜的就是 Win顺 设置 › 搜索范围 › 文件内容 里的本地内容搜索范围 | 在 Win顺 设置里打开内容索引并添加本地内容搜索范围；`ws.exe` 自动找安装目录或注册表 |
| Memos | REST API（v0.24+）：`GET /api/v1/memos?filter=content.contains("…") \|\| tags.exists(…)` | 在设置里填实例地址和访问令牌（Memos › 设置 › 访问令牌，`memos_pat_…`） |

本机实测时发现：思源内核的全文检索接口偶尔对中文关键词返回 0 条（同一个工作空间里的条目用 `siyuan.exe search` 能搜到，换一个内核端口又正常）。所以「API 说没有」时插件会再用 `siyuan.exe` 确认一次，以命令行的结果为准：宁可多花半秒，也不把「没搜到」当成真的。这一点写在源码 `src/sources/siyuan.h` 里。

## 设置

插件卡片上的「设置」打开设置窗口（也可以在任意结果行上右键 › 设置）：

- 六个来源各一组开关，默认全开；关掉的那一源不查询。
- 思源：内核地址、API token、工作空间、siyuan.exe —— 留空全部自动探测。
- Obsidian：仓库名、CLI 路径、CLI 输出方式（自动 / 强制 Obsidian.com / 强制 Obsidian.exe）。
- Dinox：Dinox.exe、dino 命令行、node.exe —— 留空自动找。
- ArcMD：命令行路径（留空自动找）、空间名（留空搜全部空间）。
- 文件内容：开关与 `ws.exe` 路径（留空自动找 Win顺 安装目录的 `bin\ws.exe`）；搜索范围就是 Win顺 自己的本地内容搜索范围。
- Memos：实例地址与访问令牌（必填，否则该源会提示未配置）。
- 通用：最多显示几条（默认 20，按来源六等分）、单源超时（默认 2500 ms）。
- 「测试连接」会把六个来源各测一遍（思源内核 + siyuan.exe、Obsidian CLI + 仓库、dino + 本地库、ArcMD CLI、Win顺 内容 ws、Memos API），报 ✓/✗ 和耗时。

设置存在 `WinShun.ini` 的 `[Plugin.tabortao.note-search]` 段。**API token 以明文存进 WinShun.ini**（Win顺 的 `updateSettings` 不收 `password` 型字段，想能在窗口里保存就只能用 `text`）；不想让它进 INI 就留空，插件会从思源的 `conf/conf.json` 读 —— 那份只会发给本机内核，内核在另一台电脑时要自己填那台的 token。

## 权限

| 权限 | 为什么需要 |
|---|---|
| `network` | 访问本机思源内核的 HTTP 接口（`127.0.0.1:<端口>`），以及你配置的 Memos 实例 |
| `processes` | 起五条命令行（siyuan.exe / Obsidian CLI / node+dino / arcmd / ws.exe），并打开 `siyuan://`、`obsidian://`、`dinoxapp://`、ArcMD、本地文件、Memos 链接或 Dinox.exe |
| `ui` | 用 Win顺 渲染的设置窗口 |
| `files:read` | 读思源的 `~/.config/siyuan/*`（端口、工作空间）、`%APPDATA%\obsidian\obsidian.json`（仓库列表）、`%APPDATA%\npm` 与 `%ProgramFiles%\nodejs`（找 dino / node） |

除你在设置里填写的 Memos 实例外，不发任何网络请求到外部服务器；查询只读，不改各软件的笔记和配置，也不会替用户启动常驻服务（Dinox.exe 只在按 Enter 打开一条笔记时才启动）。

自动定位 exe 时只看系统登记的位置（`%LOCALAPPDATA%`、`%ProgramFiles%`、`PATH`、卸载登记里的安装路径），不扫盘符 —— 插着 U 盘也不会被跑到那里的 `siyuan.exe`。搜索词一律放在 `--` 之后，`-卡片` 这种以减号开头的词不会被当成命令行选项。

## 已知限制

- 只搜正文索引：思源搜块、Obsidian 搜 Markdown 正文、Dinox 搜标题与摘要、ArcMD 走命令行全文检索、文件内容走 Win顺 的内容索引、Memos 搜正文与标签；没有加入这些索引的内容不搜。
- Memos 需要 v0.24+ 的 REST API，搜索词区分大小写。
- Obsidian 的「更新时间」来自文件修改时间，仓库路径读不到时会没有这一项。
- 思源的中文查询依赖 `siyuan.exe` 后备；只用内核 API 且思源没装命令行时，中文可能搜不到（见上）。
- 思源装在可移动盘上时不会被自动使用（只认固定盘上的安装位置）；那种情况请在设置里直接填 `siyuan.exe` 的路径。
- Dinox 的 Enter 依次尝试：已注册的 `dinoxapp://` 协议 → 直接启动 Dinox.exe 并传入笔记链接 → 导出 Markdown 打开。

## 源码与构建

- 源码：<https://github.com/tabortao/winshun-note-search>，MIT。
- C++17 + 官方单头文件 `winshun.h`，MSVC + CMake + Ninja，静态 CRT；除 WinHTTP / ws2_32 外无第三方依赖。
- `build.bat` 自动定位 Visual Studio / CMake / Ninja，构建 `note-search.exe` 并复制进插件文件夹。
- 自测：`protocol-test.exe <插件文件夹> [--offline]`；`--offline` 用 `stub-cli.exe` 假命令行和本地假 HTTP 服务覆盖六源解析、合并去重、部分失败降级、触发词正反例与设置读写，不需要装笔记软件或联网。