# 笔记搜索 0.2.0

新增第四个来源 Memos，用法和以前一样。

- 在插件设置 › Memos 里填实例地址（例如 `https://memos.example.com`）和访问令牌（`memos_pat_…`），之后 `bjss` / `biji` / `notes` 会同时搜思源、Obsidian、Dinox 和 Memos。
- Memos 结果带 `[Memos]` 标签，`Enter` 在浏览器打开这条 memo，`Ctrl+Enter` 复制正文，`Shift+Enter` 复制 memo 链接。
- 设置窗口的「测试连接」多了一行 Memos，会显示实例版本和耗时。
- 每源结果上限改为按四个来源平分，其余用法不变。

# Note search 0.2.0

Adds Memos as a fourth source; usage is otherwise unchanged.

- Fill in the instance address (e.g. `https://memos.example.com`) and an access token (`memos_pat_…`) under Settings › Memos, and `bjss` / `biji` / `notes` will search SiYuan, Obsidian, Dinox and Memos together.
- Memos hits carry a `[Memos]` tag: `Enter` opens the memo in the browser, `Ctrl+Enter` copies its content, `Shift+Enter` copies its link.
- "Test connection" in the settings window now has a Memos line showing the instance version and timing.
- Each source's share of the result limit is now split four ways; everything else works as before.
