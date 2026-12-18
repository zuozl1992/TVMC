Synthetic 2-second MPEG-TS clip. The muxer groups multiple AAC frames into each
audio payload, so video with later timestamps arrives before the matching audio.

```sh
ffmpeg -f lavfi -i 'color=c=red:s=64x48:r=25' \
  -f lavfi -i 'sine=frequency=440:sample_rate=48000' \
  -t 2 -c:v mpeg2video -bf 0 -c:a aac -b:a 64k -f mpegts playback_packet_order.ts
```
