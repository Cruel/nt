# Authoring Dependency Graph

Reference for the [native authoring guide](../../architecture/AUTHORING_COMPILER.md): how NovelTea knows which
records and source files refer to each other. Validation uses it to decide what to check again, previews to decide
what to refresh, and the editor for Find Usages, rename and deletion.

There is one graph. C++ builds it from the open `ProjectSession`; the editor only filters and displays the
result. It is never saved.

## Main files

| File | Purpose |
| --- | --- |
| `tools/project_authoring/semantic_graph.cpp` | Nodes, edges, roles, facets, updates after an edit |
| `tools/project_authoring/source_analysis.cpp` | Finds references in Lua, RML and RCSS |
| `tools/project_authoring/room_session.cpp` | Uses the edges to choose which records to validate again |
| `editor/src/main/services/native-authoring-worker-contract.ts` | `nativeSemanticGraphSchema`, the graph sent to the editor |

In `editor/src/renderer/project/`:

| File | Purpose |
| --- | --- |
| `native-authoring-graph-runtime.ts` | Keeps the graph for the current session and revision |
| `native-authoring-graph-projection.ts`, `native-authoring-graph-delta.ts` | Indexes, and applying a change to them |
| `authoring-dependency-graph-runtime.ts` | The hook that components use |
| `authoring-graph-consumers.ts` | Usages, and the check before a rename or deletion |
| `native-rename-references.ts` | Changes the references in other records after a rename |
| `authoring-repair.ts` | The plan that repairs references when a record is deleted |

The editor's rename is `entityRenameIdCommand` in `editor/src/renderer/commands/builtin-commands.ts`. The CLI has its
own, in `tools/editor_tool/tooling_native_project_entity.cpp`.

The worker and IPC path is in [Native authoring worker](NATIVE_AUTHORING_WORKER.md#reference-graph).

## Nodes, edges and facets

A node is a record, an item nested in a record such as a Room placement or exit, a Trait definition, a Project
setting, or a localized Message in one locale.

An edge goes from the place that holds the reference to its target. It has:

- **A role**, such as `room-background` or `stage-mount`. `reference_role()` derives it from the path and the
  target. Test steps, Messages and source references get theirs in the code that finds them.
- **Facets**, which say what the edge matters for: `reference-integrity`, `tooling-reference`, `validation`,
  `resource`, `preview-visual`, `preview-ui` and `runtime-only`.
- **Target impact paths**: the fields of the target that the source really uses. `impact_paths()` selects them by
  role.

A reference to a missing target keeps its edge, so creating or restoring the target finds everything that
waited for it.

An edge that needs only the *existence* of its target uses the path `/@identity`. A Room exit, for example, must be
checked when the other Room is renamed or removed, but not when its background changes. Paths are compared segment
by segment, never as string prefixes.

## References in Lua, RML and RCSS

`source_analysis.cpp` reads source text without running it. Each match has one of these classes:

| Class | Meaning |
| --- | --- |
| `exact-rewriteable` | A known API with a plain literal, in a file that has one owner |
| `exact-manual` | A known API, but the text is not safe to rewrite |
| `possible-lexical` | A string that only looks like an ID |

The class describes the evidence. It does not allow a write: the editor currently rewrites neither kind of exact
reference. A rename asks for confirmation instead, and an ordinary deletion is blocked. A possible match is
only a warning.

`noveltea entity rename` differs: it rewrites known Lua calls with a plain quoted ID, and stops if a known call
needs a manual change. It also stops at a possible match, unless `--allow-possible-source-references` is given.

- Only a recognizer for a specific API may create an exact reference. Never promote a matching string, a comment or
  a computed expression.
- The known Lua calls are listed at the end of `analyze_lua()`, each as a `recognize()` call. They include `import`,
  the `noveltea.project` lookups for Rooms, Characters and Interactables, cursor selection and Stage mounts. To
  support another function, add it there and to `native_authoring_source_analysis`.
- Links from a file to a script, stylesheet, template or module mark a resource and preview dependency. They do not
  have the `validation` facet: changing the linked file does not recheck the record that links to it.
- A stylesheet link that cannot be resolved gives the warning `authoring.rml.external_stylesheet_unresolved`.

`additionalDependencies` in a record declares what a computed Lua lookup needs. It creates an explicit edge.
`editor/src/shared/project-schema/authoring-lua-source-registry.ts` lists the places that support it.

## Which records are checked again

`semantic_graph_record_dependencies()` gives the validator the same typed edges. After an edit, the session compares
both the old and the new edges with the changed paths, and rechecks the consumers and what depends on them. It never
searches records for matching ID strings.

Some inputs affect too much for single edges. The reason appears in `semanticFallbackReasons`:

| Reason | Rechecked |
| --- | --- |
| `manifest-global-input` | All records, when `project.yaml` changes more than the name, author or description |
| `trait-schema-global-input` | All records, when Traits change |
| `test-identity-inventory` | All Tests, when a record that a Test can name is added or removed |
| `source-authority-uncertain` | Everything whose source is no longer proved |

These reasons describe work. They are not Project diagnostics and must not be used as cache keys.

## Updates

The session keeps the graph with a generation number that is separate from the working revision. An edit replaces
the contributions of the affected records and files. An uncertain source state causes a full rebuild.
Both must give the same graph.

`semanticGraph` takes the generation the caller already has and replies `unchanged`, `delta` or `full`. Only the
latest change is kept as a delta, so an older base gets a full graph. The renderer must apply a delta only to the
exact base it names. A stale revision or lost source proof gets no graph.

A changed file does not always change the Project revision. The preview coordinator therefore also compares source
revisions with the graph it last applied, and refreshes only the previews that depend on the changed file. If the
owner of a change is unknown, it refreshes conservatively.

## Rename, delete and repair

- Renames and deletions need the current, complete graph. When the author clicks Delete, the graph is queried again,
  and a changed result needs a new confirmation. The exceptions for incomplete records are in
  [the worker reference](NATIVE_AUTHORING_WORKER.md#reference-graph).
- A repair needs a role with a known way to write the value. Without one it is `blocked`. Never guess the
  format of a reference.
- An `[icon=...]` in localized text is a reference to an Asset, in every locale and variant. Renaming the Asset
  updates it, and deleting the Asset is blocked unless forced. Icons are not removed from the author's text.
- A repair plan is one transaction and one Undo step. It is applied completely or not at all.
- Removing a Room placement never changes the Location of a Character or Interactable.

## Adding a reference field

1. Use the shared reference schema in `editor/src/shared/project-schema/`, so the value is stored as `$ref`. `walk()`
   in `semantic_graph.cpp` finds it.
2. If its use differs from a plain reference, add a role in `reference_role()`, its facets in `Builder`, and the
   fields it reads in `impact_paths()`.
3. If deletion can repair it, set the repair where `Builder` adds the edge, and turn it into a patch for the new
   role in `authoring-repair.ts`.
4. Update the reviewed field list in `authoring-graph-field-metadata-review.ts`. A new or changed schema field
   fails `authoring-graph-field-metadata.test.ts` until its effect and the fingerprint are updated. Then run
   `node editor/scripts/generate-authoring-graph-field-metadata.mjs`.
5. A reference that is stored as plain text, such as an ID in a Test, needs its own code in `semantic_graph.cpp`.

## Testing

- `native_authoring_semantic_graph`, `native_authoring_source_analysis`,
  `native_authoring_typed_reference_invalidation` and `native_authoring_dependency_mutation_graph` (CTest). They
  compare an updated graph with a new one.
- `native-graph-delta-projection.test.ts`, `native-renderer-graph-runtime.test.ts` and
  `native-semantic-graph-queries.test.ts` in `editor/src/renderer/test/`.
- `NOVELTEA_RENDERER_GRAPH_BENCHMARK=1` adds timings to the first of these. They are for comparison only.
