# resoundsend Kodi patches (CoreELEC Kodi 22 "Piers")

Branch `resoundsend-22.0` is CoreELEC's Kodi at `4665ec22a4` (the commit CoreELEC Amlogic-ce 22 pins) plus one commit
per patch, in the order they are applied:

| patch | what it does |
|---|---|
| 9100 | Silence bank: a paused passthrough stream gets real silence in its own format instead of IEC pause bursts, so the receiver stays locked |
| 9101 | Experimental TrueHD transcode mode (`KODI_TRANSCODE_TRUEHD=1`), never tested on a device |
| 9102 | ActiveAE: no engine flush on pause in passthrough mode |
| 9104 | ActiveAE: in passthrough, one sync adjust, no second mute round |
| 9105 | VideoPlayer: optionally start the clock at the audio with passthrough (flag file `/storage/.kodi/temp/ss_sync_audio`) |
| 9107 | Silence bank: separate silence for DTS:X |
| 9108 | Silence bank: DTS pauses in whole bursts |
| 9109 | Table-driven DTS passthrough policy (pass / core only / decode), for a receiver that serves only some DTS kinds |
| 9110 | Silence bank: every format pauses in whole bursts, one cursor per pause |
| 9111 | VideoPlayer: `malloc_trim(0)` after playback (glibc), so memory freed by a playback goes back to the system |
| 9112 | DTS policy decision logged at INFO; the music player (paplayer) applies the same policy table |
| 9114 | GUI: images that left the screen are kept up to a memory budget (`<gui><releasedimagesmb>`, default 64 MB) instead of 2 s regardless of size |

The patches are written for one setup (Amlogic CoreELEC box, eARC, a SoundSend-based receiver); 9105 and 9109 are
controlled by flag files under `/storage`.

## Building the silence bank

The bank is data, not code, and is not in this repository. Kodi reads `/storage/.kodi/userdata/silence/<name>.bin`,
each file a whole number of IEC 61937 bursts (native little-endian 16-bit words, as `CAEBitstreamPacker` packs them):

```sh
S="-f lavfi -i anullsrc=r=48000:cl=5.1 -t 10"
ffmpeg -y $S -c:a ac3 -b:a 448k -f spdif ac3.bin
ffmpeg -y $S -c:a eac3 -b:a 768k -f spdif eac3.bin
ffmpeg -y $S -c:a truehd -strict -2 -f spdif truehd.bin
```

Then truncate each file to a whole number of bursts (AC-3 6,144 bytes, E-AC-3 24,576, TrueHD 61,440).
FFmpeg cannot encode DTS-HD MA, DTS:X or Atmos: for `dtshd-ma`, `dtshd-ma-x`, `dtshd-core`, `dts512`, `eac3-atmos`
and `truehd-atmos`, cut a digitally silent stretch from a title you own and pack it the same way (DTS-HD MA bursts are
32,768 bytes at 48 kHz, the core 2,048). A format without a file falls back to Kodi's normal pause.
