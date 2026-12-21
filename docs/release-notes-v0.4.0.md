# 笔记搜索 0.4.0

新增第六个来源「文件内容」，把你加到 Win顺 搜索范围里的本地文件夹也搜进来。

- 复用 Win顺 设置 › 搜索范围 › 文件内容 的本地内容搜索范围，不用在插件里重复添加文件夹；文件正文、Office 文档和 PDF 都由 Win顺 自己的内容索引处理。
- 结果带 `[文件内容]` 标签，副标题显示所在文件夹与行号/页码，列表里直接展示文件内容片段；`Enter` 打开文件，`Ctrl+Enter` 复制正文，`Shift+Enter` 复制文件路径。
- 选中结果按 `Alt+P` 可在 Win顺 预览窗里看完整正文并高亮关键词（文件内容同样适用）。
- 设置窗口新增文件内容分组（开关、ws.exe 路径），`ws.exe` 默认自动找 Win顺 安装目录的 `bin\ws.exe`。
- 「测试连接」多了一行 `文件内容 · ws`，会显示 Win顺 版本、内容索引文件数和耗时。
- 每源结果上限改为按六个来源平分，其余用法不变。

# Note search 0.4.0

Adds a sixth source, "File contents", so local folders added to Win顺's search scope are searched too.

- Reuses WinShun Settings › Search scope › File contents (local content scope); there is no folder list to add here, and text files, Office documents and PDFs are handled by WinShun's own content index.
- Hits carry a `[文件内容]` tag with folder and line/page in the subtitle, and show a content snippet right in the list; `Enter` opens the file, `Ctrl+Enter` copies its text, `Shift+Enter` copies its path.
- Press `Alt+P` on a hit to open Win顺's preview window with the full text and highlighted keywords (works for file contents too).
- A new File contents group in the settings window (toggle, ws.exe path); ws.exe is auto-detected at `bin\ws.exe` under the WinShun install folder.
- "Test connection" gains a `文件内容 · ws` line showing the WinShun version, indexed file count and timing.
- Each source's share of the result limit is now split six ways; everything else works as before.
