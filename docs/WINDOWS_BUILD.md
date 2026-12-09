# Windows 构建与 FFmpeg 配置

项目使用 Qt 6.12、FFmpeg 9。当前本地附带的 FFmpeg SDK 是 Windows x64 的 9.1 shared build。

## 依赖目录

将 Windows FFmpeg 开发包解压到以下位置，去掉压缩包最外层的版本目录：

```text
TVMC/third_party/ffmpeg/windows-x64/
├── include/        # libavformat、libavcodec、libavutil、libswscale 等头文件
├── lib/            # MSVC .lib 和 MinGW .dll.a 导入库
├── bin/            # avformat-63.dll、avcodec-63.dll、avutil-61.dll、swscale-10.dll 等
├── LICENSE
└── README.txt
```

保留开发包的其他文件。此依赖目录整体被 Git 忽略；重新克隆仓库后需要单独放入开发包。
项目不会在配置时下载 FFmpeg。

## Qt Creator

使用 Qt 安装目录提供的 Qt 6.12 x64 Kit 打开 `TVMC/CMakeLists.txt`。默认自动查找上述 SDK，
无需设置 `FFMPEG_DIR`、系统 PATH 或修改源代码中的路径。构建时按 Kit 编译器选择 MSVC
的 `.lib` 或 MinGW 的 `.dll.a`，并自动将 SDK `bin/` 中的 DLL 复制到可执行文件旁边。
开启 `BUILD_TESTS` 时也会为使用 FFmpeg 的测试程序复制 DLL。

内置 SDK 只适用于 x64；32 位和 ARM64 Kit 需要通过 `FFMPEG_DIR` 指向对应架构的 SDK。
Qt、编译器和 FFmpeg 的目标架构必须一致。

## 使用其他 FFmpeg SDK

Windows 查找优先级：

1. CMake 变量 `FFMPEG_DIR`。
2. 环境变量 `FFMPEG_DIR`。
3. 项目内的 `third_party/ffmpeg/windows-x64/`。
4. `CMAKE_PREFIX_PATH` 等系统搜索路径下的开发包。

例如在 Qt Creator 的 CMake 配置中添加 `FFMPEG_DIR:PATH=C:/SDK/ffmpeg`。
此目录应直接包含 `include/`、`lib/`、`bin/`。显式指定的目录不完整时直接报错，避免悄悄
链接到其他 SDK。配置阶段检查所需头文件、导入库、带 ABI 版本的 DLL 和 FFmpeg 9 版本。

配置日志会输出实际选择的 `Windows FFmpeg SDK` 路径。依赖库不要求加入系统 PATH；
安装规则也会将 DLL 安装到程序目录，并保留 FFmpeg 许可证。这里的规则只配置 FFmpeg 依赖，
应用发布仍按项目的 Qt 部署流程处理。

## 配置回归验证

在 macOS/Linux 上可运行以下独立测试，只编译一个小型探针，不构建 TVMC：

```sh
python3 TVMC/tests/test_windows_ffmpeg.py --cmake /path/to/Qt/Tools/CMake/bin/cmake \
  --sdk TVMC/third_party/ffmpeg/windows-x64
```

测试覆盖自动发现、显式路径与环境变量优先级、系统路径回退、MSVC/MinGW 导入库选择、
缺失文件报错、切换版本时重新校验、x64 限制以及间接依赖 DLL 复制。实际 SDK 头文件也参与
编译校验；Windows DLL 的链接与程序启动仍需在 Windows Qt Creator 中验证。
