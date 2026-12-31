# C++ Runtime Dependency Policy

NovelTea ships C++ with C++ exceptions and compiler RTTI turned off. Read this before you add or upgrade a
library, or change how one is built. The steps for the build files are in the
[build guide](../build/OVERVIEW.md#add-or-update-a-dependency).

A dependency does not comply just because a NovelTea target compiles with `-fno-exceptions`. Its own C++
objects, and those of everything it pulls in, must be built under the same policy.

## Admission gate

A change that adds or materially upgrades a shipped C++ dependency must add or update its row in
[the table](#shipped-dependencies), and must provide all of this evidence in the pull request or issue:

1. Exact version, source, license and how it is fetched.
2. The complete graph of transitive C++ targets and archives on every supported platform.
3. The exact compiler flags and library macros that turn off exceptions and compiler RTTI, or the library's
   own RTTI mechanism, used consistently across the ABI.
4. The part of its API that can recover from failure, and the status or result NovelTea uses instead of
   exceptions.
5. What is fatal: assertions, panic callbacks, running out of memory and anything else that ends the process.
6. Tests with malformed input or runtime failures at the NovelTea adapter.
7. Builds on Linux, Web and Android, and on Windows and macOS where the dependency supports them.
8. `cxx-policy` results showing that the dependency's objects get the required flags.
9. The effect on binary size, for a meaningful new or upgraded runtime dependency.

Admission is rejected when:

- the only evidence is that the headers compile with `-fno-exceptions`
- a transitive C++ archive has not been audited
- authored input that should be recoverable can reach an API that only aborts
- custom RTTI is enabled for only part of a dependency family

C libraries and header-only libraries pass the same gate. Say so where a point does not apply, for example
that a C library adds no C++ objects.

## Contributor checklist

Before a new shipped runtime dependency is admitted, record all of these:

- [ ] its language
- [ ] exact no-exceptions configuration
- [ ] exact no-RTTI or custom-RTTI configuration
- [ ] transitive C++ graph
- [ ] what replaces exceptions when something fails
- [ ] recoverable part of the API
- [ ] platform availability
- [ ] tests of representative failures
- [ ] binary size impact

## Shipped dependencies

The files named here hold the exact pins and hashes. Desktop versions without a pin of their own come from
the vcpkg baseline in `vcpkg-configuration.json`.

Running out of memory and failed internal assertions are fatal for every library below.

| Dependency | Version and source | Policy configuration | Recoverable failures |
| --- | --- | --- | --- |
| jsoncons | 1.10.0, `cmake/NovelTeaJsoncons.cmake` | Header only. Shipped code defines `JSONCONS_NO_EXCEPTIONS=1`. Raw JSON stays in [approved files](JSON_BOUNDARY_POLICY.md) | Checked readers, `JsonDecoder` and `json_access` return failures. Unchecked access is fatal |
| sol2 | 3.5.0, `cmake/NovelTeaLua.cmake` | Header only, with `SOL_NO_EXCEPTIONS=1` and `SOL_NO_RTTI=1` | Lua syntax, conversion, binding and coroutine failures use protected results |
| Lua | 5.5.0, `cmake/NovelTeaLua.cmake` | C. No C++ wrapper library is linked | Script failures are protected Lua errors. A panic is fatal |
| RmlUi Core, Lua, Debugger | Patched `Cruel/RmlUi` commit, `cmake/NovelTeaRmlUi.cmake` | The same patched source on every platform, never from vcpkg. The whole family and every consumer define `RMLUI_CUSTOM_RTTI` and `ITLIB_FLAT_MAP_NO_THROW`. An installed desktop package must report the exact patch revision | Invalid resources use return values and logging. A failed checked cast returns null |
| rmlui-bgfx | Pinned commit in `CMakeLists.txt`, or a local checkout | Built from source with the RmlUi definitions above | Renderer and resource failures are returned or logged |
| bgfx, bx, bimg | `cmake/NovelTeaBgfxVersion.cmake`. An installed package is used only if fetching is turned off | Built without exceptions and RTTI | NovelTea handles shader, texture and asset failures before they reach bgfx's fatal callbacks |
| Ozz Animation | 0.17.0, `cmake/NovelTeaOzz.cmake` | Explicit source lists under the runtime policy. The offline builder is host only. On by default with Model support | Prepared Model framing and inner archives are checked before Ozz reads them |
| Twink | v0.2.2 commit in `CMakeLists.txt` | Built from source. The engine links `twink::evaluation`; the domain links `twink::math` and `twink::evaluation`. Full playback is not linked | Invalid tracks and durations return typed errors. Invalid solver state resets to neutral |
| fast_float | 8.2.8, `cmake/NovelTeaFastFloat.cmake` | Header only | Parsing returns an error code |
| xxHash | 0.8.4, `cmake/NovelTeaXxhash.cmake` | One C header, inlined. It fingerprints bytes and is not a security check | None: callers pass valid spans |
| Dear ImGui | 1.92.8, `engine/CMakeLists.txt` on Web and Android | Developer tools only | Not used as a boundary for authored data |
| HarfBuzz | 14.2.1, `cmake/NovelTeaText.cmake` | Built without exceptions and RTTI | Shaping returns status or an empty result |
| SDL3 | 3.4.10 on desktop, the Emscripten port on Web, the pinned AAR on Android | C | NovelTea checks API results |
| miniaudio | 0.11.25, `cmake/NovelTeaAudio.cmake` | C | `ma_result` |
| FreeType | 2.14.3, `cmake/NovelTeaText.cmake` | C | `FT_Error` |
| SheenBidi | 3.0.0, `cmake/NovelTeaText.cmake` | C | The adapter handles invalid text |
| libunibreak | 7.0, `cmake/NovelTeaText.cmake` | C | None: finding breaks cannot fail |
| miniz | 3.1.1, `CMakeLists.txt` | C. Every binary uses [one copy](MODULE_BOUNDARY_POLICY.md#one-copy-of-miniz) | Package errors become diagnostics |
| libpng, zlib | 1.6.58, `CMakeLists.txt` | C. Linked privately by the engine | Each screenshot contains libpng's `setjmp` handling and reports `screenshot.encode_failed` |
| libwebm | 1.0.0.32, `cmake/NovelTeaVideo.cmake` | Only `mkvparser.cc` is built, under the runtime policy. Not on Web | Malformed video becomes an `assets.native_video.*` diagnostic |
| libvpx | 1.16.0, vcpkg on desktop, `cmake/NovelTeaAndroidVpx.cmake` on Android | C and assembly. Not on Web | `vpx_codec_err_t` |

No FFmpeg or libav library may enter a player.

## Platform build policy

- Source-built C++ dependencies get `-fno-exceptions -fno-rtti`, or `/EHs-c- /GR-` and
  `_HAS_EXCEPTIONS=0` with MSVC. `noveltea_apply_runtime_dependency_policy()` does this.
- Desktop vcpkg libraries use the NovelTea triplets in `cmake/vcpkg-triplets/`, which carry the same flags.
  Never link an ordinary host triplet into a player.
- Players and authoring tools use separate Linux and macOS triplets, so that the tools' needs do not raise
  the oldest system a player supports. The limits are in [player templates](../build/PLAYER_TEMPLATES.md).
- The Windows CLI is a separate GNU build and uses the `x64-mingw-static-noveltea` triplet.
- Web and Android build their C++ dependencies from source.

## Electron editor native-module boundary

Native Node modules that only the Electron editor loads, such as `sharp` and `node-pty`, are not linked into
the engine, a player or a player template. The admission gate does not apply to them. They must pass the
packaging checks in [editor build and distribution](../editor/BUILD_AND_DISTRIBUTION.md) instead.

If such a module is linked into a NovelTea C++ target, or copied into a player or template, the full gate
applies before it ships.

## Host-tool exemption

A native build or authoring tool may use exceptions or compiler RTTI only when all of these are true:

- it runs on the build host or the author's computer, and the runtime never loads it
- it comes from the host dependency graph or an explicitly given path
- none of its C++ objects or transitive archives appear in a shipped player's link command
- it is not copied into desktop, Web, Android or editor-export player templates
- the exemption and its boundary are listed here

A tool that becomes linked into the runtime loses the exemption at once and needs full admission.

| Exempt code | Third-party code | Boundary |
| --- | --- | --- |
| Shader compiler in the `noveltea` CLI | bgfx shaderc with glslang and SPIRV-Cross | Built from the pinned bgfx source. vcpkg `bgfx[tools]` stays off, and no separate `shaderc` is shipped |
| `tools/project_authoring/` | jsoncons with exceptions, libfyaml; standalone builds also compile libunibreak and fast_float for the shared ActiveText sources | The folder refuses to cross-compile. These targets rename the `jsoncons` namespace to `noveltea_authoring_jsoncons`, so that throwing and non-throwing templates cannot be merged by the linker. No private DOM type crosses the string and typed-result API |
| `noveltea_model_preparation` | cgltf 1.15 | Host only. Players read the Prepared Model format instead |
| `noveltea-native-cli` | utf8proc 2.12.0 (`cmake/NovelTeaUtf8proc.cmake`) | Pure C (MIT), host CLI only. Used for Unicode case folding and normalization in review output-folder collision preflight |
| `noveltea_narrative` (`tools/narrative/`) | libfyaml, the shared non-throwing jsoncons setup | Linked only into the CLI. Expected failures are caught and returned as diagnostics |
| `noveltea_cli_windows_pe` | LIEF, PE support only | Linked only into the CLI, to edit exported Windows programs |

The exemption never allows engine runtime code to use these tools' DOM or exception handling.

## Verification

`cxx-policy` runs these checks:

- **`cxx-dependency-policy`** reads the compile database. It requires the policy flags on every recognized
  source-built dependency, and the RmlUi definitions on RmlUi and `rmlui-bgfx`. On Linux it also checks the
  player's link command for host tools, ordinary triplets and vcpkg RmlUi archives.
- **`cxx-runtime-policy`** looks for exceptions, RTTI and throwing library calls in NovelTea's own code.
  Fix a failure instead of raising a limit in `cmake/cxx-policy-allowlist.txt`.
- **[Module](MODULE_BOUNDARY_POLICY.md), [JSON](JSON_BOUNDARY_POLICY.md) and
  [schema version](SCHEMA_VERSION_POLICY.md) checks.**

A new source-built C++ dependency must be added to `cmake/VerifyDependencyCompilerPolicy.cmake`, or its
objects are not checked. The configure report `reports/rmlui-dependency.txt` in the build folder names the
RmlUi source and patches that were used.

Admission measurements for the current dependencies are in the
[archived evidence](../archive/reports/CXX_RUNTIME_DEPENDENCY_EVIDENCE.md).

<!-- not-in-repo: mkvparser.cc -->
