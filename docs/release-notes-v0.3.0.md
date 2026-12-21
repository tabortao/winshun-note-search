# 笔记搜索 0.3.0

新增第五个来源 ArcMD，优先走 ArcMD 自带的命令行搜索。

- 装了 ArcMD 桌面端即可，插件会自动找到 `arcmd` 命令行；也可以设置里手动填路径。
- 设置窗口新增 ArcMD 分组：开启开关、命令行路径、空间名（留空搜全部空间，填名字只搜该空间）。
- ArcMD 结果带 `[ArcMD]` 标签，`Enter` 用 `arcmd open` 在桌面端打开，`Ctrl+Enter` 复制正文，`Shift+Enter` 复制 `[[标题]]` 双链。
- 「测试连接」多了一行 ArcMD CLI，会显示版本、空间数与耗时。
- 每源结果上限改为按五个来源平分，其余用法不变。

# Note search 0.3.0

Adds ArcMD as a fifth source, searching through the ArcMD command line first.

- With ArcMD desktop installed, the `arcmd` CLI is found automatically; you can also set its path in settings.
- A new ArcMD group in the settings window: toggle, CLI path, and Space name (empty searches every Space, a name limits to that one).
- ArcMD hits carry an `[ArcMD]` tag: `Enter` opens the note with `arcmd open`, `Ctrl+Enter` copies its content, `Shift+Enter` copies its `[[title]]` wikilink.
- "Test connection" now has an ArcMD CLI line showing version, Space count, and timing.
- Each source's share of the result limit is now split five ways; everything else works as before.
