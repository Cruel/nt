> **Archived evidence.** This is the full dependency policy as it stood before #937, kept for its admission
> measurements and certification notes. The current policy is
> `docs/architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md`. Mentions of ScriptC and `noveltea-editor-tool` are out of date.

# C++ Runtime Dependency Policy

NovelTea ships C++ runtime code with C++ exceptions and compiler RTTI disabled. A dependency is not
considered compliant merely because one NovelTea target compiles with `-fno-exceptions` or
`-fno-rtti`; its own C++ objects and transitive C++ objects must be built under the same policy.

Most desktop target libraries are rebuilt through NovelTea vcpkg triplets. RmlUi is the deliberate
exception: Linux, Web, and Android all build the same pinned archive and repository-owned patch through
FetchContent. Build-host executables are kept on the ordinary host triplet because they do not enter
the shipped runtime link graph. Other Web and Android C++ dependencies are built from source and
receive the policy directly on their CMake targets.

| Dependency | Version / source | Policy configuration | Failure behavior |
| --- | --- | --- | --- |
| jsoncons | 1.10.0, shared pin in `cmake/NovelTeaJsoncons.cmake` | Header-only runtime and shared host codec consumers define `JSONCONS_NO_EXCEPTIONS=1`; shipped targets additionally compile without exceptions/RTTI. The private schema/YAML/session targets use a separate exception-enabled C++ namespace from the same pin. Raw JSON is confined to approved codec/adapter paths. | Checked readers and `JsonDecoder`/`json_access` return recoverable failures; unchecked invariant failures and allocation exhaustion remain fatal. |
| sol2 | 3.5.0 | Header-only consumers define `SOL_NO_EXCEPTIONS=1` and `SOL_NO_RTTI=1` and compile without exceptions/RTTI. | Lua syntax, runtime, conversion, binding, and coroutine failures use protected-result/status paths. Lua panic remains fatal. |
| Lua | 5.5.0 | Built as C. No C++ Lua wrapper library is linked. | Ordinary script failures are protected Lua errors; panic and allocation exhaustion are fatal. |
| RmlUi Core / Lua / Debugger | Cruel/RmlUi `feature-calc` commit `c6744d15bda5e9df7ad9c1f8eae937157e7ed309` (6.3 development line); presentation revision `6a-feature-calc-presentation-1` (`95c2fdee763da0b2d87cf13e0ee9aac690d09d13e62069ccf0b0ecf87732cbc8`), font-raster revision `6b-feature-calc-font-raster-1` (`2e259f79b14f78ff37c868f23fca0c59a33dac0d35744c4e0eba2c96e7ac4f50`), Lua-listener revision `6c-feature-calc-lua-listener-state-1` (`b519e72f0dfe1666445dccfddedf9ebf884f48ecb61ecd2ce5cddeb71327ff27`), dynamic-fallback revision `6d-dynamic-fallback-fonts-1` (`eabc10c8b95f8287f27a4979b4aac28da31e83c1143786f14fb79f47d2be19f3`), Lua pointer-ownership revision `6e-lua-pointer-ownership-1` (`d2218173bbde8be648c24be0f8b2cd844e75b17f4fdc3cfe06f149e66c87d4e8`), and final Lua error-severity revision `6f-lua-error-severity-1` (`915b7a49e69adc8a3523e1f0e6fec6b748ed5db10be11c17111db66f405978a8`) | Built statically with CSS math expressions from the same six-stage patched FetchContent source on Linux, Web, and Android. The entire family and every consumer define `RMLUI_CUSTOM_RTTI` and `ITLIB_FLAT_MAP_NO_THROW`, and compile without exceptions/RTTI. The vcpkg manifest contains no RmlUi dependency or override. The desktop installed-package fallback must report the exact final marker revision and expose the complete extension API, including dynamic fallback-family ordering. | Invalid authored resources use RmlUi return/logging paths. Failed checked casts return null. `itlib::flat_map::at()` invariant failures assert instead of throwing. Lua inline listeners retain and release callbacks against their creation state and listener table. Dynamic fallback ordering only reorders already-loaded face pointers. Lua userdata ownership uses light-userdata pointer keys, independent of CRT pointer formatting. Uncaught RmlUi Lua callback/load-string failures log at error severity; native playback captures these as diagnostics rather than interpreting pointer dispatch as Lua success. |
| rmlui-bgfx | configured Git ref/local checkout | Built from source without exceptions/RTTI under the same RmlUi custom-RTTI ABI. | Recoverable renderer/resource failures are returned or logged; renderer assertions and impossible-state failures remain fatal. |
| bgfx / bx / bimg | fetched `bgfx.cmake` bundle `1.161.9495-578` on desktop, Web, and Android, with bimg pinned to `ddbeeae05779f84f97694553eb41605a60f86f0a`; an externally installed bgfx package is only an opt-in fallback when source fetching is disabled | Runtime libraries compile without exceptions/RTTI. | Assertions and fatal callbacks remain intentional process-fatal boundaries. NovelTea handles recoverable shader, texture, and asset failures before reaching those boundaries. |
| Ozz Animation | 0.17.0, pinned source in `NovelTeaOzz.cmake` | Isolated runtime and native offline targets under the runtime compiler policy. Enabled by default with Model support. See the first-link evidence below. | Checked Prepared Model framing and inner archive validation precede reads. Invalid input fails closed. |
| Twink | v0.2.2, commit `63db875f21eae5373c6fdc9c6fe0d13705bcebc4` (MIT) | FetchContent source build; apply the runtime compiler policy to all three compiled targets (`twink_math`, `twink_evaluation`, `twink`). The engine privately links `twink::evaluation` for scalar tweens; the domain privately links `twink::math` for Reactive Drivers and `twink::evaluation` for prepared Motion Tracks. Full playback is not linked. | Invalid scalar track specifications and unrepresentable canonical durations return `animation.tween_spec_invalid` from the typed adapter. Invalid reactive solver state/steps reset to neutral. Motion Track preparation and evaluation report domain diagnostics. Twink allocation exhaustion and violated internal contracts are fatal. |
| Dear ImGui | 1.92.8 desktop; fetched source on Web/Android | When enabled, compiles without exceptions/RTTI. | Debug-only UI. Assertions and allocation exhaustion are fatal; it is not used as a recoverable authored-data boundary. |
| HarfBuzz | 14.2.1 | Desktop archives use policy triplets. Web and Android use the source CMake build with both compiler features disabled. | Shaping APIs report status/empty results; allocation exhaustion and internal assertions are fatal. |
| SDL3 | 3.4.10 desktop; Emscripten/Android platform build | C/status-code integration; no substituted C++ runtime archive is linked. | API failures are checked by NovelTea. SDL assertion/fatal platform failures remain fatal. |
| miniaudio | 0.11.25 | C implementation. | Backend and decoding failures use `ma_result`; callback contract violations and allocation exhaustion are fatal. |
| FreeType | 2.14.3 desktop; source/platform library elsewhere | C/status-code integration. | Font loading and glyph failures return `FT_Error`; NovelTea propagates recoverable failures. |
| SheenBidi | 3.0.0 | C/status-code integration. | Invalid/unsupported text input is handled by the adapter; allocation exhaustion is fatal. |
| libunibreak | 7.0 | C/status-code integration. | Break computation is non-throwing; allocation exhaustion is fatal. |
| miniz | 3.1.1 | C/status-code integration. | ZIP/package errors are recoverable and translated into NovelTea diagnostics. |
| libpng | 1.6.58; vcpkg on desktop, Emscripten `-sUSE_LIBPNG=1` port on Web, pinned upstream archive on Android; `libpng-2.0` license | C-only runtime dependency with zlib 1.3.2 as its only runtime library dependency. It introduces no C++ objects, exception ABI, or compiler RTTI. `noveltea_engine` links `PNG::PNG` privately and remains compiled under the normal no-exceptions/no-RTTI policy. | Screenshot requests reject invalid dimensions/compression levels before encoding. libpng allocation/setup failures and libpng error callbacks become failed screenshot jobs; the adapter uses libpng's `setjmp`/`longjmp` error boundary and never exposes it outside the encoder. Allocation exhaustion in NovelTea/libpng storage remains process-fatal. |

## Ozz first-link admission (#780)

**Admission completed (2026-12-13, #780/#786):** The maintainer-approved Android verification
deferral of 2026-12-12 is resolved by the matched Android builds below. The evaluator and native
host conversion are enabled by default whenever `NOVELTEA_ENABLE_MODEL_3D` is enabled. Explicitly
set `NOVELTEA_ENABLE_OZZ_ANIMATION=OFF` for static-only Model builds; Android Gradle exposes the
equivalent `-PnovelteaEnableOzzAnimation=false`. A fresh Model-disabled CMake build defaults Ozz
to `OFF`; explicitly enabling Ozz without Model support remains an error. Dependency admission
does not itself certify the Model Foundation integration or release qualification.

[NovelTeaOzz.cmake](../../../cmake/NovelTeaOzz.cmake) pins the MIT-licensed 0.17.0 archive to SHA-256
`22b4401c77a2be68acb0a8aa2e857f94dbaccfed3ab25e304a1ddea4c546e86b`. The explicit source lists
are the object inventory. The CMake 3.24 build skips the upstream 3.30 project. The 13 runtime
animation objects depend only on the 12 base objects and the platform C/C++ runtime. The five
offline builder objects are native host only. All three targets use
`noveltea_apply_runtime_dependency_policy` and the dependency checker audits the object targets,
including source overrides. GCC and Clang use `-fno-exceptions -fno-rtti` and forced
`compiler_policy.hpp`. MSVC uses `/EHs-c- /GR-` and `_HAS_EXCEPTIONS=0`. No custom RTTI is needed.

The Prepared Model codec bounds each clip section and validates its little-endian framing, masks,
padding, flat identity skeleton, versions, counts, normalized time table, compressed values, key
predecessor chains and exact consumption. The offline builder emits no names or compressed seek
tables. The validator rejects those extensions. The adapter checks both complete sections before
constructing either Ozz input archive. Malformed data and failed sampling return failure. Internal
Ozz assertions and allocation exhaustion remain fatal. The native `[model-ozz]` presentation cases
cover truncation, invalid inner archives inside intact outer framing, sparse output and conversion
fidelity. Conversion uses the existing cgltf-resolved channel indices and glTF interpolation on the
host, then samples the serialized evaluator output and refines failing continuous spans. Curves
outside the representable precision or sampling budget fail preparation.

Build `noveltea_ozz_size_baseline` and `noveltea_ozz_size_evaluator` from the same preset to
compare linked debug executables. Both read the same clip section from stdin, accept a node count
and run structural validation. The evaluator additionally reads and samples the clip. This measures
the linked runtime adapter and Ozz objects in isolation.

Linux Debug probes measured 50,784 → 259,528 bytes on disk (+208,744) and
25,494 → 150,166 bytes of text (+124,672). Rebuilt Web Debug admission probes
measured 609,252 → 3,182,121 bytes of WASM (+2,572,869) and
191,452 → 196,314 bytes of JavaScript (+4,862).
The Linux evaluator and the Web evaluator under Node both accepted the same native-produced
one-joint translation clip. Web rejected a truncated copy. When running the generated Web probe
under Node, use a CommonJS scope and supply a byte-returning `Module.stdin` callback because
the default terminal input transcodes binary bytes as UTF-8.

The Linux Debug enabled player links the evaluator and the 25 runtime sources, with no offline
builder archive in its link graph. The Web Debug configured link graph has the same runtime
closure; the Linux Debug disabled configuration has no Ozz object targets. The native and Web
Ozz compile databases contain the required compiler policy flags for every Ozz object. The
native bootstrap `[model-ozz]` package witness runs in both configurations, accepting static
Model requirements and rejecting an animated Model requirement on the disabled bootstrap before
prepared asset loading. Both complete Linux Debug player configurations linked: OFF to ON
measured 354,217,136 to 354,438,360 bytes on disk (+221,224) and 76,079,219 to 76,180,676
bytes of text (+101,457). The Web Debug player linked and its complete `cxx-policy` target
passed, including public-header probes. Packaged integration verification remains with #786.

Android admission was verified on `dev-nt` at `e22e0a6ac3f2b5143b42e6c510c6c9b6c4a27b1b`
with no tracked modifications, using ARM64 (`arm64-v8a`), API 24, NDK 28.2.13676358, CMake
3.31.6, Debug/devtools enabled and Model support enabled. Both explicit Ozz configurations
assembled `:app:assembleDebug` successfully. Native builds ran sequentially with six jobs.

| Android player measurement (bytes) | Ozz OFF | Ozz ON | Delta |
| --- | ---: | ---: | ---: |
| Unstripped shared library | 1,105,007,984 | 1,105,777,664 | +769,680 |
| `llvm-size` text | 128,500,617 | 128,669,075 | +168,458 |
| Packaged shared library | 130,384,648 | 130,556,152 | +171,504 |

The Android dependency compiler-policy check passed for both configurations: 209/213 first-party,
381/406 dependency and 240/240 fetched RmlUi C++ compile commands (OFF/ON). The enabled compile
database contains exactly 25 Ozz runtime source objects, all with `-fno-exceptions` and `-fno-rtti`;
the disabled database contains none. The enabled player link contains `ozz_animation`, `ozz_base`
and the evaluator, but neither the offline converter nor cgltf. The disabled player link contains
neither Ozz runtime archive. Evidence is in `build/reports/issue-786/android/` on `dev-nt`.
The OFF/ON APK SHA-256 hashes are respectively
`2b745d77e0b5e43b0d12b959e62d095a0b9354c5eb4863a4fa7cad9c2a981238` and
`4b5a947a7fbb7c1f3f4e0796f54c2b77a647e262015cf6509be4d06b7a0ad40f`.
Physical-device playback was not exercised; no Android device was connected.

## Native video dependency admission (#419)

The opaque native media path adds libwebm 1.0.0.32 (BSD-3-Clause), fetched from the hash-pinned
upstream archive in `cmake/NovelTeaVideo.cmake`, and libvpx 1.16.0 (BSD-3-Clause AND ISC), resolved by
the repository-pinned vcpkg manifest for desktop targets. Android uses the hash-pinned portable C
VP9 decoder source build in `cmake/NovelTeaAndroidVpx.cmake`; RTCD/version headers are generated
before CMake-owned compilation, with encoder interfaces and architecture-specific objects excluded. Only libwebm's `mkvparser/mkvparser.cc` enters
`noveltea_webm_parser`; no muxer, sample programs, WebM tools, or alternate parser are linked. Its
complete C++ closure is that one object, compiled through
`noveltea_apply_runtime_dependency_policy` with `-fno-exceptions -fno-rtti` or `/EHs-c- /GR-` and
`_HAS_EXCEPTIONS=0`. The dependency compile-database checker inventories its fetched source. libvpx
is C/assembly and introduces no transitive C++ objects or RTTI/exception ABI. Neither dependency
enters Web players, which retain browser decoding. No FFmpeg/libav library enters any player.

The adapter uses libwebm status codes and libvpx `vpx_codec_err_t`, translating malformed container,
unsupported codec, timestamp/dimension mismatch, decoder failure, and GPU resource failure to
`assets.native_video.*` diagnostics. Source bytes are bounded to 128 MiB, packets to 32 MiB, video
extent to 8192 per axis, packet count to 65,536, and libwebm reader operations to 250,000. libvpx uses one decode thread and bounded
external reference-buffer callbacks. Allocation exhaustion and violated internal library assertions
remain fatal; ordinary malformed media must return a diagnostic. `native_video_decoder_tests.cpp`
exercises real prepared VP9, held samples, independent positions, seeks, truncation, dimension
mismatch, and packet corruption. GPU conversion and async readiness are verified separately.

Linux production build, decoder failure tests (45 assertions), focused video tests (539 assertions),
and real OpenGL YUV readback/session smoke passed. Linux `cxx-policy` verified 297 first-party,
369 dependency, and 240 fetched RmlUi C++ commands. Player template license generation passed and
inventories libwebm, libvpx (including its patent notice), and Linux libva 2.23.0 headers. libva
runtime libraries are dynamically loaded system components; fetched headers introduce no C++
objects. The Linux Debug player baseline was 796,398,320 bytes on disk / 58,065,523 bytes text;
the current complete-feature build is 810,495,872 / 60,092,830, a 14,097,552-byte disk and
2,027,307-byte text delta. This is a Debug feature-level comparison, not an isolated codec or
Release-size measurement.

The Android portable source graph was configured, compiled, linked, and decoded the real VP9
fixture on a native host verification harness. No Android SDK/device was available, so that does
not establish Android platform availability. Windows/macOS resolve libvpx through their native
triplets; their SDK compilation and hardware playback remain outstanding. This Linux host has no
DRM render node, so VA-API playback is also unverified. See `docs/assets/NATIVE_VIDEO.md` for
hardware selection/fallback, GPU ownership, and verification boundaries. Full-suite/focused-preview
integration and Web verification remain in progress; this admission report is not a completion claim.

## Platform build policy

- Linux players use `x64-linux-noveltea` inside the pinned glibc 2.28 release environment and statically link libstdc++/libgcc so the host C++ runtime cannot raise the player floor. Linux authoring uses the separate `x64-linux-authoring-noveltea` triplet inside the pinned Debian 12/glibc 2.36 environment.
- Windows desktop players use `x64-windows-static-noveltea`, with the player and dependency closure compiled for Windows 10 1809 (`WINVER`/`_WIN32_WINNT` 0x0A00 and `NTDDI_VERSION` 0x0A000006). The standalone Windows CLI is a separate GNU-ABI artifact: its native FFI closure uses `x64-mingw-static-noveltea` with `x64-mingw-static-host`, then ScriptC/Zig links the final `x86_64-windows-gnu` executable under the broader upstream Windows 10 authoring contract.
- macOS arm64 players use `arm64-osx-noveltea` with deployment target 11.0. Authoring uses `arm64-osx-authoring-noveltea` with deployment target 14.0 so ScriptC/editor requirements do not raise the player floor.
- Web and Android apply `-fno-exceptions -fno-rtti` to every source-built C++ dependency target.
- MSVC desktop target libraries use `/GR- /EHs-c- /D_HAS_EXCEPTIONS=0`; the Windows CLI GNU triplet applies the corresponding `-fno-exceptions -fno-rtti` dependency policy.

The host-only narrative validator (`noveltea_narrative`, exact implementations
`tools/narrative/catalog.cpp` and `progression.cpp`) uses the same ordinary host
exception/RTTI model as native Project tooling. It reuses the existing libfyaml,
shared nonthrowing jsoncons configuration, and Project string-normalization implementations, adds no runtime
dependency, and is linked only into the native CLI. Web/Android/player targets do
not compile or link it. Catalog admission catches expected YAML/schema/I/O
failures and returns CLI diagnostics; this exemption is not permission to use its
DOM or exception model in engine runtime code.

The host `noveltea` CLI statically links the pinned bgfx shaderc source closure, including its
SPIRV-Cross/glslang compiler stack. That build-host/editor tooling may use the normal host exception
and RTTI model because it is isolated from the player graph. NovelTea does not enable vcpkg
`bgfx[tools]` or build/package a separate shaderc executable.

## Verification

`cxx-dependency-policy` reads the generated compile database and requires both compiler-policy flags on
all recognized source-built C++ dependency objects. It additionally requires the RmlUi ABI definitions
on RmlUi and `rmlui-bgfx` commands, requires fetched RmlUi compile commands on every platform, and on
Linux requires fetched RmlUi archives in the final player link while rejecting vcpkg RmlUi archives.
The configure report at `reports/rmlui-dependency.txt` records the source and patch identity.

### libpng admission evidence

The screenshot encoder admits libpng 1.6.58 as a direct runtime dependency. Desktop resolves the
vcpkg `libpng` 1.6.58 port, sourced from `pnggroup/libpng`, through the NovelTea target triplet. Web
resolves Emscripten's maintained 1.6.58 port with `-sUSE_LIBPNG=1`; Emscripten 6.0.0 fetches
`https://storage.googleapis.com/webassembly/emscripten-ports/libpng-1.6.58.tar.gz` and declares zlib
1.3.2 as the port dependency. Android fetches
the upstream `https://github.com/pnggroup/libpng/archive/refs/tags/v1.6.58.tar.gz` archive and builds
`png_static` against `ZLIB::ZLIB`. The upstream/vcpkg license is SPDX `libpng-2.0` (PNG Reference
Library License version 2). Release metadata explicitly inventories libpng 1.6.58 and zlib 1.3.2 for
Emscripten and Android instead of assuming CMake `_deps` or vcpkg status will discover platform
ports.

The complete new runtime library closure is therefore `noveltea_engine -> libpng (C) -> zlib (C)`:
desktop resolves `libpng16.a -> libz.a`, Web resolves Emscripten `libpng[-mt].a -> libz.a`, and
Android resolves `png_static -> ZLIB::ZLIB`. There are no transitive C++ objects and thus no
dependency-side compiler-exception or RTTI ABI to configure. The C++ caller remains under NovelTea's
normal `-fno-exceptions -fno-rtti` policy (or the MSVC equivalents). Desktop already contained the
same libpng/zlib archives transitively through FreeType's PNG support before the screenshot encoder
linked libpng directly.

The adapter validates requested PNG compression levels and bounded screenshot dimensions before
invoking the library. `png_create_write_struct`/`png_create_info_struct` failure, libpng write errors,
and output callback errors terminate the encode job with `screenshot.encode_failed`; libpng's C error
mechanism is contained by `png_jmpbuf`/`png_longjmp` inside each encoder operation. The host tests
`screenshot service rejects invalid compression and capture extents` and `screenshot RGBA allocation
arithmetic enforces the capture budget` exercise malformed adapter input and allocation limits.
Native and Web screenshot smokes exercise successful libpng output, including the cooperative
no-pthread Web executor. Allocation exhaustion remains fatal under the runtime's no-exception model.

Local admission verification completed Linux `cxx-policy`, Web no-thread `cxx-policy`, a Web
no-pthread screenshot smoke, and Android `assembleDebug`. Windows static and macOS arm64 resolve the
same vcpkg 1.6.58 port through their existing NovelTea triplets; those native builders remain the
platform-specific availability check. In the 2026-08-16 admission measurement, the Linux Release
player's pre-change `HEAD` executable
was 25,411,048 bytes with 21,239,288 bytes of text, while the complete screenshot/libpng change is
25,431,256 bytes with 21,257,140 bytes of text. The net feature delta is therefore 20,208 bytes on
disk and 17,852 bytes of text. Because the baseline already linked libpng through FreeType, these
figures are a conservative upper bound for the direct libpng admission rather than an isolated
libpng-only cost.

Fresh verification completed RmlUi dependency population and production builds on Linux,
Web, and Android before the Lua-listener follow-up. The three configure reports agreed on the
RmlUi source commit, presentation revision `6a-feature-calc-presentation-1`, and font-raster revision
`6b-feature-calc-font-raster-1`. The current final revision is `6f-lua-error-severity-1`; its focused Linux tests cover the exact
patch marker, ownership across different pointer formatters at collection/state close, creation-state listener teardown, uncaught callback error reporting, dynamic fallback API availability, and rejection of
the outdated installed-package marker. Full cross-platform recertification of the latest follow-up
remains required. Windows and macOS triplets are defined but require their native builders before they can
be marked validated.

## Electron editor native-module boundary

Native Node/Electron modules loaded only by the Electron editor are not linked into
`noveltea_engine`, a player executable, or an exported player template. Their C++ ABI belongs to the
Electron/Node runtime rather than NovelTea's no-exceptions/no-compiler-RTTI target ABI, so the target
library admission gate below does not apply to that isolated editor-native graph. The current examples
are `sharp` and `node-pty`. They remain shipped production dependencies and must instead pass the
editor's strict production-closure, native-staging, ASAR-unpack, and packaged-application verification
in `docs/editor/BUILD_AND_DISTRIBUTION.md`.

This boundary is not permission to route engine/runtime C++ dependencies through Electron. If an
editor-native module is linked into a NovelTea C++ target, copied into a player/export template, or
otherwise enters the player runtime graph, this boundary no longer applies and the complete admission
gate below is required before shipping it.

## Host-tool exemption

A native-only build tool may use exceptions or compiler RTTI only when all of the following are true:

- it executes on the build host and is never loaded by the runtime;
- it is resolved through the host dependency graph or an explicitly supplied executable path;
- none of its C++ objects or transitive archives appear in a shipped target's link command;
- it is not copied into desktop, Web, Android, or editor-export player templates;
- the exemption and graph boundary are documented in this file.

The current approved example is the embedded shaderc/compiler closure linked only into the standalone
host `noveltea` CLI. The Linux link audit rejects host-tool archives in `noveltea-player`. A tool
becoming runtime-linked automatically voids the exemption and requires full admission review.

### Native Project schema certification (#475)

`tools/project_authoring/` is an additional host-only exemption. Its static
`noveltea_project_authoring_contracts` library and `noveltea-schema-certify` executable use jsoncons
1.10.0 (Boost Software License 1.0), pinned to commit
`d273865feb0d7e35a757c805dc4d1d9320eb6b72` and archive SHA-256
`698f41f9f3bd1bdb3127c0548139bb3b68c379fae452c514aec9f0cf92e82b5b` in the shared
`cmake/NovelTeaJsoncons.cmake`. jsoncons is header-only, with no transitive C++ archives. The normal host exception/RTTI model
is intentional; schema compilation, malformed JSON, and unexpected validation failures are caught at
`validate_record` and returned as diagnostics. Because the native CLI also links the nonthrowing
runtime codec configuration, the schema, YAML and ProjectSession targets privately compile the same
pinned headers with the namespace token `jsoncons` remapped to `noveltea_authoring_jsoncons`.
This prevents conflicting inline/template definitions (throw versus terminate) from coalescing at
link time. The existing string/typed-result API is the boundary; no private DOM type may cross it.
The namespace definition is not propagated to dependent targets, and the shared `json_access`
header rejects the private configuration. This is compile-time isolation, not a second library
version, parser implementation, or wire format. No schema/YAML/session target links the engine,
no install/package rule exists for these libraries, and the directory rejects cross-compilation.
The host schema extension and validation targets do not enter native/Web/Android players or
export templates. A mixed-mode linked regression checks recovery and runtime admission in the
same process. Linux standalone compilation,
malformed-input self-tests, and native/Zod differential tests certify the foundation; Windows/macOS
integration and distribution remain gates for the later host-packaging/cutover tickets. See
[NATIVE_AUTHORING_CONTRACTS.md](../../architecture/NATIVE_AUTHORING_CONTRACTS.md).

### Native YAML round-trip certification (#476)

`noveltea_project_authoring_yaml` and the `noveltea-yaml-certify` host executable use libfyaml
1.0.0-beta2 (MIT license), pinned to commit `7a0d93e17b7e694c45ffb1d726665030cf0cb4ed`.
The pinned C source and its portable/transitively selected BLAKE3 objects compile into
`fyaml_static`. Unused generic, reflection, Python, upstream CLI, shared library and test
targets are excluded. The new codec uses jsoncons only inside its private C++ translation unit
and native certification executable; neither dependency is exposed in a public header.
`tools/project_authoring/` still rejects non-host builds, has no runtime link or install rule,
and retains a zero player-size impact. It uses recoverable C parser/document lifetimes and the
host-only exception boundary to reject invalid YAML/edit batches. Linux CTest and the native vs.
TypeScript Room fixture tests certify the slice; Windows/macOS CI and final packaging gates
remain requirements before authoritative cutover.

### Host model source preparation (#778)

`noveltea_model_preparation` uses cgltf 1.15 (MIT), pinned to the v1.15 source archive with SHA-256
`84e352092e5cd6aab7f66de62ddb66beb5e6f18d412ca9d12950d7a55bfef25a`.
Only the single C implementation translation unit is compiled; there are no transitive C++ objects
or additional archives. Its private include path and implementation are reachable only from the
native project-authoring host target, not from any production module. The parent directory rejects
cross-compilation; Editor WASM, Web and Android players consume the backend-neutral Prepared Model
codec instead. Native players have no link edge to the host target. The parser reports errors via
`cgltf_result` and releases its allocation arena on every completed parse; the host wrapper owns
bounded source/dependency reads and returns diagnostics. The host wrapper uses the ordinary host
exception/RTTI policy; no parser code or header enters runtime compilation.
Model image admission reuses the already admitted libpng and bimg decoders on the host,
after backend-neutral PNG/JPEG structural and raster-budget checks. This does
not introduce a new image library or a renderer dependency into domain/content.

## Admission gate

### Header-only XXH3 content fingerprints (#571)

NovelTea uses the upstream xxHash v0.8.4 implementation (BSD 2-Clause),
pinned to commit `c87183a77d67f7d37e3d2d1b7eaac5e7c695e4f0` through
`cmake/NovelTeaXxhash.cmake`. The `noveltea_xxhash` INTERFACE target
exposes the single upstream C header with `XXH_INLINE_ALL`: there are no
new linked C++ objects, C or C++ archives, shared libraries, runtime loader
dependencies, upstream background threads, RTTI, or exception requirements.
The wrapper in `engine/include/noveltea/core/fingerprint.hpp` uses the
no-allocation one-shot XXH3-128 and stack-owned streaming XXH3-128 API.
Callers supply valid spans/string views; the underlying update routine
reports failure only for invalid state/arguments. The runtime's thumbnail
fingerprint uses the one-shot XXH3-64 function. Hashing is not a parser or
an authentication boundary; it only fingerprints locally obtained bytes.
Both engine and host objects retain their normal target-specific
no-exceptions/no-RTTI policies.

Linux x86-64 checks include upstream-known XXH3 vectors, binary and
streaming-equivalence tests, and native validation qualification. Upstream
xxHash provides portable scalar implementations and target-specific SIMD
selection for desktop, WebAssembly, and ARM; the interface does not require
an ISA-specific global compiler flag. Web/Android and Windows/macOS platform
builds remain separate platform qualification requirements. As only
inlined code is included in consumers, there is no transitive library size
impact; incremental machine-code impact should be checked in final player
binary comparison rather than presumed to be zero.

Any pull request or implementation that adds or materially upgrades a shipped C++ dependency must add
or update its row in the matrix above and provide all of the following evidence:

1. Exact version, source, license, and acquisition path.
2. Complete transitive C++ target/archive graph for every supported platform.
3. Exact compiler flags and library macros that disable exceptions and compiler RTTI, or the documented
   custom RTTI mechanism used consistently across the ABI.
4. Recoverable API subset and the status/result mechanism NovelTea uses instead of exceptions.
5. Explicit classification of fatal assertions, panic callbacks, allocation exhaustion, and other
   process-fatal behavior.
6. Representative malformed-input or runtime-failure tests at the NovelTea adapter boundary.
7. Linux, Web, and Android build availability, plus Windows/macOS availability when those platforms are
   supported by the dependency.
8. `cxx-policy` results proving the dependency objects receive the required compiler policy.
9. Binary-size impact for a meaningful new or upgraded runtime dependency.

Admission is rejected when the only evidence is that headers compile under `-fno-exceptions`, when a
transitive C++ archive is unaudited, when recoverable authored input can reach an abort-only API, or
when custom RTTI is enabled on only part of a dependency family.

## Contributor checklist

Any new shipped runtime dependency must record its language, exact no-exception configuration, exact
no-RTTI or custom-RTTI configuration, transitive C++ graph, replacement failure mechanism, recoverable
API subset, platform availability, representative failure-path tests, and binary-size impact before it
is admitted.
