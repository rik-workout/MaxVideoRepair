# Checks on real files from public sources

In November 2026 Max Video Repair was run on real recordings that other people published: camera originals from the [FFmpeg sample archive](https://samples.ffmpeg.org/) and the [Internet Archive](https://archive.org/), and broken files attached to bug reports of [untrunc](https://github.com/anthwlock/untrunc/issues) ([original version](https://github.com/ponchio/untrunc/issues)). None of them was made for this test. The files are not part of the repository: the links below lead to the pages where they are published, and the SHA-256 checksums at the end tell whether a downloaded file is the same one.

## Camera originals, cut and damaged here

Each healthy recording was damaged the way a camera loses it: its index was removed and the data was either cut at 80% or had 64 KB wiped in the middle. The copy was then repaired and compared with the original packet by packet. [untrunc](https://github.com/anthwlock/untrunc) (the Windows build of anthwlock's version, v1-87a5d92) got the same copies, with its default run and the best of its options (`-s`, `-dyn`). The sample is the original's own healthy copy when the source had no other file from that device: a camera user has other clips from the same camera, while here only one was published.

Complete results: Max Video Repair **45 of 90** (before the fixes below: 26), untrunc 25 with its default run and 33 with the best of its options.

| Recording | Sample | Source | Cut: Max Video Repair | Cut: untrunc | Hole: Max Video Repair | Hole: untrunc |
|---|---|---|---|---|---|---|
| Android voice recorder no picture + amr_wb | own copy | [untrunc issue 4 (anthwlock)](https://github.com/anthwlock/untrunc/issues/4) | no result | complete | no result | complete |
| Nokia 3650 h263 128x96@10 + amr_nb | own copy | [FFmpeg samples](https://samples.ffmpeg.org/mobileVideo_3gp/) | refused: no sample fits | wrong frames | refused: no sample fits | wrong frames |
| phone 3GP 2003 mpeg4 160x120@5 + amr_nb | own copy | [FFmpeg samples](https://samples.ffmpeg.org/mobileVideo_3gp/) | refused: no sample fits | crashed | refused: no sample fits | crashed |
| phone 3GP 2006 h263 128x96@6.33 + amr_nb | own copy | [FFmpeg samples](https://samples.ffmpeg.org/mobileVideo_3gp/) | refused: no sample fits | wrong frames | refused: no sample fits | wrong frames |
| Sony Ericsson K750i h263 176x144@9.53 + amr_nb | own copy | [FFmpeg samples](https://samples.ffmpeg.org/mobileVideo_3gp/) | refused: no sample fits | wrong frames (`-s`) | refused: no sample fits | wrong frames (`-s`) |
| phone mpeg4 320x240@5.87 + amr_nb | own copy | [untrunc issue 72 (anthwlock)](https://github.com/anthwlock/untrunc/issues/72) | refused: no sample fits | crashed | refused: no sample fits | crashed |
| CDMA phone 3G2 mpeg4 320x240@8.81 + qcelp | own copy | [FFmpeg samples](https://samples.ffmpeg.org/mobileVideo_3gp/) | refused: no sample fits | partial (`-s`) | refused: no sample fits | partial (`-s -dyn`) |
| Lumix re-saved h264 640x480@30 + aac | own copy | [Internet Archive](https://archive.org/download/videoslumixcamdmc80) | complete | complete | timing off | partial |
| Android 7.1.1 h264 720x480@30 + aac | own copy | [untrunc issue 221 (ponchio)](https://github.com/ponchio/untrunc/issues/221) | complete | wrong frames | timing off | wrong frames |
| dashcam hevc 1920x1080@30 + no sound #1 | other file, same device | [Internet Archive](https://archive.org/download/daily-dashcam-2026-07-27-bristol-va) | complete | complete | complete | complete (`-s`) |
| Canon VIXIA HF R600 h264 1280x720@30 + aac | own copy | [untrunc issue 49 (ponchio)](https://github.com/ponchio/untrunc/issues/49) | complete | wrong frames | timing off | wrong frames |
| dashcam hevc 1920x1080@30 + no sound #2 | other file, same device | [Internet Archive](https://archive.org/download/1772716870) | complete | complete | complete | complete |
| recorder h264 1280x720@28.8 + aac | own copy | [untrunc issue 83 (anthwlock)](https://github.com/anthwlock/untrunc/issues/83) | complete | complete | complete | partial |
| recorder h264 1280x720@29 + aac | own copy | [untrunc issue 210 (ponchio)](https://github.com/ponchio/untrunc/issues/210) | complete | complete | complete | partial |
| recorder hevc 1280x720@28.8 + aac | own copy | [untrunc issue 210 (ponchio)](https://github.com/ponchio/untrunc/issues/210) | complete | complete | complete | complete (`-s`) |
| Android 7.1.1 h264 1280x720@30.1 + aac | own copy | [untrunc issue 98 (anthwlock)](https://github.com/anthwlock/untrunc/issues/98) | complete | wrong frames | timing off | wrong frames |
| DJI 2020 h264 2720x1530@30 + no sound | own copy | [Internet Archive](https://archive.org/download/dji-0753) | complete | complete | complete | wrong frames |
| DJI re-saved hevc 3840x2160@59.9 + no sound | own copy | [Internet Archive](https://archive.org/download/dji-0230) | complete | complete | refused: no sample fits | complete (`-s`) |
| Canon IXUS 1000 HS h264 1920x1080@24 + pcm_s16le #1 | other file, same device | [FFmpeg samples](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket1069/) | refused: no sample fits | partial | refused: no sample fits | partial |
| Canon IXUS 1000 HS h264 1920x1080@24 + pcm_s16le #2 | other file, same device | [FFmpeg samples](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket1069/) | refused: no sample fits | partial | refused: no sample fits | complete |
| Canon EOS 5D h264 1920x1080@30 + pcm_s16le #1 | other file, same device | [Internet Archive](https://archive.org/download/dji-0161) | complete | partial | refused: no sample fits | partial |
| Canon EOS 5D h264 1920x1080@30 + pcm_s16le #2 | other file, same device | [Internet Archive](https://archive.org/download/dji-0161) | complete | partial | refused: no sample fits | partial |
| Canon EOS 5D h264 1920x1080@30 + pcm_s16le, sample other Canon camera | other Canon camera | [Internet Archive](https://archive.org/download/dji-0161) | refused: no sample fits | wrong frames | refused: no sample fits | wrong frames |
| XDCAM HD422 FCP7 mpeg2video 1920x1080@25 + pcm_s24le | own copy | [FFmpeg samples](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket2573/) | refused: no sample fits | crashed | refused: no sample fits | crashed |
| capture card h264 1920x1080@50 + opus | own copy | [untrunc issue 265 (ponchio)](https://github.com/ponchio/untrunc/issues/265) | complete | complete | refused: no sample fits | wrong frames |
| DJI 2014 h264 1920x1080@30 + aac | own copy | [Internet Archive](https://archive.org/download/dji-0884) | complete | complete | complete | complete (`-s`) |
| Canon EOS 6D h264 1920x1080@24 + pcm_s16le | other file, same device | [FFmpeg samples](https://samples.ffmpeg.org/mov/canon_6d/) | complete | wrong frames | complete | wrong frames |
| DJI Air 3S hevc 3840x2160@30 + no sound | own copy | [Internet Archive](https://archive.org/download/dji-20250929144135-0009-d) | complete | wrong frames | complete | wrong frames |
| Canon EOS 6D h264 1920x1080@25 + pcm_s16le | other file, same device | [FFmpeg samples](https://samples.ffmpeg.org/mov/canon_6d/) | complete | wrong frames | refused: no sample fits | wrong frames |
| GoPro 2011 h264 1920x1080@30 + aac | own copy | [Internet Archive](https://archive.org/download/Flickr-6058370597) | complete | complete | complete | complete |
| DJI 2023 h264 1920x1080@30 + aac | own copy | [Internet Archive](https://archive.org/download/dji-0184) | complete | wrong frames | complete | wrong frames |
| DJI 2023 h264 1920x1080@30 + aac, sample other DJI model | other DJI model | [Internet Archive](https://archive.org/download/dji-0184) | refused: no sample fits | partial (`-s`) | refused: no sample fits | partial (`-s`) |
| Xiaomi Mi A2 hevc 2592x1940@24.6 + aac ELD | own copy | [untrunc issue 283 (ponchio)](https://github.com/ponchio/untrunc/issues/283) | no sound | wrong frames (`-s`) | no sound | wrong frames (`-s`) |
| screen recording h264 2560x1600@30 + aac | own copy | [untrunc issue 242 (ponchio)](https://github.com/ponchio/untrunc/issues/242) | complete | complete | complete | complete |
| iPhone 4 h264 1280x720@24.3 + aac | own copy | [FFmpeg samples](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket2958/) | complete | complete (`-s`) | timing off | partial (`-s`) |
| GoPro Ambarella 2013 h264 1280x720@59.9 + aac | own copy | [FFmpeg samples](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket5000/) | complete¹ | complete | complete¹ | complete¹ (`-s`) |
| recorder h264 320x240@30 + aac | own copy | [untrunc issue 32 (ponchio)](https://github.com/ponchio/untrunc/issues/32) | complete | complete | complete¹ | timing off (`-s`) |
| Sony XDCAM EX mpeg2video 1920x1080@25 + pcm_s16be | own copy | [FFmpeg samples](https://samples.ffmpeg.org/mplayer-bugs/bug2168/) | refused: no sample fits | wrong frames | refused: no sample fits | wrong frames |
| GoPro HERO4 h264 1920x1080@59.9 + aac | own copy | [Internet Archive](https://archive.org/download/GOPR0372) | complete | complete | complete | complete (`-s`) |
| GoPro HERO4 h264 1920x1080@59.9 + aac, sample other GoPro model | other GoPro model | [Internet Archive](https://archive.org/download/GOPR0372) | refused: no sample fits | wrong frames (`-s`) | refused: no sample fits | wrong frames (`-s`) |
| Sony a7S XAVC S h264 1920x1080@25 + pcm_s16be | own copy | [FFmpeg samples](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket5645/) | partial | partial | refused: no sample fits | complete (`-s`) |
| Samsung Galaxy Note 3 h264 3840x2160@30 + aac | own copy | [Internet Archive](https://archive.org/download/SGN3-2160p) | complete | timing off | complete | timing off |
| Panasonic AG-HPX301E h264 1920x1080@25 + pcm_s16le | own copy | [FFmpeg samples](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket1666/) | refused: no sample fits | complete | refused: no sample fits | complete |
| Blackmagic HyperDeck h264 1920x1080@50 + pcm_s24le | own copy | [FFmpeg samples](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket7376/) | complete | wrong frames | partial | wrong frames |
| DJI 2015 h264 3840x2160@30 + no sound | own copy | [untrunc issue 28 (ponchio)](https://github.com/ponchio/untrunc/issues/28) | complete | complete | complete | complete |

¹ All frames and sound are in place, a decoder only warns about the order of a few timestamps.

*Complete*: at least all frames but five are byte-exact, the sound is there, the length and the sync differ by no more than 0.2 s (0.35 s after a hole). *Refused: no sample fits*: the program found that the sample does not match and said so instead of writing a broken file.

## AVCHD camcorders (MTS)

These files describe themselves, so they are repaired by remuxing and need no sample. The same cut and hole were made; the decoded pictures were compared with the original's.

| Camcorder | Damage | Frames | Same as the original | Sound | Result |
|---|---|---|---|---|---|
| [Canon C100, AVCHD with PCM](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket6253/) | cut | 84 of 105 | 84 | 2.8 of 3.5 s | The file is rebuilt, but damaged areas remain |
| [Canon C100, AVCHD with PCM](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket6253/) | hole | 99 of 105 | 94 | 3.5 of 3.5 s | The file is rebuilt by remuxing, no sample was needed |
| [Canon HG10 camcorder, AVCHD](https://samples.ffmpeg.org/archive/all/) | cut | 484 of 600 | 483 | 19.4 of 24.0 s | The file is rebuilt, but damaged areas remain |
| [Canon HG10 camcorder, AVCHD](https://samples.ffmpeg.org/archive/all/) | hole | 599 of 600 | 598 | 24.0 of 24.0 s | The file is rebuilt, but damaged areas remain |
| [Panasonic camcorder, AVCHD](https://samples.ffmpeg.org/mplayer-bugs/bug1898/) | cut | 349 of 435 | 348 | 11.6 of 14.5 s | The file is rebuilt, but damaged areas remain |
| [Panasonic camcorder, AVCHD](https://samples.ffmpeg.org/mplayer-bugs/bug1898/) | hole | 432 of 435 | 426 | 14.5 of 14.5 s | The file is rebuilt by remuxing, no sample was needed |
| [Sony HDR-CX6 camcorder, AVCHD](https://samples.ffmpeg.org/V-codecs/h264/sony-hdr-cx6-avchd-interlaced-decoding-problem/) | cut | 195 of 247 | 195 | 7.1 of 9.9 s | The file is rebuilt, but damaged areas remain |
| [Sony HDR-CX6 camcorder, AVCHD](https://samples.ffmpeg.org/V-codecs/h264/sony-hdr-cx6-avchd-interlaced-decoding-problem/) | hole | 241 of 247 | 232 | 9.8 of 9.9 s | The file is rebuilt by remuxing, no sample was needed |
| [Sony NX3D camcorder, AVCHD 3D](https://samples.ffmpeg.org/3D/SonyNX3D/) | cut | — | — | — | ffmpeg could not read the file |
| [Sony NX3D camcorder, AVCHD 3D](https://samples.ffmpeg.org/3D/SonyNX3D/) | hole | — | — | — | ffmpeg could not read the file |

## Recordings that really broke

Files from bug reports and the FFmpeg archive of broken files, repaired with the healthy file the reporter attached. Where the broken file was made from a healthy one, the pictures are compared with it. Files without a sample show that the program asks for one instead of guessing; none of the files, including three that crashed untrunc, crashed or hung Max Video Repair.

| Case | Max Video Repair | Frames, sound | untrunc (best option) |
|---|---|---|---|
| phone MPEG-4 + AMR, index lost ([source](https://github.com/anthwlock/untrunc/issues/72)) | No sample fits. A healthy file recorded by the same app with the same settings is needed. | — | no result |
| recorder H.264 720p + AAC 8 kHz, index lost ([source](https://github.com/anthwlock/untrunc/issues/83)) | Done | 220 frames, 7.7 s sound, 10 decoding messages | 221 frames, 23 decoding messages |
| Android 7.1.1 H.264 720p, index lost ([source](https://github.com/anthwlock/untrunc/issues/98)) | Done | 540 frames, 18.3 s sound, 2 decoding messages | 69 frames, 474 decoding messages |
| camera H.264 720p, damaged header ([source](https://github.com/ponchio/untrunc/issues/156)) | There are no healthy samples. Add a healthy video recorded by the same app. | — | 86 frames, 3 decoding messages |
| recorder H.264 720p, index lost ([source](https://github.com/ponchio/untrunc/issues/210)) | Done | 201 frames, 7.0 s sound, 11 decoding messages | 201 frames, 21 decoding messages |
| recorder H.265 720p, index lost ([source](https://github.com/ponchio/untrunc/issues/210)) | Done | 149 frames, 5.2 s sound, 11 decoding messages | 150 frames, 16 decoding messages |
| Android 7.1.1 H.264 480p, index lost ([source](https://github.com/ponchio/untrunc/issues/221)) | Done | 338 frames, 18.9 s sound, 0 decoding messages | 38 frames, 300 decoding messages |
| capture card H.264 4:2:2 10-bit + Opus, cut ([source](https://github.com/ponchio/untrunc/issues/265)) | Done | 130 frames, 130 of 209 exact, 2.6 s sound, 0 decoding messages | 130 frames, 130 exact, 2 decoding messages |
| Xiaomi Mi A2 HEVC + AAC-ELD, cut ([source](https://github.com/ponchio/untrunc/issues/283)) | This audio format cannot be recovered yet | 127 frames, 0.0 s sound, 0 decoding messages | 10 frames, 190 decoding messages |
| recorder 320x240 + AAC, zeroed areas and index ([source](https://github.com/ponchio/untrunc/issues/32)) | Damaged areas: 5 (2 MB), they were skipped | 2697 frames, 2690 of 6651 exact, 90.7 s sound, 0 decoding messages | 2708 frames, 2681 exact, 6 decoding messages |
| Canon VIXIA HF R600, recovered by PhotoRec without index ([source](https://github.com/ponchio/untrunc/issues/49)) | Done | 210 frames, 7.0 s sound, 0 decoding messages | 1 frame, 126 decoding messages |
| DJI 4K 2015, defect, 2.5 GB ([source](https://github.com/ponchio/untrunc/issues/28)) | The sample has no audio, so the audio was not recovered | 8940 frames, 0.0 s sound, 0 decoding messages | 8940 frames, 3 decoding messages |
| GoPro HERO3 diving video, no picture ([source](https://github.com/ponchio/untrunc/issues/60)) | There are no healthy samples. Add a healthy video recorded by the same app. | — | — |
| Sony XAVC 4K, first 60 MB with the index at the start ([source](https://github.com/anthwlock/untrunc/issues/42)) | There are no healthy samples. Add a healthy video recorded by the same app. | — | — |
| Cinepak, broken header ([source](https://samples.ffmpeg.org/mov/broken-movs/)) | There are no healthy samples. Add a healthy video recorded by the same app. | — | — |
| Cinepak, broken header ([source](https://samples.ffmpeg.org/mov/broken-movs/)) | There are no healthy samples. Add a healthy video recorded by the same app. | — | — |
| Ambarella H.264 1440x1080 ([source](https://samples.ffmpeg.org/ffmpeg-bugs/roundup/issue818/)) | There are no healthy samples. Add a healthy video recorded by the same app. | — | — |
| MPEG-4 Part 2 + AAC 5.1 ([source](https://samples.ffmpeg.org/archive/all/)) | There are no healthy samples. Add a healthy video recorded by the same app. | — | — |
| HandBrake H.264 + MP3 ([source](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket5047/)) | There are no healthy samples. Add a healthy video recorded by the same app. | — | — |
| Hikvision DVR own format ([source](https://samples.ffmpeg.org/camera-dvr/hikvision/)) | There are no healthy samples. Add a healthy video recorded by the same app. | — | — |
| fuzzed file that crashed untrunc ([source](https://github.com/anthwlock/untrunc/issues/186)) | There are no healthy samples. Add a healthy video recorded by the same app. | — | — |
| fuzzed file that crashed untrunc ([source](https://github.com/anthwlock/untrunc/issues/187)) | There are no healthy samples. Add a healthy video recorded by the same app. | — | — |
| fuzzed file that crashed untrunc ([source](https://github.com/anthwlock/untrunc/issues/188)) | There are no healthy samples. Add a healthy video recorded by the same app. | — | — |
| the three fuzzed files offered as samples for a83 ([source](https://github.com/anthwlock/untrunc/issues/83)) | There are no healthy samples. Add a healthy video recorded by the same app. | — | — |

## Files and checksums

| File | Size | SHA-256 |
|---|---|---|
| [Video_020306_001.3g2](https://samples.ffmpeg.org/mobileVideo_3gp/Video_020306_001.3g2) | 0.6 MB | `b70362878657fda5df3e6d7ef9862d9cb504e7ae4a15175a8a56fd55b9c3805b` |
| [3650_sound.3gp](https://samples.ffmpeg.org/mobileVideo_3gp/3650_sound.3gp) | 0.1 MB | `cffc76f22db6ad52e2d1e123ed666c8c504b542aa602b012c7014d6baca45128` |
| [vid01774.3gp](https://samples.ffmpeg.org/mobileVideo_3gp/vid01774.3gp) | 0.1 MB | `b41b7bd090028931c3b4de42379692674c16476243e50b8a1e0664a01adf4017` |
| [Video006.3gp](https://samples.ffmpeg.org/mobileVideo_3gp/Video006.3gp) | 0.1 MB | `36a10847ea7170439b4ec91306cc31f4ef6f42f55f58b505f6c849fcd70617eb` |
| [apple_cv.mov](https://samples.ffmpeg.org/mov/broken-movs/apple_cv.mov) | 0.4 MB | `3b255b89ee4d8be499b4214477726786bb3be1eda5e11c53b18accbb9fd35817` |
| [ctk_cpro.mov](https://samples.ffmpeg.org/mov/broken-movs/ctk_cpro.mov) | 0.6 MB | `2612256361516db4a5ae77e3b48b2dfeb06aaebc0bdd8d3bc7fe06726d7d93ce` |
| [denis-mp3-broken.mp4](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket5047/denis-mp3-broken.mp4) | 72.3 MB | `40ebadad29ba0a966210ffc0a1754067651934c4c55cb6d420d2fd92b017044e` |
| [mov+mpeg4+aac++broken_file.mp4](https://samples.ffmpeg.org/archive/all/mov%2Bmpeg4%2Baac%2B%2Bbroken_file.mp4) | 5.6 MB | `7038319faf1c8f6282933ed980faa57283b9f3b922eccb9f358444bc1ca4df56` |
| [broken_by_rev15830.MOV](https://samples.ffmpeg.org/ffmpeg-bugs/roundup/issue818/broken_by_rev15830.MOV) | 3.5 MB | `62f0cb4d1810dc2e69ac630fa71534498197fc6c55fcc8fbb00241a8c58e9aea` |
| [green-lines-blocks-from-canon-100-hs.MOV](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket1069/green-lines-blocks-from-canon-100-hs.MOV) | 7.6 MB | `3d6b0433a77d876ff18eeade6377ceb00955d9013412abd5833464682584a3e1` |
| [green-block-artifacts-from-canon-100-hs.MOV](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket1069/green-block-artifacts-from-canon-100-hs.MOV) | 8.1 MB | `11a1bdfed6b62fdc601c59684e21909a2f444770dbcb3904cbc0eaea2e5c393b` |
| [mvi_9112.mov](https://samples.ffmpeg.org/mov/canon_6d/mvi_9112.mov) | 18.6 MB | `180778393f0ed01cbda59d0215b6bf46f77eaa481e2a804329554f20c8b91f78` |
| [mvi_9113.mov](https://samples.ffmpeg.org/mov/canon_6d/mvi_9113.mov) | 16.6 MB | `b9fd894e3f46cc497a9ebc2f63b2f4660fb2f5378f2ce33e016b7bd3f730b087` |
| [h264_gopro_ambarella.mp4](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket5000/h264_gopro_ambarella.mp4) | 24.1 MB | `d77f905af8f32efdae0575780067310cc13c92ae2711773f84af41be77e3d6a5` |
| [ch01_20090329170509.mp4](https://samples.ffmpeg.org/camera-dvr/hikvision/ch01_20090329170509.mp4) | 3.1 MB | `9ab8b9fc273541b88dac922ecb93c7ecb94cec9913be5d1caab7ffe9ea181f44` |
| [Blackmagic HyperDeck Studio Mini_0013_.mp4](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket7376/Blackmagic%20HyperDeck%20Studio%20Mini%5B0013%5D.mp4) | 763.0 MB | `6a85b1b8dc909316fa53b31e113d846efde592e44cca665c1f1bf461fd99c114` |
| [from_iphone4.MOV](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket2958/from_iphone4.MOV) | 21.7 MB | `606611b9555254e50aec364224e14c096a86e7b7205674e4cd715b1634f230b5` |
| [MOV00001_sonyk750i.3gp](https://samples.ffmpeg.org/mobileVideo_3gp/MOV00001_sonyk750i.3gp) | 0.1 MB | `9800173588f12eac9d6fe1e86f45d76f845e7e4d3d5ca0fbf83153e71158c970` |
| [canon_c100_h264_pcmbluray_1080_5994i_3s.MTS](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket6253/canon_c100_h264_pcmbluray_1080_5994i_3s.MTS) | 10.0 MB | `98b7c4bc44baadf29670348de861b2fe607889cf86ee598c39c21aad8f9347f3` |
| [mpegts+h264+ac3++canon-hg10-avchd-1080-50i-plays-half-speed.mts](https://samples.ffmpeg.org/archive/all/mpegts%2Bh264%2Bac3%2B%2Bcanon-hg10-avchd-1080-50i-plays-half-speed.mts) | 45.4 MB | `d5182be6abb4821eb2b709761992d1ab1241a89cbb44d30d63a2d083f14c9d70` |
| [Panasonic.mts](https://samples.ffmpeg.org/mplayer-bugs/bug1898/Panasonic.mts) | 26.4 MB | `e6a5007f1aa3db06a2a378c47be7e99333bb8e585b2d7da9fed3d4969be85aee` |
| [sony-hdr-cx-6-avchd-1080i-9-seconds.mts](https://samples.ffmpeg.org/V-codecs/h264/sony-hdr-cx6-avchd-interlaced-decoding-problem/sony-hdr-cx-6-avchd-1080i-9-seconds.mts) | 7.9 MB | `fc4f99bcf4434e7cec2ff6fca6ebcb199399a8633c450bd6f68185a8ed531ccc` |
| [00024.MTS](https://samples.ffmpeg.org/3D/SonyNX3D/00024.MTS) | 20.5 MB | `2800a816bcd6a3559ed9f5903d5ace34f53419c4d77cc7c70a8f6c37ede32301` |
| [avc-intra-panasonic-AG-HPX301E.mov](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket1666/avc-intra-panasonic-AG-HPX301E.mov) | 340.4 MB | `d7fce9fa3b6b934b4a96288173dbe8a99e0726609e22b9c4b5934bbf6bc7906e` |
| [sony_a7s_XAVC_S_1080_25p_10s.MP4](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket5645/sony_a7s_XAVC_S_1080_25p_10s.MP4) | 59.0 MB | `53bb70a08c1070b762d7914380ecb90881003d34d6add186ba7b539c3c76db10` |
| [XDCAM-EX-Sample-With_embedded_XML.MP4](https://samples.ffmpeg.org/mplayer-bugs/bug2168/XDCAM-EX-Sample-With_embedded_XML.MP4) | 41.9 MB | `781206fbfe6563aa42e93f181a410e61a3f7b517fab0b315b492d1fd4bc19744` |
| [fcp7_xdcam_hd422_1080_25p_syncbeep_2s.mov](https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket2573/fcp7_xdcam_hd422_1080_25p_syncbeep_2s.mov) | 12.5 MB | `7fd84ae404979561ccf4dd87a306c79256f936a4dee85f30f8c945697750d4ca` |
| [MVI_3293.MOV](https://archive.org/download/dji-0161/tinirt/5d/MVI_3293.MOV) | 8.4 MB | `a84d3d10a59c85ebe16f2e64a060ede5d459f0d0dbfb91e3ced9a71fa36c8839` |
| [MVI_3303.MOV](https://archive.org/download/dji-0161/tinirt/5d/MVI_3303.MOV) | 8.3 MB | `24b2e459a2a1629608a42e87dfae4c7447fa6c67e1f786c5203d8b234783f712` |
| [1785180275.MOV](https://archive.org/download/daily-dashcam-2026-07-27-bristol-va/mnt/wwn-0x50014ee200c4e30e-part1/DR260727/1785180275.MOV) | 2.7 MB | `6e583a1ebf072fee6a101a220cea32703b006c880a3ff834e33d035f06ea60cb` |
| [1772716861.MOV](https://archive.org/download/1772716870/DR260305/1772716861.MOV) | 3.2 MB | `dd7a25007ff0db7fb5289dddb2adf0902e376ee987902a28028aea38e340f790` |
| [DJI_0032.MP4](https://archive.org/download/dji-0884/Fogo%20de%20Marv%C3%A3o/100MEDIA/DJI_0032.MP4) | 16.0 MB | `772316f491c13be4ba3d24b4d3b3de83645dd317860649d17a7843947d1885cf` |
| [DJI_0191.MP4](https://archive.org/download/dji-0184/DJI_0191.MP4) | 20.2 MB | `35790156c3b36919ac6f60c9320fc8b6c817bdd1584596fc5e6a4a31bdf9d46b` |
| [DJI_0754.MP4](https://archive.org/download/dji-0753/DJI_0754.MP4) | 6.2 MB | `04986c2c11032d1f7161b0305862306454b7fac0cef5a58e797198f42fdcd14b` |
| [DJI_0206.MOV](https://archive.org/download/dji-0230/DJI_0206.MOV) | 7.2 MB | `b9c9f05974eba44620dd8609d658bda3e917bde7dab36473e4ac4cf30a799603` |
| [DJI_20250929143524_0004_D.MP4](https://archive.org/download/dji-20250929144135-0009-d/DJI_20250929143524_0004_D.MP4) | 16.9 MB | `498fd539ad0f438ee9744920e6255541253cc8c35192e00ac0a068c5c98e48bb` |
| [20131010_140847.mp4](https://archive.org/download/SGN3-2160p/20131010_140847.mp4) | 161.8 MB | `020e9ea57e3d1c2e75d13d16654d567ee720a11f42b81591bbba4f3eb1e506e0` |
| [GOPR0376.MP4](https://archive.org/download/GOPR0372/GOPR0376.MP4) | 58.2 MB | `fce39712bd2a1374a43fbaee298a4068dfc63008f59923970b13ffa6ebe201bb` |
| [GOPR0143.MP4-6058370597.mp4](https://archive.org/download/Flickr-6058370597/GOPR0143.MP4-6058370597.mp4) | 18.7 MB | `62326939e994a6fb73dc16bc0f6343865308b43894cf51a8d45294ee5a79e644` |
| [P1060659.mp4](https://archive.org/download/videoslumixcamdmc80/P1060659.mp4) | 2.0 MB | `8c97456a5330bbafa43eec950c62cd2cca59a9e38ad83cdb5e72d2f324a74530` |
| [heap-buffer-overflow1.zip](https://github.com/user-attachments/files/16845979/heap-buffer-overflow1.zip) | 0.0 MB | `d34d3ecf7e27fa7cbfc8406ecd06646dfb1ac01f7fe907403ae6206bf242de5e` |
| [segv-on-unknown-address.zip](https://github.com/user-attachments/files/16846099/segv-on-unknown-address.zip) | 0.0 MB | `2b83663f350512d7a08afad97c7b2e674a4da9f4091666670f0f95a38c02de22` |
| [heap-buffer-overflow2.zip](https://github.com/user-attachments/files/16846196/heap-buffer-overflow2.zip) | 0.0 MB | `1e67f93ff1a65865bd7b71ee9fed31199c50ad09f43d084f2ae6044e500d0c19` |
| [good2-60M.mov](https://www.dropbox.com/s/0h4nn676qktmkjy/good2-60M.mov?dl=1) | 60.0 MB | `a075492521da175043c8554467e8b821b8782657534db9424248febc1b8f488d` |
| [good-tail-10M.mp4](https://www.dropbox.com/s/ita4gobp3v14n1y/good-tail-10M.mp4?dl=1) | 10.0 MB | `684495552892e8d7ec5b97879a5743094a7a3e6231fbaa3435ca3ceed03375cf` |
| [amrwb_sample.3gp.gz](https://github.com/anthwlock/untrunc/files/2177066/amrwb_sample.3gp.gz) | 0.0 MB | `9e0f793c0277cf586ea52fe952bb2e76d667994df3fda14c24fb68820fb0a6ef` |
| [videos.zip](https://github.com/anthwlock/untrunc/files/5541296/videos.zip) | 0.7 MB | `7360db26e8b51cc1e40e678649f47b8bbc303a8fac8714ff4b7a467cbb2ac80e` |
| [file.zip](https://github.com/anthwlock/untrunc/files/6061155/file.zip) | 7.6 MB | `558a16aea0e7211fb239e8d7b0d5e2768a941f97338bd431ed7dc6dcf426c35c` |
| [out.gz](https://github.com/anthwlock/untrunc/files/2376453/out.gz) | 1.4 MB | `e940efb569a44a1ac9bd34445a6cf841bbe3ec68f5fdb0d1d139f630c92a4a83` |
| [580VideoFile.zip](https://github.com/anthwlock/untrunc/files/6860819/580VideoFile.zip) | 9.8 MB | `419aa2bf43d9da0810abf669beb356e55d8a11b701c9087f99fe688f67e09b1c` |
| [newheads.zip](https://github.com/ponchio/untrunc/files/2889458/newheads.zip) | 7.2 MB | `65fa1b5714a9f63fc81b629a391b6332f7474110cfa304391fe72af25a59d6eb` |
| [108795533-ab6b3580-75c1-11eb-8344-65c7549dfd61.mp4](https://user-images.githubusercontent.com/55678358/108795533-ab6b3580-75c1-11eb-8344-65c7549dfd61.mp4) | 4.6 MB | `b28edfa957bd9606f503232df3ea56a0556df6b96a43dbd43edf215ee9d88942` |
| [108795571-bde56f00-75c1-11eb-8dbe-26afdf6408c0.mp4](https://user-images.githubusercontent.com/55678358/108795571-bde56f00-75c1-11eb-8dbe-26afdf6408c0.mp4) | 3.0 MB | `ca2e67ac21275ec817f54720a295c8f65f78e6d279b014247ae2001618dc0005` |
| [108795584-c50c7d00-75c1-11eb-8b4b-2821bb99876d.mp4](https://user-images.githubusercontent.com/55678358/108795584-c50c7d00-75c1-11eb-8b4b-2821bb99876d.mp4) | 4.6 MB | `6f31190a453c81efa5811deb1acfdb50b060e3c3a75bd878b62917b16d851561` |
| [108795596-cb9af480-75c1-11eb-9abe-9b6ef2b7442a.mp4](https://user-images.githubusercontent.com/55678358/108795596-cb9af480-75c1-11eb-9abe-9b6ef2b7442a.mp4) | 2.3 MB | `c933b9e9bd66d75900b577d197f3bf866e3223183ee913655ec4c8ff8dfd1001` |
| [119955651-d30fd680-bfd2-11eb-873a-f00976de37cd.mp4](https://user-images.githubusercontent.com/38941206/119955651-d30fd680-bfd2-11eb-873a-f00976de37cd.mp4) | 2.2 MB | `96f6027bb4934c1ee33b646fca16e943bfd0540a48cacd0b1c9a546642838ec0` |
| [119955662-d5723080-bfd2-11eb-9b8b-d82446cc5d93.mp4](https://user-images.githubusercontent.com/38941206/119955662-d5723080-bfd2-11eb-9b8b-d82446cc5d93.mp4) | 2.0 MB | `ba0b0c2852c4f62caae701cc04a9f2c833a2bf3730d1f97a5d230db010baa444` |
| [ut_p242_nvenc_pcm.mp4](https://drive.usercontent.google.com/download?id=1Io6QYDvMOg3p1gI1dIzbAuSEKUiHLFRj&export=download&confirm=t) | 21.3 MB | `003313000856f292872368f7c46cceb8ebcca769b75600fa83d08363be13ba61` |
| [98q30m.mp4](https://files.catbox.moe/98q30m.mp4) | 10.0 MB | `71cb101492a1506ffa84849bbd076157307eddc5b61dc0401bc625112ac46e7e` |
| [lk4juo.mp4](https://files.catbox.moe/lk4juo.mp4) | 15.6 MB | `fd580ac01a1d45220ec4266a6d8d634bc5ea03d0773703a1c3d784b69ec01e4c` |
| [truncated.zip](https://github.com/ponchio/untrunc/files/15120034/truncated.zip) | 15.1 MB | `4081333732dc50be6d0ad988b8737388bf37fe110111e27cfcad24ad2eaaa51d` |
| [reference.zip](https://github.com/ponchio/untrunc/files/15119925/reference.zip) | 20.5 MB | `303da1770ff73b9def8eb4e0070ed006c72efffef24a2a680c6ce55576acd0f5` |
| [DJI_0003-defect.MOV](http://treewater.net/DJI_0003-defect.MOV) | 2558.0 MB | `ebbc1ad02ed8bdf70780682a8f64b6188d659826841189bdaacd80a5cbd57de6` |
| [DJI_0000.MOV](http://treewater.net/DJI_0000.MOV) | 1550.4 MB | `4880b60a41fbd4ea3e870e144cd4d36712fc78ae91974c25a8399bf63242595d` |
| [bad.mp4](http://9bf51cec151cfb53116c-b11226a7bb6a3627cdbba551c94163e6.r34.cf2.rackcdn.com/bad.mp4) | 27.8 MB | `4207adcba9341a640d32321628273038ccbd927305c49b8520eb27cd71f03c3a` |
| [good.mp4](http://9bf51cec151cfb53116c-b11226a7bb6a3627cdbba551c94163e6.r34.cf2.rackcdn.com/good.mp4) | 27.8 MB | `f2caf769f1523dfc2e367ead190d1ec32fd77790b0df94386b09c9ce2f5cbd88` |
| [MVI_0228.MP4](http://www.grantgoodyear.org/files/MVI_0228.MP4) | 2.8 MB | `e7d79c6a2e4db22e9075efca625043269d4b056eceb8df92863a59ea4e1e1870` |
| [f63066496_mdat.mov](http://www.grantgoodyear.org/files/f63066496_mdat.mov) | 3.4 MB | `f378d12478c87ea394d4b33b5dead3d8abb3641de4493e86bb0115b5559ce850` |
| [f63066496_mdat.mp4](http://www.grantgoodyear.org/files/f63066496_mdat.mp4) | 3.4 MB | `1d5017c29ba9dd9ab6da8c5640a2c191210449c02ba53dcfca4b33532e553a56` |
| [GOPR2455-test.MP4](http://valio.ch/damaged-diving-video/GOPR2455-test.MP4) | 3.6 MB | `b41b356151eee48ffdd88f1b1ee44e5d01a59b3c1dd06a15f5f63c9fdcf71ca9` |
