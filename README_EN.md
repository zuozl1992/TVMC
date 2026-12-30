# TVMC: IPTV channel management, scanning, and playback

[中文](README.md) | **English**

TVMC is a macOS and Windows desktop app for importing and organizing IPTV channels, checking or scanning stream sources, playing live streams, and exporting playlists.

[GitHub releases](https://github.com/zuozl1992/TVMC/releases) · [GitCode releases](https://gitcode.com/zuozl/TVMC/releases)

## Quick start

On first launch, choose where to store the configuration and database files. Import an MC, M3U, or TXT list under **Settings → Import File**, then double-click a row in **Channel Browse** to play that source.

| Page | What it does |
| --- | --- |
| Channel Edit | Search by name, channel ID, or description. Double-click a cell to edit the ID, name, group, logo, or description. After configuring EPG, use **Match EPG** to match channel IDs in bulk. |
| Channel Browse | Search by name, channel ID, or address and filter by type or HLG. The table shows the original source address and FCC. Double-click a row to play it. |
| Channel Check | Preview the stream and check resolution, frame rate, and HLG. Values that differ from the saved settings are shown in red. Edit the source's FCC, catch-up, and proxy conversion settings here. |
| Channel Scan | Probe sources in bulk using a URL template or a list of addresses. Save the results as an MC file and follow the prompt to import them. |
| Channel Playback | Play streams with FFmpeg. The list on the left groups sources under each channel and starts with those groups collapsed. Use the controls at the bottom to switch sources, stop, adjust volume, or mute. Playback stops when you leave the tab. |

The interface is available in Chinese and English.

Use **Reconfigure** at the bottom to add or switch profiles. Keep each settings file in a separate folder and use a separate database for each profile. TVMC restarts when you switch and automatically registers legacy paths as the default profile.

<details>
<summary>Show import format examples</summary>

**MC**: Enter the channel name, type, resolution, frame rate, and address on each line. You can also import scan results saved by TVMC directly.

```text
Example HD 1920x1080(25),rtp://239.49.0.1:8000
```

**M3U**: Set the channel group with `group-title`.

```m3u
#EXTM3U
#EXTINF:-1 group-title="临时",Example
rtp://239.49.0.1:8000
```

**TXT**: Declare a group with `group name,#genre#`, then enter the channel name and address on each following line.

```text
临时,#genre#
Example,rtp://239.49.0.1:8000
```

</details>

## EPG, proxy, and catch-up settings

- **EPG**: Enter an EPG download URL under **Settings → Server Config**. Plain XML and gzip-compressed XML are supported. After a successful download, restart when prompted, then match channel IDs in **Channel Edit**.
- **Proxy and FCC**: A source with proxy conversion enabled uses the configured unicast server and the source's own protocol. Set FCC for individual sources in **Channel Check**, or select **Use a shared FCC server** to use one address for sources with proxy conversion. The playback tab does not use FCC.
- **Catch-up**: Set a catch-up template in the server settings and add a path replacement if needed, such as `/PLTV/` to `/TVOD/`. Enable catch-up for the source in **Channel Check**, then use the catch-up button to test it.

## Scanning and exporting

Enter a template in **Channel Scan**, or select a text file with one address per line. In a template, use `#` to separate individual values and `[start-end]` for a range. For example:

```text
rtp://239.49.{0#1}.{[1-254]}:8000
```

You can use 1–128 threads. Use one thread when scanning through an HTTP proxy; this recommendation does not apply to direct RTP/UDP scans. A normal scan does not retry failures. Fine scanning retries transient failures up to twice. The optional auto-skip setting skips later candidates at an IP that already produced a successful result.

- **M3U / TXT**: Export the selected groups and quality levels. M3U sorts all selected sources together; TXT keeps groups together and sorts within each group. Both sort by channel ID ascending, type descending, HLG first, sources with their own FCC first, then the original source host and URL. Frame rate is not a sort key for these two formats.
- **XLSX / CSV**: Export a table with the original source address and an FCC column. Search and filters in **Channel Browse** do not limit the export.
- **Logs**: Export logs as a timestamped ZIP from **Settings → Export File**.

## Updates

Use **About** in the bottom toolbar to view the current version, check for updates, or download one. The app also checks GitCode after startup. A red dot on **About** indicates an available update. After downloading and verifying the package, the app opens the download folder so you can install it yourself.

## Build from source

You need Qt 6.12, FFmpeg 9, CMake 3.19 or newer, and a C++17 compiler that matches your Qt Kit. The FFmpeg development package must provide `avformat`, `avcodec`, `avutil`, `swscale`, and `swresample`.

```sh
git clone https://github.com/zuozl1992/TVMC.git
cd TVMC
```

Install Qt with the [Qt Online Installer](https://www.qt.io/download), then open `TVMC/CMakeLists.txt` in Qt Creator and select a Qt 6.12 Kit.

- **macOS**: Use Qt from the Qt installation directory. You can install FFmpeg 9 and `pkg-config` through Homebrew. Run the commands below from the repository root and adjust the Qt path to match your installation.
- **Windows x64**: The FFmpeg 9 shared SDK is not tracked in Git. Extract it to `TVMC/third_party/ffmpeg/windows-x64/`, or set `FFMPEG_DIR` to your SDK directory. See [Windows build and FFmpeg setup (Chinese)](docs/WINDOWS_BUILD.md).

```sh
cmake -S TVMC -B TVMC/build -DCMAKE_PREFIX_PATH="$HOME/Qt/6.12.1/macos"
cmake --build TVMC/build
```

The C++ and QML code lives in `TVMC/src/` and `TVMC/resources/qml/`, respectively. The repository includes the QXlsx source for XLSX export, with no submodule setup required.

## Screenshots

<details>
<summary>Show TVMC 2.5.1 screenshots</summary>

![Channel Edit](docs/assets/page_1_en.jpg)
![Channel Browse](docs/assets/page_2_en.jpg)
![Channel Check](docs/assets/page_3_en.jpg)
![Channel Scan](docs/assets/page_4_en.jpg)
![Channel Playback](docs/assets/page_5_en.jpg)
![Settings](docs/assets/page_6_en.jpg)

</details>

## Recent changes

- **2.5.2**: Switch between profiles with separate settings, channel databases, and EPG caches. Channel Edit now shows source counts and checks for duplicate IDs and unmatched EPG names. The three bottom toolbar dialogs share the same style. M3U export can borrow catch-up URLs from sources with the same channel and resolution. Catch-up templates support APTV’s `:utc` suffix to correct time offsets on sources such as Jiangsu Telecom’s CCTV1.
- **2.5.1**: Added per-source FCC, channel search, and source filters; updated export fields and playlist sorting.
- **2.5.0**: Added a playback tab using FFmpeg and direct playback from the source browser.
- **2.4.1**: Added catch-up templates and test playback, and moved updates to **About**.

## Feedback

Report issues on [GitHub](https://github.com/zuozl1992/TVMC/issues) or send a pull request. When reporting a problem, include the version from **About** and any relevant logs.

## Acknowledgments

Thanks to [Qt](https://www.qt.io/), [FFmpeg](https://ffmpeg.org/), and [QXlsx](https://github.com/QtExcel/QXlsx). OpenAI Codex and MiMoCode assisted with development and refactoring.

## License

Copyright © 2026 TVMC

TVMC is licensed under the GNU General Public License, version 3 or any later version (`GPL-3.0-or-later`). The software is provided without warranty. See the [full license text](docs/COPYING).
