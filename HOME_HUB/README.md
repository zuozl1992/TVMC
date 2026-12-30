# HOME_HUB

定时读取 M3U、下载 XMLTV，并将调谐器文件发布到现有 HTTP 服务使用的目录。导出时移除直播 URL 的 FCC 参数，以兼容 Plex 添加的调谐参数。容器无需对外开放端口。

## 部署

在 `HOME_HUB` 目录运行以下命令，将 M3U 放入 `data/input`，并在 `data/config.toml` 填写实际 EPG 地址、调谐器地址和三个更新时间。

```sh
mkdir -p data/input
test -f data/config.toml || cp data/config.example.toml data/config.toml
docker compose build
docker compose run --rm publisher --once
docker compose up -d
```

默认挂载当前目录下的 `data`。如果数据放在服务器其他位置，先设置 `export HOME_HUB_DATA_DIR=/srv/home-hub/data`，再将配置和 M3U 放入该目录。配置里的相对路径以 `config.toml` 所在目录为基准。修改定时配置后运行 `docker compose restart publisher`。

将现有 HTTP 服务的根目录指向宿主机数据目录中的 `publish/current`。这个路径是一个相对符号链接。若 HTTP 服务也在容器内，应挂载整个 `publish` 父目录，使其能跟随 `current` 切换到新版本。Plex 手动添加调谐器时使用配置中的 `plex.base_url`，XMLTV 地址则是该地址加上 `/xmltv.xml`。

若现有 HTTP 服务已经指向数据目录，在配置中设置 `output_dir = "."` 和 `publish_directly = true`。服务会先生成所有文件，再逐个原子覆盖同名文件。HTTP 服务应限制可访问的文件，避免对外提供 `config.toml`。

## 更新行为

每天按 `timezone` 和三个不同的 `update_times` 运行。第一次部署可用 `--once` 立即发布。每次重新读取 M3U，并下载普通或 gzip 压缩的 XMLTV。XMLTV 节目按 `tvg-id` 匹配，台标使用 M3U 中的 `tvg-logo`。没有匹配到节目的频道复用上游 XMLTV 中频道 `9999` 的节目，输出时按各自的 Plex 频道号关联。

发布结果包括 `discover.json`、`lineup_status.json`、`lineup.json`、`xmltv.xml` 和同一份指南的 gzip 压缩版 `xmltv.xml.gz`。下载失败、上游指南无法解析，或有频道需要回退而 `9999` 没有节目时，继续提供上一版。运行 `docker compose logs publisher` 可查看直接匹配和使用 `9999` 的频道数量。

在配置的 `[plex]` 下设置 `include_logos = false`，即可省略 XMLTV 的频道台标，让 Plex 显示频道名称。默认值为 `true`。
