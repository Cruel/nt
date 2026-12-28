# JSON Boundary Policy

JSON is an external serialization format, never runtime or domain state. The typed runtime receives
validated values from named codec and adapter interfaces; it must not retain a JSON DOM or replace a
typed concept with a JSON-shaped string, wrapper, property bag, or opaque payload. Compiled Project,
package, and save codecs may expose serialized-text entry points so callers do not need to construct a
JSON DOM; this also leaves those artifact interfaces free to gain non-JSON wire-format adapters later.

## Approved boundaries

`cmake/CheckJsonBoundaryPolicy.cmake` holds the exact list of files that may name jsoncons. This section says
what may be on it. A library that already links jsoncons gives a new file no right to use it: add the file to the
list, or it fails the check. A new codec needs an entry for its header and one for its `.cpp`.

### Shipped code

Only codec and adapter headers may name `jsoncons::json` or `jsoncons::ojson`:

- `engine/include/noveltea/core/*_codec.hpp`, `engine/include/noveltea/render/material_codec.hpp` and the
  internal compiled-project and save codec headers
- `engine/include/noveltea/core/json_access.hpp`, the checked, non-throwing access that implementations use
- `engine/include/noveltea/core/editor_protocol.hpp`, `editor_runtime_protocol.hpp` and `package_export.hpp`,
  for external protocols
- `engine/include/noveltea/core/shader_binary_integrity.hpp`, for shader package metadata

Their `.cpp` files may use JSON locally. `engine/src/core/editor_playback_expectations.cpp` is also an editor
protocol adapter: it reads expectations and writes reports without adding JSON to runtime state.

Every other header and API may not include a JSON library, name a JSON type, define `to_json` or `from_json`, or
use a serialization macro. nlohmann JSON is forbidden, and so are the wrapper names `JsonValue`, `JsonObject`,
`SerializedPayload`, `JsonPayload` and `JsonWrapper`.

### Native tools

These run on the author's computer and never ship in a player. JSON ends at the process, FFI, IPC or HTTP
boundary, and typed engine interfaces do not keep it.

- **CLI and daemon adapters** in `tools/editor_tool/` are listed one by one, headers included. The checker refuses
  an unlisted `native_cli_*` or `native_runtime_*` file.
- **`tools/project_authoring/`** may use JSON in the `.cpp` and `.hpp` files directly in that folder, because it
  edits a checked JSON Project tree. The compiler and runtime artifact code belongs there for the same reason, and
  not beside the CLI. Nested folders are not approved.
- **`tools/editor_tool/tooling_native_project_*`** are the CLI's adapters to that code.
- **`tools/narrative/`**: only the sources in `cmake/NovelTeaHostNarrativeSources.cmake` and the headers in the
  checker's list. Only the CLI uses them. See [Narrative CLI](../editor/NARRATIVE_CLI.md).
- Benchmarks, the preview page's bridge and test programs are also listed individually.

These approvals do not extend to other editor or engine code. JSON types must not leave them for engine, runtime
or player code, or for generated structural types.

## Shared decoding

`engine/src/core/json_decoder.hpp` holds the mechanics: checked members, scalars, objects and arrays, JSON
pointers and collected diagnostics. Each codec keeps its own schema, version and linking rules, and returns a
typed result. Do not turn the decoder into a general serialization layer.

Small policies that several codecs share have their own private helper, such as `motion_policy_codec.hpp`,
`audio_filter_codec.hpp`, `audio_loop_codec.hpp` and `material_parameter_lut_json.hpp`. The runtime receives only the typed value.

`RunningGameLoadInput` holds an already decoded `LoadedCompiledPackage`, so runtime construction cannot fall back
to JSON.

Runtime-wide textual bans on common method names are not JSON safety mechanisms. In particular,
ordinary `value()` methods are permitted. JSON safety is enforced by keeping raw library types inside
approved codec/adapter paths and by using the audited checked-access module there.

`noveltea_jsoncons` must be a private dependency of the target that compiles the boundary;
it must not be linked with `PUBLIC` or `INTERFACE` visibility. This target fixes the shared
nonthrowing configuration for both runtime and host codecs. The existing schema/YAML/session
implementation and its private certifications alone may link `noveltea_authoring_jsoncons`
privately. It uses the same pinned headers in a separate C++ namespace to preserve exception-based
authoring recovery without conflicting inline definitions in the native CLI. Only strings and
typed results cross that authoring API; the private namespace must not reach runtime or shared
codec consumers.

## Parser behavior

- Object keys must be unique in any JSON that both C++ and JavaScript read. The jsoncons DOM keeps the first of
  two equal keys and `JSON.parse` keeps the last. Data Asset ingestion and authored YAML reject duplicates.
- Checked native decoding rejects a number too small for a double, such as `1e-999`, as well as overflow and
  nonfinite values. `tests/core/json_access_tests.cpp` covers this.
- Pass a const reference to `merge_or_update`, even for a temporary object. In the pinned jsoncons version the
  overload that takes an rvalue can lose a new member.

## Verification and exceptions

Run the policy directly with:

```sh
cmake --build --preset linux-debug --target json-boundary-policy
```

It is also part of `cxx-policy`, which is required by Linux and Web builds and checked directly in
the standalone and Android CI policy jobs. The checker runs focused positive/negative fixtures in
addition to the repository audit.

`cmake/json-boundary-allowlist.txt` is intentionally empty when every boundary uses an approved path.
An exception is allowed only for an external boundary that cannot be placed there. Each exact,
repository-relative entry has six pipe-separated fields:

```text
path|exact matched construct|owning subsystem or target|boundary category|rationale|removal condition
```

The category must be `external-boundary-codec`, `package-manifest-codec`, or
`editor-tool-protocol-adapter`. The checker rejects malformed, duplicate, wildcard, stale, or
path-only entries. The removal condition must be objective, or exactly `permanent external boundary`.
Move a proposed boundary into a named codec/adapter first; do not use an allowlist entry to defer
that extraction.

If the policy fails, move the JSON usage to the owning boundary or replace the leaked declaration
with its typed value. Do not silence a failure with a generic JSON wrapper or raw serialized text.
