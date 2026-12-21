# 笔记搜索 0.5.0

这一版主要让结果出来得更快。

- 边搜边出：思源内核和本地文件内容一般在一百毫秒内就有答案，现在它们的结果先显示在列表里，ArcMD、Dinox 这些要起命令行的来源随后补上，不用再等最慢的那一处。
- ArcMD 的空间列表会记住两分钟，第二次搜索省掉一次 `arcmd` 启动；多个空间改为同时搜索，空间越多省得越明显。
- Obsidian 没启动时只提示一次「Obsidian 没有启动」，不再换命令、换 `Obsidian.exe` 反复尝试。
- 其余用法不变：`bjss` / `biji` / `notes` + 关键词，`Enter` 打开、`Ctrl+Enter` 复制正文、`Shift+Enter` 复制引用、`Alt+P` 预览。

# Note search 0.5.0

This release is about getting results on screen sooner.

- Hits stream in: SiYuan's kernel API and the local file-content index usually answer within a hundred milliseconds, so their rows now appear first while the CLI-backed sources (ArcMD, Dinox) fill in behind them — no more waiting for the slowest one.
- ArcMD's Space list is remembered for two minutes (one less `arcmd` start per search) and multiple Spaces are searched in parallel, so the saving grows with the number of Spaces.
- When Obsidian is not running the list says so once ("Obsidian 没有启动") instead of retrying another command or switching to `Obsidian.exe`.
- Everything else works as before: `bjss` / `biji` / `notes` + words, `Enter` opens, `Ctrl+Enter` copies the text, `Shift+Enter` copies a link, `Alt+P` previews.
