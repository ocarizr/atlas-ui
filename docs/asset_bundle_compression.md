# Asset bundle compression study

The packaging profile uses Zstandard 1.5.7 at level 3 with independent 64 KiB
logical chunks by default. The pinned port offers BSD-3-Clause or GPL-2.0-only.
Atlas uses the BSD-3-Clause option and includes the dependency notices in
distributed packages. LZ4 frame compression was evaluated under its BSD 2-Clause
library license. [Zstandard license](https://github.com/facebook/zstd/blob/v1.5.7/LICENSE)
and [LZ4 license](https://github.com/lz4/lz4/blob/v1.10.0/lib/LICENSE).

## Codec comparison

Windows 11 x64, Intel Core Ultra 7 265KF, Python 3.12, zstandard 0.25.0
(libzstd 1.5.7) and lz4 4.4.5. Each codec encoded separate input slices of up
to 65,536 bytes and round-tripped each slice. Times are median per chunk in
microseconds, computed from 201 passes over the sample and divided by its
chunk count. The test measures the in-memory codec calls, including Python
binding overhead. The byte counts precede Base64 and omit bundle framing
and placement. Savings are relative to the source bytes.

| Sample | Source bytes | LZ4 bytes | LZ4 encode/decode µs | Zstd 3 bytes | Zstd 3 encode/decode µs | Zstd 3 savings |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| UI XML | 40,256 | 6,224 | 12.10 / 4.80 | 895 | 25.20 / 11.80 | 97.8% |
| Prepared UI | 110,060 | 6,359 | 6.05 / 3.95 | 1,581 | 15.00 / 7.55 | 98.6% |
| BMP texture | 70 | 78 | 0.60 / 0.70 | 60 | 0.90 / 0.30 | 14.3% |
| DXIL vertex shader | 4,452 | 3,019 | 2.60 / 1.30 | 2,704 | 12.50 / 4.50 | 39.3% |
| Segoe UI TrueType | 960,076 | 703,008 | 117.10 / 35.11 | 563,312 | 215.01 / 62.61 | 41.3% |
| AV1/Opus WebM | 85,219 | 82,698 | 10.55 / 2.90 | 81,525 | 61.80 / 3.40 | 4.3% |

The UI input declared one canvas and 600 sibling leaf records under it with
sequential four-digit IDs and text. The prepared sample is the cooked result
from `atlas_cook`. The texture is `assets/renderer/checker.bmp` and the shader
is `assets/renderer/quad.hlsl` compiled with DXC for `vertex_main` at `vs_6_0`.
The font is the Windows-installed Segoe UI regular face. The media was made
with FFmpeg using a three-second `testsrc2` clip at 320 × 180 and 24 fps, and
a 440 Hz sine at 48 kHz. The video uses libaom-av1 with `-cpu-used 6 -b:v 0 -crf 32`
and the audio uses libopus.

Zstandard level 1 encoded the font to 605,718 bytes in 137.57 µs per chunk.
Level 6 reached 540,572 bytes in 510.60 µs per chunk. Prepared UI saved only
three more bytes at level 6 versus level 3. Level 3 favors density on this
workload at bounded decode cost. LZ4 decoded both UI samples more quickly.
The packaging profile requires at least 5% and 16 bytes of savings after
Base64 per chunk. That keeps a tiny texture like the sampled BMP plain.
Audio and video entries stay plain, preserving the AV1/Opus media pipeline and
avoiding a second compression pass for the small savings observed on WebM.

Packaging the cooked UI with the Windows Debug tool produced a 146,824-byte
plain member and a 2,180-byte Zstandard member, a 98.5% reduction. Both had a
477-byte manifest and passed the loose-versus-packaged UI verification.

## Runtime accounting

Each admitted read holds at most one chunk transfer and one decode at a time.
Its high-water charge is the largest intersecting chunk's stored extent plus
alignment padding, frame bytes, decoded bytes and 256 KiB of codec allowance
when compressed. The one-shot decoder uses its bounded context and the
destination as history. Frame content size is checked before decoding and
the destination never exceeds the declared logical length.

The compressed streaming fixture records a **266,291-byte temporary
reservation peak** for a 4 KiB chunk, including the 256 KiB allowance. A full
read additionally reserves **8,195 resident bytes** for its exact result.
The charges are reserved bytes, not allocator metadata or process RSS.
The stream reports current and peak temporary and resident bytes through
`catalog_streamer::statistics()`. Profiling records `bundle.decompress` in
`streaming.cpu` after I/O readiness, including frame validation and copying
the decoded intersection. These measurements establish no storage throughput
or frame-time gain.
