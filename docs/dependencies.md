# Dependencies and media

## Reproducible integration

`vcpkg.json` pins the public registry and tool checkout to a specific baseline. For normal local builds, run `scripts/bootstrap_dependencies.ps1` once, then configure CMake; installed packages and binary archives are reused. Hosted CI instead restores version/ABI-keyed compiled products, partitioned by `.ci/dependencies.yaml`. Component consumers use their bundled CMake helpers with manifest installation disabled. See the [CI product contracts](ci_and_delivery.md). No machine-specific paths or downloaded SDK sources belong in Git.

The Atlas Windows presets and dependency preparation use the toolset and SDK
selected by `scripts/initialize_toolchain.ps1`. CI includes the triplet overlay
and tool versions in vendor product keys. Each restored install supplies its
toolchain metadata before it can be merged into the consumer prefix. See
[Windows build profiles](windows_development.md#build-profiles).

The bootstrap requires Python and `scripts/ci/requirements.txt`. The Windows x64
tool's release, byte size and SHA-256 are pinned in `.ci/vcpkg_tool.yaml`; its
release must match the checked-out registry's `vcpkg-tool-metadata.txt`. Updating
the registry to a different tool release requires updating this pin from the
official `microsoft/vcpkg-tool` release asset metadata. Existing executables are
reused only after validation. Downloads use fresh request URLs and bounded
backoff for transport failures, transient HTTP errors and HTTP 618; permanent
HTTP failures and invalid payloads fail explicitly. A verified download replaces
the executable atomically, preserving the previous file on failure. Tool metrics
remain disabled. The retry policy does not change dependency versions or weaken
compiled-product identity checks.

The manifest uses vcpkg's required JSON format, an exception for tool-owned configuration. Application content remains XML and application configuration remains YAML.

Use the [dependency compatibility matrix](dependency_compatibility.md) when
changing a port, a compiler mode or an adapter's failure contract. It identifies
how adapters report errors and how to exercise their failure paths.

| Capability | Dependency / CMake target |
| --- | --- |
| ECS | EnTT / `EnTT::EnTT` |
| Diagnostics, project and editor YAML configuration | libyaml / `yaml` |
| Checked CPU allocation | mimalloc through `atlas::memory` outside ASan builds |
| Runtime PMR container storage | Standard `new_delete_resource()` with Atlas accounting |
| XML content | pugixml / `pugixml::pugixml` |
| Fixed YAML compatibility fixture | yaml-cpp / `yaml-cpp::yaml-cpp` |
| IPC and code generation | Protobuf and gRPC / `atlas::protocol` |
| C++ tests | GoogleTest / `GTest::gtest_main` |
| Shader compilation | DXC / `Microsoft::DirectXShaderCompiler` |
| Graphics | Windows SDK: Direct3D 12, DXGI, DXGUID |
| GPU allocation | D3D12 Memory Allocator / `GPUOpen::D3D12MemoryAllocator` |
| Text and images | Windows SDK: DirectWrite and WIC |
| UI sound effects | Windows SDK: XAudio2 2.9 and COM |
| Audio decode | libopus / `atlas::audio_dependencies` (`Opus::opus`) |
| Video decode | dav1d / `atlas::video_dependencies` |
| Video/audio container | libwebm / `atlas::video_dependencies` |
| Bundle authenticated encryption and key derivation | OpenSSL 3 / `OpenSSL::Crypto`, Apache-2.0 |
| Lossless bundle chunk compression | Zstandard / `zstd::libzstd`, BSD-3-Clause option |

Domain-oriented interface targets expose dependencies without coupling the scheduler to graphics, serialization, ECS or IPC. Dependency tests exercise real library symbols; generating and round-tripping a session message verifies the Protobuf toolchain. No proprietary video SDK or fallback is retained.

Codec dependencies are platform-agnostic. Native graphics, DXC and audio-device dependencies are selected only by `libs/platform/windows/` when Windows integration is enabled. `atlas::audio_dependencies` links Opus without XAudio2/COM; the native SDK target is `atlas::windows_dependencies`. Portable dependency tests and Windows SDK tests are separate targets/CTest labels. Windows is the current supported backend, not the architecture of shared libraries.

The pinned libwebm port needs its nested header root exposed by the video wrapper. The gRPC client wrapper scopes a vendor-only MSVC deprecation diagnostic from gRPC 1.84's experimental certificate helpers; project call sites retain warnings-as-errors. Generated protocol sources are compiled separately from hand-written code-quality rules.

The maintained [Protobuf overlay](../dependencies/vcpkg-ports/README.md) fixes an exported empty-string ABI mismatch between the package's C++17 runtime and C++20 MSVC Release consumers. The patch uses consistent dynamic initialization in the library and installed headers; it does not modify generated project sources. Overlay changes invalidate the CI dependency cache.

In ASan builds, `atlas::protocol` uses the message globals ABI of the uninstrumented
vcpkg Protobuf runtime. Its parser can grow packed fields without updating ASan
container bounds. The [compatibility header](../libs/ipc/include/atlas/ipc/protobuf_asan.hpp)
disables contiguous-container annotations while including `RepeatedField` and
then restores the Abseil macro. Ordinary address checks remain active, but
accesses within allocated capacity beyond the logical field size can go undetected.
Recheck this boundary with the v2 offer fixture when upgrading Protobuf.

## Media integration status

The public media stack is AV1/dav1d and Opus/libopus in WebM/libwebm.
Dependencies and real-symbol integration tests are available. A test decodes
streamer-provided Opus bytes on a CPU job. There is no WebM playback pipeline,
video presentation, audio voice manager or synchronized player.

The Windows SDK provides XAudio2 2.9 for decoded PCM integration; linking it does
not implement device playback. Codecs receive buffers through the streamer and
must not use file-opening helpers such as libwebm's `MkvReader`.
Decode state requires exclusive ordered access. Third-party decoder threads,
Atlas workers and real-time device callbacks have different ownership constraints.

Codec choice alone establishes neither visual quality nor a speed/memory guarantee.
Playback profiles, bounded queues, clock/seek rules and performance evidence are
tracked in [Media](https://github.com/ocarizr/atlas-ui/issues/33).
