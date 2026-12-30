# TVMC：IPTV 频道管理、扫描与播放

**中文** | [English](README_EN.md)

TVMC 是一款用于 macOS 和 Windows 的 IPTV 桌面工具，可以导入和整理频道、检查或扫描频道源、播放直播，以及导出播放列表。

[GitHub 发行页](https://github.com/zuozl1992/TVMC/releases) · [GitCode 发行页](https://gitcode.com/zuozl/TVMC/releases)

## 快速上手

首次启动时，按提示选择配置文件和数据库的保存位置。在「软件配置 → 导入文件」中可以导入 MC、M3U 或 TXT；选中已有频道列表导入后，即可在「频道源浏览」中双击一行播放。

| 页面 | 用途 |
| --- | --- |
| 频道编辑 | 按名称、频道 ID 或描述搜索；双击单元格编辑 ID、名称、分组、台标或描述。配置 EPG 后，点「匹配EPG」可批量匹配频道 ID。 |
| 频道源浏览 | 按名称、频道 ID 或地址搜索，按类型和 HLG 筛选。表格显示原始源地址和 FCC；双击一行播放该源。 |
| 频道源检查 | 预览画面和检测分辨率、帧率、HLG，检测值与已保存值不同时标红。可编辑源的 FCC、回看和代理转换设置。 |
| 频道源扫描 | 通过 URL 模板或地址列表批量探测频道源。结果可保存为 MC，并按提示导入。 |
| 频道源播放 | 使用 FFmpeg 播放。左侧列表按频道组织，各频道下的源默认收起；底部可切换源、停止、调节音量和静音。离开此页时停止播放。 |

界面支持中英文切换。

在底部「配置路径」添加或切换配置。各套配置文件应放在不同文件夹，并使用不同的数据库。软件会在切换时重启；旧版路径自动登记为默认配置。

<details>
<summary>查看导入格式示例</summary>

**MC**：每行填入频道名、类型、分辨率、帧率和地址，也可直接导入 TVMC 保存的扫描结果。

```text
示例频道 HD 1920x1080(25),rtp://239.49.0.1:8000
```

**M3U**：用 `group-title` 声明频道分组。

```m3u
#EXTM3U
#EXTINF:-1 group-title="临时",示例频道
rtp://239.49.0.1:8000
```

**TXT**：先用 `分组名,#genre#` 声明分组，再逐行填入频道名和地址。

```text
临时,#genre#
示例频道,rtp://239.49.0.1:8000
```

</details>

## 配置 EPG、代理和回看

- **EPG**：在「软件配置 → 服务器配置」填写下载地址，支持 XML 和 gzip 压缩的 XML。下载成功后按提示重启，再在「频道编辑」中批量匹配频道 ID。
- **代理和 FCC**：启用「代理转换」的源使用配置的单播服务地址和源本身的协议。可在「频道源检查」中为每个源填写 FCC；勾选「启用统一FCC」后，代理转换的源改用统一地址。播放页不使用 FCC。
- **回看**：在服务器配置中设置回看模板，并按需配置路径替换（例如将 `/PLTV/` 替换为 `/TVOD/`）。在「频道源检查」中打开该源的「回看」开关，再点「回看」按钮测试。

## 扫描与导出

在「频道源扫描」中输入模板，或者选择每行一个地址的文本文件。模板中用 `#` 分隔离散值，用 `[起始-结束]` 表示范围，例如：

```text
rtp://239.49.{0#1}.{[1-254]}:8000
```

线程数可设为 1–128。通过 HTTP 代理扫描时建议用 1 个线程；直接扫描 RTP/UDP 地址不受这条建议约束。普通扫描失败后不重试，精细扫描对暂时性失败最多重试两次。「自动跳过」会跳过同 IP 已有成功结果的后续候选。

- **M3U / TXT**：按选中的分组和清晰度导出。M3U 对所有选中的源统一排序；TXT 保留分组，按组内排序。排序依次为频道 ID 升序、类型降序、HLG 优先、有自身 FCC 的源优先，最后比较原始源的主机和地址。帧率不参与这两种格式的排序。
- **XLSX / CSV**：导出包含原始源地址和 FCC 列的表格。「频道源浏览」的搜索和筛选不会限制导出范围。
- **日志**：「软件配置 → 导出文件」可将日志保存为按时间命名的 ZIP。

## 检查更新

在底部「关于」中可以查看当前版本、检查更新和下载。程序启动后也会自动检查 GitCode 上的发行信息。有可用更新时，「关于」按钮会显示红点；下载完成并通过校验后，程序会打开下载目录，由用户自行安装。

## 从源码构建

需要 Qt 6.12、FFmpeg 9、CMake 3.19 或更新版本，以及支持 C++17 且与 Qt Kit 匹配的编译器。FFmpeg 开发包须提供 `avformat`、`avcodec`、`avutil`、`swscale` 和 `swresample`。

```sh
git clone https://github.com/zuozl1992/TVMC.git
cd TVMC
```

建议用 [Qt Online Installer](https://www.qt.io/download) 安装 Qt，再用 Qt Creator 打开 `TVMC/CMakeLists.txt` 并选择 Qt 6.12 Kit。

- **macOS**：使用 Qt 安装目录中的 Qt，FFmpeg 9 和 `pkg-config` 可通过 Homebrew 安装。从仓库根目录运行以下命令，按实际安装位置调整 Qt 路径。
- **Windows x64**：FFmpeg 9 共享开发包不随 Git 提供。将其解压至 `TVMC/third_party/ffmpeg/windows-x64/`，或通过 `FFMPEG_DIR` 指定 SDK 路径。详见 [Windows 构建与 FFmpeg 配置](docs/WINDOWS_BUILD.md)。

```sh
cmake -S TVMC -B TVMC/build -DCMAKE_PREFIX_PATH="$HOME/Qt/6.12.1/macos"
cmake --build TVMC/build
```

源码和 QML 界面分别位于 `TVMC/src/` 和 `TVMC/resources/qml/`。用于 XLSX 导出的 QXlsx 源码已随仓库提供，无需初始化子模块。

## 界面预览

<details>
<summary>展开 TVMC 2.5.1 界面截图</summary>

![频道编辑](docs/assets/page_1.jpg)
![频道源浏览](docs/assets/page_2.jpg)
![频道源检查](docs/assets/page_3.jpg)
![频道源扫描](docs/assets/page_4.jpg)
![频道源播放](docs/assets/page_5.jpg)
![软件配置](docs/assets/page_6.jpg)

</details>

## 近期变更

- **2.5.2**：支持多套独立配置，可切换设置、频道数据库和 EPG 缓存。频道编辑新增源数量、重复 ID 和 EPG 名称检查，并统一了底部工具栏的三个对话框。M3U 导出可为没有回看的源匹配同频道、同分辨率的回看地址；回看模板支持 APTV 的 `:utc` 后缀，解决江苏电信 CCTV1 等源的回看时间偏移。
- **2.5.1**：增加单源 FCC、频道搜索与频道源筛选，更新导出字段及播放列表排序。
- **2.5.0**：增加 FFmpeg 频道源播放页，支持从浏览表格直接播放。
- **2.4.1**：支持回看模板和试播，将软件更新移到「关于」。

## 反馈

欢迎通过 [GitHub Issues](https://github.com/zuozl1992/TVMC/issues) 反馈问题，或提交 Pull Request。报告问题时可附上「关于」中的版本信息及相关日志。

## 致谢

感谢 [Qt](https://www.qt.io/)、[FFmpeg](https://ffmpeg.org/) 和 [QXlsx](https://github.com/QtExcel/QXlsx)。项目开发与重构得到 OpenAI Codex 和 MiMoCode 的辅助。

## 许可证

Copyright © 2026 TVMC

本项目采用 GNU 通用公共许可证第 3 版或任何后续版本（`GPL-3.0-or-later`）。本软件不提供任何担保，详见[许可证全文](docs/COPYING)。
