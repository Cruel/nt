# File-first authoring workflow

Use this page for coding-agent operating procedure. Domain meaning belongs in `guides/`; exact
serialized structure and non-obvious schema semantics belong in the generated `reference/` pages.

## Inspect before editing

Start from the installed contract, not assumptions:

1. Read the relevant guide under `guides/`.
2. Read the matching generated reference page.
3. Inspect nearby project records for local conventions and existing IDs/references.
4. For a new top-level record, use `noveltea entity create <collection> <id>` when practical and edit
   the initialized result.

Raw JSON Schema under `.noveltea/agent/schemas/` is an exhaustive fallback. It is not the preferred
way to learn NovelTea semantics when the compact reference already explains them.

## Edit authored source, not generated state

The project root contains `project.yaml`. Editable source lives in the Project workspace:
`project.yaml`, `traits.yaml`, `typography.yaml`, `editor.yaml`, `i18n/`, `records/`, `scripts/`,
`shaders/`, and `assets/`.
Do not author against generated `.noveltea/` state. When an editor diagnostic
explicitly identifies unsaved working source, the editable exception is
`.noveltea/editor/working/files/<same-project-relative-path>`; inspect
`.noveltea/editor/working/manifest.json` for the projected dirty-owner inventory,
but never modify the manifest, `baselines/`, `state.json` or
`native-dirty-state.json`. A working-file edit does not Save tracked Project YAML.
Validate unsaved repairs with `noveltea validate --working --json`, even after
closing the editor. This composes working files over unchanged saved Project sources without
modifying either. Ordinary `validate` checks saved sources only. Report incomplete, stale,
conflicted or unrepresentable pending working state instead of editing recovery internals.

Stable top-level record IDs determine canonical record paths. Non-Layout records use
`records/<collection>/<id>.yaml`; Layouts use `records/layouts/<id>/layout.yaml` plus their admitted
companion source files. Do not rename a file independently of its record identity.

Script Module project-file paths stay under `scripts/` and must retain one canonical owner. Do not
use absolute paths, parent traversal, or symlink escapes. Tracked structured source uses `.yaml`, including `i18n/*.yaml` and locale chunks.
Retain existing comments and field presence; avoid unrelated formatting churn.
Git is optional. Before a broad or uncertain edit, preserve the original affected sources in a
temporary backup outside the Project (or use existing version control). Compare the resulting
changes against that baseline; preserve unrelated user edits.

Structured YAML uses the restricted source dialect: one mapping root, string mapping keys,
no anchors, aliases, merge keys, tags, duplicate keys, directives, or multi-document streams.
Quote ambiguous scalar strings such as `yes` and `no`. Comments belong only to tracked source,
not to the effective Project record; keep them when still relevant. To inspect values after
source defaults have been applied, use `noveltea entity inspect <collection> <id> --json`
(`--provenance` shows explicit and defaulted values) instead
of guessing from the sparse YAML alone.

## Direct edits versus semantic CLI operations

Ordinary field changes are direct source edits. Do not invent field-level setter commands.

Use the CLI when the operation needs canonical initialization, whole-project reference knowledge,
transactions, external tooling, or execution. Key commands:

- **Workspace recovery:** `noveltea repair project [<dir>]` (`--confirm-weak` only for a lone weak
  manifest) restores `.noveltea/agent/`, the managed `AGENTS.md` block, and a missing `.gitignore`
  without modifying authored source.
- **Voice timing:** `noveltea speech generate|generate-visemes|export|import|validate`. Add `--dry-run` to
  preview. Regeneration keeps locked markers. `--replace` permits a result that loses a track or a locked marker.
- **Asset/Model/Stage authoring:** `noveltea asset import`, `noveltea asset audit`,
  `noveltea asset inspect <id>` (scenes, skins, morphs, clips, bindings, VRM meta),
  `noveltea stage import-gltf <asset-id> <stage-id>`, `noveltea media-tool check` (FFmpeg check).
- **Entity/reference transactions:** `entity create/inspect/rename/delete`, `usages`.
- **Localization & shaders:** `localization sync/reconcile/view/accept/review`, `shaders compile`.
- **Static rendering & verification:** `noveltea render status --json`, then `render model <asset-id>`,
  `render character <id>` (`--profile`, `--pose`, `--expression`, `--appearance`, `--framing full|head`),
  `render material <id>` (`--shape cube|plane`, `--prewarm <0..240>` steps), `render stage|room|composition|animation|layout|text-style`.
  Humanoid overrides on `render model|character|stage`: `--vrma <asset-id>[:<clip>]`,
  `--gaze-target <none|camera|world:x,y,z|node:path|anchor:id>`, and `--target-node <path>` (stage only).
- **Continuous Capture & Avatar Review:** `noveltea capture model <asset-or-path> --output-dir <folder>`
  records evenly timed PNGs, `capture.json`, and optional `poses.jsonl` (`--dump-pose`); passing `--video`
  encodes VP9 `capture.webm` directly and skips PNG frames unless `--keep-frames` is also passed. Local `.vrm`/`.vrma` files work without a Project, and `--framing full|head`
  switches between full-body and head close-up framing (also `camera.framing` in `--spec`). `noveltea capture stage <id>` records a whole
  Stage. Both take `--audio`, `--viseme-track` and `--motion-track`. `noveltea review
<avatar.vrm|asset-id>...` runs `humanoid-review` (five stills, expression sheet, 4 s camera-orbit
  turntable, five shipped movements with hips horizontal lock, optional `--motion`, offline `index.html`,
  and side-by-side comparison page for multiple avatars). Without `--output-dir`, `review` writes to a
  temporary folder and reports its path.
- **Tests & spatial verification:** `noveltea test run [<id>] --verify-spatial --json`.
- **Packaging & export:** `package export`, `platform export`.

Use `noveltea --help` or `reference/cli.md` for the complete command surface and `--json` where
supported for machine-readable output.

Use `--dry-run` on semantic mutations when the command supports it. A semantic command evaluates the
current project, so diagnostics produced while a multi-record edit is only half complete are not the
final verdict on the intended coherent change.

## Distribution notices and license verification

Use Project Settings `distributionNotices` for game-wide acknowledgements, and Asset
`attachments` with purpose `distribution-notice` for obligations attached to a
physical packaged Asset. Reference portable Project-relative UTF-8 `.txt` or `.md`
files (usually under `support/licenses/`), never absolute paths. One source file
can be associated with several Assets without copying it or exporting duplicate
entries. Localized Asset variants can have their own notices; the final export
includes notices for every physical Asset actually packaged for the selected
locales. Source/Reference/Other attachments are not distribution notices.

The Runtime Package stores Project notices under `licenses/` with its own index;
it does **not** contain engine dependency licenses. Certified player templates
provide those separately through `system:/licenses/`. Use the built-in Licenses
System Layout in the game preview to inspect the two provenance groups, then
run `noveltea platform export` with a target-specific certified template. Never
substitute another target's engine notices during preview or construct a second
license reader.

## Complete coherent edits

Many operations span multiple records. For example, presenting a new exact Interactable in a Room
can involve a Definition, a declared Instance in `project.yaml`, a Stage Node and Room mount slot claim,
and Interaction/Verb support. The shared concepts explain those ownership boundaries and the generated
reference provides the current fields; do not keep a private template that may drift from either.

Finish the complete logical relationship, optionally normalize YAML presentation, then validate
semantics independently (validation never reformats source):

```sh
noveltea fmt
noveltea validate
```

For automated style checking without writes, use `noveltea fmt --check`. To format just one
tracked YAML owner, use `noveltea fmt records/<collection>/<id>.yaml`. Formatting accepts
syntactically valid YAML even while related Project records are being edited.
When compact source is explicitly desired, use `noveltea fmt --strip-defaults` (optionally
combined with `--check` or a selected source path). This removes only proven, uncommented
source defaults; ordinary `fmt`, editor saves, and `validate` never strip existing authored defaults.
Scene Event timelines and Dialogue cue positions can omit their default members. Nested Dialogue
Block/Stage Slot/Media Slot and Scene Event/Input/Outcome labels default to their IDs; top-level
record labels, stable IDs and union discriminators remain explicit. Dialogue cues are structured
`cues:` entries, never tags in the Line text. Their `position` is `{start, end, order}`, where `start`
and the exclusive `end` count displayed graphemes: ActiveText tags count nothing, an icon counts one and
a Message argument counts one. Only `speaker-expression` and `voice` cues accept `end`. An Expression with
`end` is temporary and may set `fadeInMs`, `fadeOutMs` and `easing`; one without `end` is durable and may not.

## Resolve diagnostics and verify behavior

Start with `noveltea validate --json` (add `--working` for editor working sources). Fix malformed
or inadmissible record definitions before
dependent references: a file can exist but fail record admission, producing downstream missing-ID
diagnostics. Check the referenced source and revalidate the coherent edit before changing its ID,
Location or other semantic relationship. Informational diagnostics (including intentional inert
Input Regions) are not errors.

When behavior is uncertain, use existing source as evidence of intent, current initialized
records and reference examples for valid shapes, and small reversible experiments to test the
mapping. Work in coherent batches, revalidate after each batch, and compare diagnostics against
the initial report. Proceed with supported changes; isolate remaining uncertainties and ask only for
decisions that affect intent or require unavailable evidence. Missing Git history or a lack of an
identical example is not by itself a blocker.

Use `noveltea render room <id> --output <path.png> --json` (or the appropriate render target)
to inspect framing, layering and visible geometry. Rendering is static, not a gameplay test.
Run relevant authored Tests for navigation, picking, state and interaction behavior. Finish when
requested changes are complete, affected records validate, and relevant checks pass. Validation
proves structural/semantic validity, not visual or behavioral equivalence. Report unresolved
differences, unrelated pre-existing errors, or checks you could not run.

Layout records are directories. In `records/layouts/<layout-id>/layout.yaml`, a persisted
`sourceMode: "file"` selector means the channel source lives beside the record as `layout.rml`,
`layout.rcss`, or `layout.lua`. Do not leave one of those companion files present when its selector is
`asset` or `none`; workspace loading treats that as an ownership error rather than an alternate source.

## Prove Interaction behavior at the right surface

Read `guides/interactions.md` first, then generated `reference/records/verbs.md`,
`reference/records/interactions.md`, and `reference/records/tests.md`. Do not infer discovery from
execution: successful direct `run-interaction` is not proof of Offer discovery.

- Prefer semantic authored Test inputs for command resolution, Guard fallthrough, fallback, named
  bindings, and authoritative state changes.
- Use actual RuntimeUI automation when proving menu presentation, selection, or Command Builder
  interaction. Open the menu and click the intended semantic action; use the built-in selectors in
  `technical/LAYOUTS.md`, not positional `nth-child`/`nth-of-type` selectors. A semantic Primary input
  can set up capture, but is not a witness that a particular rendered control works.
- For specificity, ranking, and suppression, make competing outcomes observably distinct or assert
  the actual presentation path. Running the same complete command cannot distinguish which Offer
  was published. Use a Layout/presentation assertion when the absence or presence of a menu matters.
- Prefer authoritative Property, Location, quantity, Flow, Layout, event, or diagnostic expectations
  over marker variables whose only purpose is to say “the test passed.”

Keep canonical Feature Lab examples validation/diagnostic clean. Disjoint Verb/rule selector spaces,
unconditional equal-tier/equal-priority conflicts, and equivalent spaces permanently dominated by an
unconditional higher-priority rule are static errors, not canonical demonstrations. Put deliberately
invalid/unreachable/ambiguous configurations in focused validation/native negative tests. Guarded
overlap, live Traits/identities, and Lua predicates may be runtime-dependent; analyzer warnings or
conditional analysis are not proof that a command will succeed or fail.

Authored Test playback currently treats runtime error diagnostics as test errors, even with a matching
diagnostic expectation. Intentional runtime ambiguity, immediate rejection, and failure after an
observable boundary therefore need a focused executable negative-test surface, or a precisely recorded
manual gap when that surface is unavailable. Do not invent Lab-only success flags or private hooks to
turn expected failures green, and do not weaken analyzer diagnostics to admit a demonstration.

Treat a suite entry reported as `error` because its native/UI worker terminated differently from a
`failed` authored expectation. Preserve the entry's diagnostics, exit status/signal, and evidence path,
then rerun the affected Test narrowly to check reproducibility. A later pass is useful evidence but does
not retroactively prove the earlier worker termination was an authored-content failure or that the
infrastructure issue is fixed; report the intermittent error separately when it remains unexplained.

## Localization is an explicit mutation workflow

Direct edits to managed localizable Lua/RML do not update tracking as a side effect of validation or
preview. Run `noveltea localization sync` after those edits. If sync reports ambiguous identity, use
`noveltea localization reconcile --json`, resolve the returned revision/fingerprint-bound plan
explicitly, then apply it. Do not choose Message identity by textual similarity alone.

Use `noveltea localization view <locale>` for the joined source/target queue. `localization accept`
acknowledges source freshness; `localization review` records review of a Current valid target. These
operations preserve localization identity and provenance rather than treating target files as an
unstructured string dump.
