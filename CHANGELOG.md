# Changelog

## 1.1.0

Checked on 70 real files from public sources: camera originals and recordings that really broke. See [tests/public_files.md](tests/public_files.md).

- GoPro HERO4 and later: the headers the camera writes before every frame are recognized, so these recordings are repaired instead of refused.
- DJI drones with flight data (Air 3S and others), Sony XAVC S (a7S) and Canon EOS: their service data between frames no longer turns into false frames or noise in the sound.
- Canon camcorders (VIXIA): the camera's own repair blocks are skipped, no frames are lost.
- Blackmagic HyperDeck: the filler of its 4 KB blocks is not taken for sound, and the sound keeps the exact length of each portion.
- AVCHD with LPCM sound (Canon C100 and others) is remuxed into MKV with the same sound as plain PCM.
- Phones that stamp frames by their own clock (Android, iPhone 4, Samsung): picture and sound stay in sync. Before, they could drift apart by up to a second.
- Phones that start the sound a little after the picture keep that delay, as in the original.
- Display order of GoPro and other cameras that show a few frames before each keyframe.
- AAC-ELD sound (some Xiaomi phones) is reported as not recoverable instead of producing false frames; the picture is repaired.
- Sturdier search for frames after damage and in the middle of large files with uncompressed sound.

## 1.0.0

The first public release.

- Batch repair of MP4 and MOV recordings without an index, with automatic choice of a matching sample.
- Codecs: H.264, H.265, ProRes, DNxHD, DNxHR, Motion JPEG, AV1 and VP9. Audio: AAC, PCM, AC-3, E-AC-3, ALAC, FLAC and Opus.
- MKV, WebM, TS, M2TS, MTS, FLV and AVI are repaired by remuxing, without a sample.
- Interface in English, Russian, German, French, Spanish, Portuguese, Dutch, Italian, Polish, Ukrainian, Chinese and Japanese.
- Update button with checksum and signature checks, and an automatic rollback.
- Problem report button that shows exactly what is shared and sends nothing by itself.
