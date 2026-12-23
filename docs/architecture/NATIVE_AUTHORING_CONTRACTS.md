# Native Authoring Contracts

<!-- not-in-repo: operations.hpp tools/project_authoring/generated build/native-schema/generated -->

Reference for the [native authoring guide](AUTHORING_COMPILER.md): how Project schemas reach C++, how YAML is
read and written, and what proves that a source file has not changed.

This code is the production path for the CLI, the daemon and the editor. It is host-only: it is never built for
Web or Android, and never linked into a player or an export template.

## Schemas

The Zod schemas in `editor/src/shared/project-schema/` declare the shape of a Project: fields, defaults and local
checks. C++ does not repeat them. `editor/scripts/generate-native-schema.mjs` turns them into data that is
embedded in the native library:

| Output | Content |
| --- | --- |
| `contracts.json` | Nodes, check order, defaults, fields that YAML may omit, Material preset roles |
| `operations.hpp` | IDs of the named native operations |
| `runtime-user-settings.schema.json` | Wire schema of the runtime user settings |

- `editor/scripts/native-schema/sources.ts` lists the schemas that are exported.
- CMake generates the files while configuring, into `tools/project_authoring/generated/` in the build folder, and
  configures again when a schema changes. This needs Node and the installed pnpm packages. Compiling does not.
- A container without Node can use files prepared elsewhere with `-DNOVELTEA_NATIVE_SCHEMA_PREGENERATED=ON`.
- The outputs are build products. Do not commit them or give them their own version.
- The generator is written for one exact Zod version. Changing it stops generation until the visitor in
  `editor/scripts/native-schema/generate.ts` has been reviewed.

### Checks that JSON Schema cannot express

Trimming, UTF-16 length, uniqueness and similar rules are **named operations**. The catalogue is
`native-schema-operations.ts`; the C++ implementations are in `contracts.cpp`.

- Attach the operation to the exact Zod check with `nativeOperation` or `nativeCheck`. Generation fails for an
  unregistered transform or refinement, for `z.coerce`, and for a default that is not plain JSON.
- Registering an operation does not implement it. Before validating, C++ walks every branch the schema can reach.
  A missing implementation gives `contract.unsupported_operation`, even if the value does not use that branch.
- String length counts UTF-16 units, as JavaScript does, not Unicode characters.

### Validation

`contracts.cpp` picks the branch of a union from its `kind` (and `mode`) before checking fields, so an error names
the nested field and not the whole union. A missing value is not the same as `null`. Unknown fields are errors.
Validation never changes the source.

Checks that need several records are in the `*_semantics.cpp` files. The complete list of stages and codes is in the
[diagnostic matrix](../editor/project/PROJECT_VALIDATION_DIAGNOSTIC_MATRIX.md).

`contracts.hpp` exchanges text and typed diagnostics, not JSON library types. The library may use C++
exceptions internally, but must catch them at its public functions.

## YAML sources

`yaml_codec.cpp` reads one restricted YAML document and keeps its bytes, the location of each value and its
comments. Omitted fields stay omitted. Defaults and short forms, such as a bare record ID, are expanded later from
the generated contracts.

- An edit replaces only the affected text. The result is parsed again, and must contain exactly the requested value
  and unchanged neighbours.
- A field set to its default is left out of the file, unless it has a comment and the caller chose to keep it.
- An edit that could lose a comment or needs an unsafe rewrite is refused. Do not fall back to writing the whole
  file again.
- Decoded YAML is cached by exact bytes, up to 16 MiB. The cache only saves parsing. It never proves that a file is
  current.

`yaml_transaction.cpp` is the only writer:

- `prepare` compares the files on disk with the bytes the edit was made against. A separate change in the same
  file is merged; an overlapping one is a conflict. The result lists the comments that would be lost.
- `commit` refuses a stale approval and checks the files again. It writes a journal in
  `.noveltea/transactions/`, so a group of files is saved completely or restored.
- One existing record can be saved without a journal, by replacing the file atomically.
- Another active writer gives `WORKSPACE_BUSY`. A lock is taken over only when its owner is certainly dead.
- Recovery takes the lock first, and checks every file before it restores or finishes anything. An unreadable
  journal or an unknown file version is left in place for a person to resolve.

What a Save contains is described in
[Save units and recovery](../editor/project/PROJECT_SAVE_UNITS_AND_RECOVERY.md).

## Source revisions

`SourceAuthority` (`source_authority.cpp`) knows which files belong to a Project and whether they changed. Each
session has its own. It covers the authored source folders and the exact files that Assets and notices refer to,
not everything in the Project folder.

A revision is `xxh3-128:` with 32 lowercase hexadecimal digits, or `absent` for a file that does not exist. Anything
else is invalid. These are the accepted decisions:

1. **XXH3 identifies local sources only.** It protects against accidents, not attackers. Packages, exports,
   downloads and runtime integrity keep SHA-256.
2. **A healthy watcher is trusted.** An unreported file keeps its earlier bytes, revision and parsed form. A
   reported file is read again, even if its size and time are the same. An unreported change with the same size
   and time can therefore be missed until the next full scan. This was accepted on purpose.
3. **Links may stay inside the Project, never leave it.** A path that escapes the Project root is a security error
   that stops the whole operation, not a diagnostic on one record.
4. **The file list is kept between requests.** Watcher events update it. A new session, an overflow, a replaced
   folder or a system resume causes a full scan.

`fence()` asks whether an observed generation is still current without reading files. Call it, or observe
again, before publishing anything derived from sources. After losing coverage, the session cannot call an old
snapshot current, even if the files look the same.

A malformed record is reported for its own file and does not hide the state of the others. The result is then
`scoped_authority`, which allows repair and unrelated saves, but never compiling or running the Project. If the
owner of a problem cannot be determined, all writes are refused.

### Adding a kind of source file

1. Add the folder or file to the discovery in `source_authority.cpp`, so a session notices changes.
2. In `tools/editor_tool/`, add it to the `discoveryScopes` in `native_cli_daemon.cpp` and to the runtime inputs in
   `native_cli.cpp` (search for `"scripts"`). Without these, the daemon and the runtime cache can return old results.
3. Let `ProjectSession` read it and report errors at its path.
4. Add its revision to every saved result that depends on it, including the clean validation cache.
5. For Project copies, update `tooling_native_project_bundle.cpp`. For unsaved text in the editor, update
   `working-source-contract.ts` in `editor/src/shared/project-workspace/`.
6. Describe it in the [workspace format](../editor/project/PROJECT_WORKSPACE_FORMAT.md).
7. Test adding, changing, removing and restoring a file, with a running daemon and with `--no-daemon`.

## Proofs

These proofs are independent. One never stands in for another:

| Proof | Covers |
| --- | --- |
| Source generation | Text sources and which files exist |
| Asset | The bytes of a binary Asset |
| Stage inputs | What one stage read: fonts, workflows, notices, Material text |
| Shader output | Compiled files and included engine files, by SHA-256 |
| Publication | That the generation is still current when the result is written |

- Losing the watcher cancels the proofs that depended on it. Loading a saved cache does not bring them back.
- A saved stage result keeps the revision of each file it read. Compare it with the files. Never relabel
  it with the revision of the new generation.
- If a check of a changed file fails, that file has no current proof.
- A new or removed workflow, notice or Material cancels the results that depend on the list of those files.
- An old cache shape or key is discarded, never read or converted.
- An edit without effect on content still creates a new source revision and keeps its diagnostics.

When a result may be reused is described in
[Reusing validation](../editor/CLI_DAEMON.md#reusing-validation), and which records an edit affects in the
[dependency graph](../editor/project/AUTHORING_DEPENDENCY_GRAPH.md). `semanticFallbackReasons` in the validation work
report says why a session had to start again.

## Testing

The CTest cases are named `native_authoring_*` and run in the normal host build. For a change here, start with:

| Change | Tests |
| --- | --- |
| Schema or operation | `native_authoring_contracts`, `native_authoring_flow_operations` |
| YAML | `native_authoring_yaml`, `native_authoring_yaml_transaction` |
| Sources and caches | `native_authoring_source_*`, `native_authoring_clean_cache_*` |

`node editor/scripts/generate-native-schema.mjs` followed by the same command with `--check` shows that generation
is reproducible. It writes to `build/native-schema/generated/`.

The editor tests `native-schema-parity`, `native-yaml-parity`, `native-room-session-parity` and
`native-room-map-parity` compare Zod with C++. They are skipped unless `NOVELTEA_SCHEMA_CERTIFY`,
`NOVELTEA_YAML_CERTIFY`, `NOVELTEA_ROOM_SESSION_CERTIFY` or `NOVELTEA_ROOM_MAP_CERTIFY` names the matching
`noveltea-*-certify` program. The `native-authoring` jobs in `.github/workflows/build.yml` show the full commands.
