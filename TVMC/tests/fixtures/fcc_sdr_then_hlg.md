Synthetic 64×48 H.264 video at 50 fps. The first second is BT.709, followed by
three seconds of HLG. Generate both pieces from FFmpeg's `color=c=blue:s=64x48:r=50`
source using `-vf setparams=color_primaries=<P>:color_trc=<T>:colorspace=<M>`,
with BT.709 for all three values in the first piece and `bt2020`, `arib-std-b67`,
`bt2020nc` in the second. Use `-c:v libx264 -pix_fmt yuv420p -preset ultrafast
-g 50 -sc_threshold 0 -muxdelay 0`. Join the resulting MPEG-TS files with the
concat demuxer and `-map 0:v -c copy -muxdelay 0`.
