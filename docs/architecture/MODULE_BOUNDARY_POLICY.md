# Module Boundary Policy

## Purpose

The module boundary policy makes the six production-library dependency directions executable. It
first requires every C/C++ file under `engine/include` and `engine/src` to have exactly one owner in
the six-target classification, then checks that production set and source-owned CMake files without
traversing generated or build trees.

Run the checker through the normal build target:

```sh
cmake --build --preset linux-debug --target module-boundary-policy
cmake --build --preset web-debug --target module-boundary-policy
```

The aggregate `cxx-policy` target also depends on `module-boundary-policy`, so the Linux and Web
policy jobs execute it automatically.

## Allowed Production Graph

The checker uses `cmake/NovelTeaModuleFileClassification.cmake` as the exact production file set and
enforces these direct dependency directions:

- `noveltea_domain` depends only on itself among NovelTea modules;
- `noveltea_content` may depend on domain;
- `noveltea_runtime` may depend on domain and content;
- `noveltea_presentation` may depend on domain and runtime;
- `noveltea_script_lua` may depend on domain and runtime;
- `noveltea_engine` may depend on every lower production module.

The same direction applies to resolved NovelTea include directives and explicit CMake target edges.
Lower modules may not acquire host/backend dependencies indirectly through a source include. Content
may include jsoncons and miniz headers and link their approved private compile targets.
`script_lua` may include and link Lua/sol2. Domain, runtime, and presentation do not admit those or
SDL, bgfx/bimg/bx, RmlUi, ImGui, miniaudio, or text-backend includes. Engine owns those backend
families and full Twink.

The domain library has two permanent private exceptions in this graph. Neither is a file-level allowlist
entry, and no other lower library gets them:

- **Twink:** exactly `twink::math` and `twink::evaluation`, decided in
  [ADR 0005](../adr/0005-declarative-motion-and-composition-contracts.md). Domain files under `engine/src/`
  may include `twink/math.hpp`, `twink/evaluation.hpp` and headers directly under those two folders.
  Internal and legacy headers, playback headers, `twink/twink.hpp` and `twink::twink` stay forbidden.
- **fast_float:** `FastFloat::fast_float`, to read numbers.

Both must be `PRIVATE`, and public domain headers must not expose their types.

The scanner parses exact include directives and `target_link_libraries` command arguments. It does
not use unrestricted source-substring searches, and it only visits classified production files plus
source CMake files under the root, `engine`, `apps`, `tools`, and `tests` trees. `build/`, generated
trees, dependency checkouts, and reference trees are outside its scan set. Lower-module link commands
must name dependencies explicitly; variable or generator-expression edges are rejected because they
would hide the graph from source policy validation.

## Public headers

A backend, JSON, Lua or adapter dependency stays `PRIVATE`. CMake then passes it on for linking only, without
its include folders or types. `public-header-probes` (`cmake/NovelTeaPublicHeaderProbes.cmake`) proves this by
compiling each library's public headers without them, and a program that includes only `noveltea/engine.hpp`.

JSON codec and adapter headers are deliberate boundaries. A caller that uses one declares JSON itself; see the
[JSON boundary policy](JSON_BOUNDARY_POLICY.md).

## One copy of miniz

Every binary must contain exactly one miniz. The root `CMakeLists.txt` creates `miniz::miniz` before bgfx,
and `cmake/patch-bgfx-miniz.cmake` makes bimg link that target instead of TinyEXR's own copy. Never compile a
vendored copy or link a second archive, in the engine, a player, a shared library or a test that links the
engine.

`noveltea_content` links `miniz::miniz` privately, so its users get it without naming it.
`noveltea_content_tests` also names it, because it calls miniz itself and has no bimg.

## Exceptions

The authoritative allowlist is `cmake/module-boundary-allowlist.txt`. No exceptions are currently
approved. Each future entry must have exactly seven pipe-separated fields:

```text
kind|source|dependency|owner|rationale|removal_condition|documentation
```

`kind` is `include` or `target-edge`. Include sources are exact classified repository paths and the
dependency is the exact include token. Target-edge sources and dependencies are exact target names.
Wildcards, absolute paths, and parent traversal are forbidden. The documentation field must be an
exact path under `docs/`, and that document must contain the exact
`kind|source|dependency` key. The checker rejects duplicate entries, entries that no longer suppress
a live violation, missing documentation, and entries whose source is not part of the production
classification.

`cmake/VerifyModuleBoundaryPolicyChecker.cmake` supplies positive fixtures for the approved graph,
private pure Twink components, fast_float, build-tree exclusion, and exact documented exceptions. Its negative
fixtures cover Twink public-header leakage, playback and full targets/headers, forbidden module
and backend includes, forbidden target edges, hidden dynamic edges, unclassified production files,
malformed/wildcard/duplicate/stale allowlist entries, and undocumented exceptions.

<!-- not-in-repo: twink/math.hpp -->
<!-- not-in-repo: twink/evaluation.hpp -->
<!-- not-in-repo: twink/twink.hpp -->
