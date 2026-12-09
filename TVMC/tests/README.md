# 回归测试

`test_channel_workflows.cpp` 使用临时 SQLite 数据库和可控探测器，覆盖：

- 按数据库主键编辑频道及字段白名单。
- M3U/TXT 导入分组、保留用户已有分组。
- 不带台标的频道查询仍返回真实清晰度。
- 简化 MC 扫描结果及含空格频道名的导入。
- 重复扫描的并发上限、异步停止、停止期间禁止重启。
- HTTP组播代理的端点归一化、同一代理顺序扫描、不同代理并发及重复扫描。
- 探测开始之前取消。

使用项目已有的 `BUILD_TESTS=ON` 开关启用，随后通过 CTest 执行。
这套测试不启动应用界面，不读取用户数据库，也不访问外部频道源。
FFmpeg 在真实网络阻塞期间的中断仍需要单独的集成验证。

`test_stream_probe.cpp` 使用回环 HTTP 服务和本地 MPEG-TS 视频验证频道源检查：
首次或前两次 HTTP 503 后自动恢复、持续 503 达到三次后只报告一次失败，
以及 HTTP 404/401 不重试。成功时还验证真实视频参数和关键帧解码。
`fixtures/channel_check.ts` 为 FFmpeg 生成的 64×48、25fps、1.2 秒蓝色视频，
不包含外部频道内容，测试不需要访问 IPTV 服务：

```sh
ffmpeg -f lavfi -i color=c=blue:s=64x48:r=25 -t 1.2 -an -c:v mpeg2video -g 5 -bf 0 -f mpegts channel_check.ts
```

`test_edit_tab.js` 直接执行编辑页中的排序和保存函数，检查排序后按主键保存、
失败时恢复原值、未修改时不重复提交。安装 Node.js 时会自动注册到 CTest，
也可不编译项目直接运行：

```sh
node TVMC/tests/test_edit_tab.js
```
