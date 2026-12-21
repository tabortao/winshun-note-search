# 笔记搜索（winshun-note-search）

Win顺 的一个命令同时搜 **思源笔记 + Obsidian + Dinox + ArcMD + 本地文件内容 + Memos**，六条路径并行查询，结果合并成一个列表，按来源分组。

```
bjss 项目管理
├─ [思源]     项目管理           卡片盒-PARA · 2026-09-23 15:31
├─ [Obsidian] 项目管理           IPARA · 03-Resources/Templates · 2026-04-30 14:24
├─ [Dinox]    自然计划法核心步骤   读书卡片 · 2026-02-02 08:07
├─ [ArcMD]    项目计划           Personal · 2026-12-10 09:30
├─ [文件内容]  项目计划           D:\Docs\项目 · 第 12 行 · 2026-12-10 08:30
└─ [Memos]    项目管理备忘       工作/项目 · 2026-12-11 11:30
```

- `Enter` 在对应软件里打开（文件内容直接打开本地文件）；`Ctrl+Enter` 复制正文；`Shift+Enter` 复制引用链接（思源块引用 / `[[文件名]]` / `dinoxapp://` / ArcMD 双链 / 文件路径 / Memos 链接）；`Alt+P` 在 Win顺 预览窗里看选中的结果，关键词高亮。
- 某个来源连不上时其余照常显示，列表末尾写明哪一处没搜成、下一步怎么做；也可以单独关掉它。
- 六个来源各用独立线程、独立超时（默认 2500 ms），总耗时约等于最慢的那一处；列表边搜边出，快来源先显示。

## 触发词

| 写法 | 例子 |
|---|---|
| 关键字 + 空格 | `bjss 项目管理`、`biji 周报`、`notes 旅行` |
| 关键字 + 冒号 | `bjss:项目管理`、`notes:周报` |
| 关键字紧跟中文 | `bjss项目管理`、`notes周报` |

`bjss` = 笔记搜索。`note` 与 `笔记` 已被插件库里的 `888bik.obsidian-quicknote` 占用（`check.py` 的关键字冲突是「小写后精确相等」），所以本插件用 `biji` / `notes` 代替，**不会**抢 `notebook`、`notepad`、`noteapi`、`note` 这些输入。

`sy` / `siyuan` / `dinox` 仍然由各自的插件负责，本插件不声明这些关键字。

## 六个来源

| 来源 | 主路径 | 后备 |
|---|---|---|
| 思源笔记 | 内核 HTTP API `POST /api/search/fullTextSearchBlock`（端口从 `~/.config/siyuan/port.json` 探测；token 从工作空间 `conf/conf.json` 读，且**只发给本机地址**） | `siyuan.exe search -w <工作空间> -f json -s N -- <词>` |
| Obsidian | 官方 CLI（Obsidian 1.12.7+）：`obsidian search:context query="…" format=json`，输出选项放在命令名之后 | — |
| Dinox | 本机 `dino`：`dino note search --format json --limit N -- <词>`，用 node 直接跑（绕开 cmd 的中文乱码） | — |
| ArcMD | 官方命令行（优先）：`arcmd spaces -json` 列出空间，再 `arcmd space="…" search query="…" limit=N -json` 逐空间搜；`ArcMD.exe` 自动探测或设置里指定 | — |
| 文件内容 | Win顺 自带命令行 `bin\ws.exe grep --json -n N -- <词>`，搜的就是 Win顺 设置 › 搜索范围 › 文件内容 里的本地内容搜索范围（文本、Office、PDF 走 Win顺 内容索引） | — |
| Memos | REST API（v0.24+）：`GET /api/v1/memos?filter=content.contains("…") \|\| tags.exists(…)`，Bearer 访问令牌 | — |

打开方式：思源用 `siyuan://blocks/<id>`；Obsidian 用 `obsidian open path=…`（失败退回 `obsidian://open?vault=…&file=…`）；Dinox 依次尝试已注册的 `dinoxapp://` 协议、带链接启动 `Dinox.exe`、导出 Markdown；ArcMD 用 `arcmd space="…" open file="…"`；文件内容用 `openPath` 打开本地文件；Memos 在浏览器打开 `<实例地址>/memos/<uid>`。

ArcMD 默认搜全部空间，也可以只填一个空间名；命令行留空时自动找 `%LOCALAPPDATA%\Programs\ArcMD\ArcMD.exe` 或 PATH 里的 `arcmd`。

Memos 需要在设置窗口里填实例地址（例如 `https://memos.example.com`）和访问令牌（在 Memos 的 设置 › 访问令牌 生成，`memos_pat_…`）。

## 工程

```
winshun-note-search/
├─ CMakeLists.txt  build.bat          C++17 + MSVC + Ninja，静态 CRT，/utf-8 /W4 /permissive-
├─ src/
│  ├─ main.cpp                        协议入口、结果组装、动作与详情
│  ├─ common.{h,cpp}                  文本/文件/进程/WinHTTP 小工具，统一的 Hit / Outcome
│  ├─ merge.{h,cpp}                   六源合并、组内排序、去重、按条数裁剪
│  ├─ settings.{h,cpp}                设置窗口（专用线程里调 ui_open/ui_update）
│  ├─ sources/siyuan.{h,cpp}          思源内核 API + siyuan.exe 后备
│  ├─ sources/obsidian.{h,cpp}        Obsidian 官方 CLI
│  ├─ sources/dinox.{h,cpp}           dino 命令行 + Dinox.exe 探测/启动
│  ├─ sources/arcmd.{h,cpp}           arcmd 命令行：列空间、逐空间搜索、解析 passage 输出、open
│  ├─ sources/content.{h,cpp}         Win顺 内容搜索：ws.exe status/grep，复用 搜索范围 › 文件内容
│  ├─ sources/memos.{h,cpp}           Memos REST API（Bearer 令牌 + CEL filter）
│  └─ version.rc                      exe 版本信息（0.5.0）
├─ third_party/winshun.h              官方单头 SDK，原样
├─ tools/protocol-test.cpp            按宿主管道驱动的自测（--offline 可离线）
├─ tools/stub-cli.cpp                 假 siyuan.exe / Obsidian.com / dino，仅供自测
├─ tools/pack.py                      按官方 tools/build.py 规则打包 .wsplugin
├─ docs/                              使用说明、开发说明、发布说明
└─ tabortao.note-search/              插件文件夹（plugin.json、README.md、icon.png、exe）
```

## 构建与自测

```bat
rmdir /s /q build
build.bat
build\bin\protocol-test.exe tabortao.note-search            :: 全部（含本机真机）
build\bin\protocol-test.exe tabortao.note-search --offline  :: 不需要笔记软件与外部网络的用例
```

`build.bat` 用 vswhere 找 Visual Studio，再找 CMake / Ninja，都没有会提示装什么；`--offline` 用 `stub-cli.exe` 和本地假 HTTP 服务覆盖六源解析、参数、合并去重、部分失败降级、触发词正反例、动作与设置读写，CI 只跑这一组。真机测试 Memos 可设置环境变量 `NOTESEARCH_MEMOS_URL` / `NOTESEARCH_MEMOS_TOKEN` 后运行 `protocol-test.exe tabortao.note-search memos-real`；真机 ArcMD 用 `protocol-test.exe tabortao.note-search arcmd-real`（关键词可用 `NOTESEARCH_ARCMD_KEYWORD` 覆盖）；真机文件内容用 `protocol-test.exe tabortao.note-search content-real`（关键词可用 `NOTESEARCH_CONTENT_KEYWORD` 覆盖）。

## 安装

Win顺 设置 › 插件 › 从压缩包安装，选打好的 `tabortao.note-search-0.5.0.wsplugin`；或者把 `tabortao.note-search/` 整个文件夹复制到 `%LOCALAPPDATA%\WinShun\plugins\tabortao.note-search\`。首次启用要在窗口里确认权限。

## 权限

| 权限 | 用途 |
|---|---|
| `network` | 访问本机思源内核 HTTP 接口（`127.0.0.1`），以及用户配置的 Memos 实例 |
| `processes` | 五条命令行、`siyuan://` / `obsidian://` / `dinoxapp://` 链接、Dinox.exe、ArcMD 打开、打开本地文件、浏览器打开 Memos |
| `ui` | 设置窗口 |
| `files:read` | 思源的 `~/.config/siyuan/*`、Obsidian 的 `obsidian.json`、`%APPDATA%\npm` 与 `%ProgramFiles%\nodejs` |

## 已知限制

- 只搜正文索引：思源搜块、Obsidian 搜 Markdown 正文、Dinox 搜标题与摘要、ArcMD 走命令行全文检索、文件内容走 Win顺 的内容索引（Office/PDF 由 Win顺 解析，取决于搜索范围里开启的类型）、Memos 搜正文与标签；不在这些索引里的内容不搜。
- Memos 只支持 v0.24+ 的 REST API，且搜索词区分大小写（服务端 CEL `contains` 的行为）。
- Obsidian 需要 1.12.7+ 且在运行、并打开「命令行界面」；`Obsidian.exe` 没有 stdout，插件默认用同目录的 `Obsidian.com`。
- Dinox 的 `--select` 在 3.5.2 上会把字段滤掉，所以不传它，用默认 payload。
- API token 只能在设置窗口里以 `text` 保存（会明文进 `WinShun.ini`）；思源不想这样留空即可，插件会读 `conf/conf.json` —— 但那份只发给本机地址，内核在另一台机器时要自己填。Memos 的访问令牌同样以明文保存在 `WinShun.ini`。
- 思源、Dinox 的搜索词都放在 `--` 之后（选项在前），所以 `-卡片` 这种以减号开头的词不会被当成命令行选项；Obsidian 用 `query=…` 的键值形式，本来就不会混。
- `siyuan.exe` / `Obsidian` / `Dinox.exe` 只从系统登记的位置找（`%LOCALAPPDATA%`、`%ProgramFiles%`、注册表、`PATH`），不扫盘符。

版本历史见 [ChangeLog.md](ChangeLog.md)，许可 [MIT](LICENSE)，作者 tabortao。