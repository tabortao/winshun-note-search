# 笔记搜索 0.1.1

修了几个安全问题和一个界面上的小毛病，用法不变。

- 思源 exe 的自动定位不再从 C: 试到 H: 去找安装目录，只查 `%LOCALAPPDATA%`、`%ProgramFiles%`、`PATH` 和系统卸载登记里的路径；插着 U 盘也不会误跑那里的 exe。
- 从本机 `conf/conf.json` 读到的 token 只发给本机内核；内核地址填的是另一台电脑时，要自己填那台的 token。
- 思源和 Dinox 的命令行把搜索词放在 `--` 之后，`-卡片` 这种以减号开头的词不会再被当成选项。
- 设置窗口标题下面的版本号现在跟插件版本是同一份，不会再显示旧版本。
- 三个来源的连接缓存加了锁，设置窗口和搜索同时用时不再抢同一个缓存。

# Note search 0.1.1

Fixes a few safety issues and one stale label; usage is unchanged.

- Finding the SiYuan executable no longer scans `C:` through `H:` for an install folder. It only looks at `%LOCALAPPDATA%`, `%ProgramFiles%`, `PATH`, and the uninstall entry's path, so a plugged-in drive cannot get its exe run by typing a keyword.
- A token read from this machine's `conf/conf.json` is sent only to a local kernel. If the kernel address points at another computer, its own token has to be typed in.
- SiYuan and Dinox now get their query behind `--`, with the options first, so a word like `-cards` is no longer read as an option.
- The version under the settings window title comes from the same place as the plugin version, so it cannot show an old number again.
- The three connection caches are now locked: the settings window and a search can run at the same time without racing on them.