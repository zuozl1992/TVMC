Synthetic HEVC regression fixture (64x48 black video, 25 fps, 1.2 seconds).
No broadcast content is included.

Generate the base elementary stream with FFmpeg/libx265:

```
ffmpeg -f lavfi -i color=c=black:s=64x48:r=25 -t 1.2 \
  -pix_fmt yuv420p10le -c:v libx265 -preset ultrafast \
  -x265-params log-level=error:pools=1:keyint=10:repeat-headers=1:colorprim=9:transfer=18:colormatrix=9 \
  -f hevc hlg.hevc
```

Before each VCL NAL unit, insert the Annex B prefix SEI bytes
`00 00 00 01 4e 01 93 01 00 80`. This sets alternative transfer
characteristics (payload type 147) to reserved value 0, despite the
SPS declaring HLG (transfer characteristics 18). Unmodified FFmpeg
reports reserved; ignoring only this invalid SEI restores the SPS value.
