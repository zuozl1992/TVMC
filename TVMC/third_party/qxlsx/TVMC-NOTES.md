# TVMC 的 QXlsx 依赖

- 来源：随附 README 标注的 QtExcel/QXlsx，许可证为 MIT，见 `LICENSE`。
- 当前源码在 `QXlsx/CMakeLists.txt` 中声明的版本为 1.5.1。
- 所需源码、CMake 文件和许可证直接随 TVMC 主仓库管理，克隆后无需执行
  `git submodule update`，配置时也不会下载 QXlsx。
- 上游示例、截图等目录仅保留在本地，由主仓库 `.gitignore` 排除。
- QXlsx 的 ZIP 读写使用 Qt 私有头文件。TVMC 在顶层查找 `GuiPrivate`，
  开发时需安装所选 Qt 6.12 Kit 对应的私有头文件，并使用同一套 Qt 编译和运行。

原仓库只记录了子模块指针 `8a13e1c86e5d4fb5e3b2fb09c7b632514f1d54ca`，
没有 `.gitmodules`，本地也没有该子模块的 Git 元数据。本次保留现有可用源码，
将其转为普通文件管理；该旧指针不作为当前源码的版本校验值。
