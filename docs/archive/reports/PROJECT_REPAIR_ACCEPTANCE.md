# Project repair and offline recovery acceptance — #622

Date: 2026-11-13. Parent contract: [#610](https://github.com/Cruel/nt/issues/610);
integration gate: [#622](https://github.com/Cruel/nt/issues/622).

## AI-repaired candidate confirmation

An explicit **Fix** request for a failed-open Project Candidate enables a one-time
**Project ready to open** confirmation when candidate-scoped native observation
reports a valid revision and the local manifest buffer has no unsaved conflict.
The confirmation is revision-bound and names both the repaired candidate and,
when different, the currently active Project. **Open Project** dispatches the
existing trusted admission request; main rechecks that exact candidate revision.
A watcher event or agent completion never directly replaces an active Project.

**Not Now** preserves the candidate and its terminal. The candidate's Problems
row offers **Open Project** after readiness, so a dismissed confirmation does
not require re-saving or rerunning AI. Readiness invalidation withdraws the
confirmation; successive ready revisions in the same valid period do not
repeatedly interrupt the user. Independent ready candidates queue rather than
stack, and other workspace/repair dialogs take precedence. Ordinary manual
candidate Save retains its existing validated automatic Open behavior.

## Certification boundary

The #611–#621 and #624–#629 vertical slices are closed. This ledger records the cross-boundary
checks for the **shipped native CLI and Electron editor**, and keeps interactive
requirements separate from automated evidence. It does not add a second source,
checkpoint, watcher, or Project authority. An automated service or packaged IPC
test is **not** a claim that a person observed the complete UI journey.

The native Project and CLI contracts remain authoritative; consult
[workspace format](PROJECT_WORKSPACE_FORMAT.md),
[external changes/conflicts](PROJECT_EXTERNAL_CHANGES_AND_CONFLICTS.md),
[CLI](../../editor/CLI.md), [Agent Kit](../../editor/AGENT_KIT.md), and
[Terminal](../../editor/TERMINAL.md) for the current supported behavior.
The accepted design is [ADR 0001](../../adr/0001-editor-admission-preserves-repairable-sources.md).
The older [Project saving certification](PROJECT_VALIDATION_AND_SAVING_CERTIFICATION.md)
has its own outstanding human acceptance; its automation must not be
misrepresented as human acceptance here.

## Acceptance matrix

The **Automated evidence** column points to existing owned test seams, not
another integration runner. All **manual** items still need a recorded desktop
pass or failure using the recipe below. A passing package smoke uses the real
main/preload/renderer/native worker but invokes guarded IPC programmatically;
it does not test click placement, dialogs, editor focus, or text usability.

| Journey | Automated evidence | Interactive acceptance |
| --- | --- | --- |
| Canonical Project, damaged Room/owner, malformed/missing manifest, partial repair | `native-candidate-repair-reopen.test.ts`, `project-candidate-repair.test.ts`, `native-authoring-reconciliation.test.ts`, native CLI repair suite | **Pending**: normal desktop Open, Fix/Manual Edit, raw Save, diagnostics, automatic Open after validated manual Save; AI readiness confirmation and explicit Open |
| Incumbent/terminal/buffers survive failed candidate, late changes cannot activate it | Packaged `candidateRepair` smoke, `project-candidate-revalidation.test.ts`, `candidate-repair-store.test.ts` | **Pending**: active tabs, two candidates, late watch/agent output, Terminal session identity |
| Standalone relocated `repair project`, strong/weak evidence, atomic Agent Kit, custom AGENTS and ignore preservation, malformed markers, symlinks, rollback | `tests/native_cli/repair_project.py`, `certify-native-cli-public-contracts.mjs` | CLI automation sufficient for this sub-contract; inspect generated files on disposable copy if needed |
| Scoped Fix/All/All Errors prompt, copy without agent, diagnostic source navigation | `repair-prompt.test.ts`, `repair-prompt-dialog.test.tsx` | **Pending**: visible scopes, editable prompt, Copy when no agent |
| File-backed unsaved Room repair, no-editor Copy/validation, stale source publication, Problems origin and live external warning | `repair-prompt.test.ts`, `repair-prompt-dialog.test.tsx`, `native-project-diagnostics.test.tsx`, `working-source-contract.test.ts`, `native-working-source-publisher.test.ts`, relocated `certify-native-cli-working.mjs`, Electron/Xvfb `certify-native-editor-lifecycle.mjs`, `workspace-new-project.test.tsx` | **Pending**: open editor, damage only unsaved Room, Copy exact working path, close editor, external repair, run `validate --working`, reopen; repeat while editor open to verify live observation/conflict |
| Installed Claude/Codex/OpenCode launch, authenticated cwd, defaults/model override, exit/retry/cancel | `repair-harness-service.test.ts`, `repair-model-catalog-service.test.ts`, `terminal-service.test.ts`, `terminal-package-smoke.test.ts` | **Pending**: actual installed authenticated harness invocation and output/cancel in real Terminal |
| Dirty YAML offline disjoint merge, overlap, deletion, independent Save, strict CAS and field-scoped Use Disk | Packaged `offlineRecovery` smoke, `native-authoring-reconciliation.test.ts`, `native-save-integration-608.test.ts`, `native-editor-session-controller.test.ts`, `project-external-conflict-dialog.test.tsx` | **Pending**: close application, external edit, reopen; Continue Editing, Use Disk, stale Keep Mine |
| Freeform source overlays, deletion and repeated restart without fatal replay | `native-dirty-recovery.test.ts`, `editor-project-recovery.test.ts` | **Pending**: real source editor, repeated close/reopen and Save |
| Corrupt/foreign/partially recoverable checkpoint quarantine and trustworthy disk | Native checkpoint/worker reconciliation tests under `editor/src/renderer/test/` | **Pending**: inject disposable corrupt and foreign evidence; verify warning and retained archived bytes |
| Symlink elsewhere allowed; unsafe targeted editor-owned write refused | CLI repair Python acceptance and `project-candidate-repair.test.ts` | **Pending**: separate irrelevant symlink from targeted unsafe source Save |
| Old/newer unsupported format AI warning/consent and no legacy normal-open fallback | CLI repair Python acceptance, candidate/prompt/IPC tests | **Pending**: older conversion and prominent newer-format warning |
| Strict dependency validation, runtime Tests, export/package, single authority | `native-editor-candidate-ipc.test.ts`, strict native CLI contract and existing export/runtime suites | **Pending**: malformed dependent Project, preview/Test/export refusal without blocking independent authoring |
| Native/editor/package/host delivery | Native CLI build, relocated public contract, full editor tests and packaged native IPC/PTY smoke | **Pending**: human desktop workflow and non-Linux host-specific UI verification |

## Reproduction on an interactive host

Use a disposable copy, never change `tests/projects/feature-lab/` in place.
Retain a byte-for-byte backup of each authored source and the ignored
`.noveltea/` recovery evidence before testing. Start an unmodified Feature
Lab copy as the incumbent and make a second copy for each destructive case.
Reset between cases rather than trying to infer a valid baseline from already
repaired files.

1. Open the incumbent and start at least one Terminal session. Damage the
   second copy's `project.yaml` (malformed syntax); separately delete the
   manifest, damage a Room's YAML syntax, and make a recognizable owner
   semantically invalid. Open each candidate normally. Assert source-located
   diagnostics (one actionable YAML source error and location, not repeated
   generic native failure details), and the two failure-dialog choices:
   **Manual Edit** opens the raw YAML source at the reported location,
   without any Fix/All/All Errors button toolbar;
   **Fix** (Sparkles icon) opens the candidate AI Repair prompt with Copy and Run.
   Verify raw source exactness and that YAML syntax markers track the
   **unsaved buffer** after a short debounce: fixing syntax clears markers
   without Save; reintroducing it restores markers. Problems must show the
   same current-buffer syntax diagnostics, immediately hide stale manifest
   errors while the buffer is edited, and retain independent saved-source
   errors. Its candidate actions remain one Manual Edit and one AI Fix
   (Sparkles), with the AI action disabled until unsaved manifest edits
   have been saved and checked. A subsequent Save/native recheck must not
   leave markers one revision behind. Use Ctrl+S and the workbench Save
   command separately; both must persist pending edits before native validation
   and automatically open the Project when ready. If the source is already saved
   and native readiness is current, Save may reuse that token rather than
   repeating validation. The YAML editor has no duplicate Save, Inspect Disk, or Open Project
   buttons; an actual disk conflict still exposes its disk-version comparison
   and Use Disk choice. If validation still fails, remain in repair with the
   remaining diagnostics. After successful admission, the temporary repair
   tab and its candidate Problems section disappear without entering the
   recently-closed tab history; unrelated candidate entries remain untouched.
   Do not automatically activate after a background file update, late validation,
   continued typing, closing
   or leaving the repair tab, or a superseding Project switch. After AI Fix,
   settled successful native validation should show a nonstacking readiness
   confirmation, including if a different Project is open; Not Now leaves the
   ready candidate available through Problems → Open Project. Invalidating the
   candidate withdraws the confirmation. Main must independently verify the
   exact readiness token on admission. Confirm
   incumbent tabs and the existing PTY are unchanged on failed Open and
   that any later activation follows the user's current Save request.
2. In a valid-but-partly-invalid Project, edit and Save an independent Room
   and an invalid source. Reopen; inspect exact authored bytes and diagnostics.
   Confirm dependent validation, Play, authored Test and runtime package/export
   refuse invalid inputs without making unrelated owners uneditable.
3. From one diagnostic run Fix, Fix All Errors and Fix All separately. Check
   included warning/error scopes and referenced file/line. Copy the prompt
   with no harness installed. With a genuinely installed and authenticated
   Codex/OpenCode/Claude (as available), check Default and explicit model,
   candidate cwd, ordinary permission policy, safe prompt characters, output,
   exit, retry and cancel. Check missing/disappearing model behavior; do not
   assume a successful executable probe means an authenticated account.
4. Stage a dirty Room field, **quit the editor**, edit a different field in its
   YAML externally and reopen. Save and verify **both** edits on disk. Repeat
   with an overlapping edit: verify native conflict dialog, Continue Editing
   and changed local field, ordinary Save refusal, path-only Use Disk and other
   dirty paths preserved. For Keep Mine, edit disk *again* after the displayed
   comparison but before Save; verify stale CAS refusal and retained local work.
   Save a different Room while this conflict is still unresolved.
5. Repeat after an already-detected live conflict and with a deleted Room,
   structural array change, shared `editor.yaml` owner, and unsaved Lua/RML
   buffer. Repeat reopen twice without resolving; original evidence must
   survive and no automatic overwrite or fatal checkpoint replay may occur.
6. Inject (only into a disposable copy) wholly unreadable, foreign Project-ID,
   partial, unsupported and unsafe/symlinked recovery checkpoints. Check one
   quarantine/archival per bad checkpoint, nonblocking warning, preservation
   of recoverable independent entries and ability to create a fresh checkpoint.
7. Add a harmless symlink to a candidate unrelated to the repair target; Run
   remains available. Separately target a symlink that leaves the candidate
   root with an editor-owned raw source Save: it must reject precisely and
   leave the outside file unchanged.
8. Test weak manifest-only consent, older unsupported format requiring
   explicit conversion, and newer format requiring a prominent AI modification
   warning. Neither normal Open nor validate may silently accept old/new
   schemas. Check a late watcher event or completed harness edit cannot
   activate a superseded candidate.

Record the exact editor package identity/commit, host OS/architecture, installed
harness versions and authentication availability, file hashes before/after,
screenshots or session logs for each nontrivial transition, and pass/fail for
each item. If any is not executable, record it as **not run**, not passed.

## Verification log

Source checkout at start of work: `a36445522ca792cc62c697ff8e65e76698977b1e`
(`master`; no preexisting modifications). Linux x64, tty-only host with
Xvfb; Node 24.18.0 selected explicitly for build/verification.

- `pnpm -C editor run check`: **pass** (format, lint, typecheck, schema policy).
- `pnpm -C editor run test`: **pass** — 314 test files / 2,369 tests,
  14 files / 198 tests skipped, many of them conditional on native addon.
- `pnpm -C editor run noveltea:build` (with `VCPKG_ROOT` configured):
  **pass** — fresh native executable and relocated CLI smoke.
- `python3 tests/native_cli/repair_project.py build/cli/linux/noveltea`:
  **pass** — relocated repair/Agent Kit/path/rollback contract.
- `node editor/scripts/certify-native-cli-public-contracts.mjs build/cli/linux/noveltea --production`:
  **pass** — 27 native public JSON contract commands.
- `pnpm -C editor run build`: **pass** — main, preload, renderer and native worker.
- Real-addon targeted integration with `NOVELTEA_AUTHORING_NODE_ADDON` pointing to
  the freshly rebuilt native module: **pass** — 7 suites, 133 tests passed,
  2 skipped. Includes malformed Room Save/reopen, first-discovered offline
  conflicts and field-scoped Use Disk, native renderer/main IPC, and recovery
  quarantine cases.
- `ctest --test-dir build/native-authoring-host --output-on-failure`: **pass**
  — 45/45 native CTests. The first attempt used an out-of-date
  `noveltea-project-session-certify` executable (built before the `--repairable-records`
  case was added), yielding a zero-output failure for that one case. After
  rebuilding this CTest target, the focused repairable-record case and all 45
  tests passed. This was stale test build state, not a production behavior fix.
- `pnpm -C editor run package` with the built addon and `VCPKG_ROOT`:
  **pass** — production dependency/ASAR/native resource verification on Linux x64.
- `pnpm -C editor run package:smoke`: **pass** — all packaged checks,
  including `candidateRepair` and `offlineRecovery`. The Xvfb Electron
  renderer exercised guarded preload IPC, failed candidate Open, incumbent
  protection, raw source CAS Save, revalidation and explicit Open. It also
  closed a dirty native Project session, modified YAML on disk while the
  session was closed, reopened the Project with the recovered path conflict,
  verified ordinary Save refusal, applied path-scoped Use Disk, and verified
  that both the external disk field and unrelated local field survived the
  subsequent native Save. Existing packaged CLI, preview, sharp, ffmpeg,
  protocol and Terminal node-pty checks also passed. This run used an uncommitted
  development package identity `1.0.0-dev.a36445522ca7` and does not
  constitute an immutable release qualification.

**Real harness limitation:** Codex CLI 0.162.1 and OpenCode 1.18.35 are on
this host; Claude Code is not. `codex login status` reported an existing
ChatGPT login, but a harmless headless Codex prompt run in an isolated temporary
Git directory timed out after 120 seconds (exit 124), without completing a turn.
OpenCode reports zero configured credentials. No live authenticated harness
completion, model-catalog success or user permission interaction is certified.
The shipped invocation argv/model/IPC trust and packaged Terminal PTY behavior
have separate passing automated checks.

**Host limitations:** The Linux machine exposes no interactive physical
desktop session (`XDG_SESSION_TYPE=tty`). Xvfb drives real Electron IPC and
native code, but not manual GUI focus/dialog acceptance. Windows and macOS
packaged editor interaction was not run on this Linux host. All interactive
checks above remain **not run**. Keep #622 open until required interactive
integration checks complete or failures are routed to the responsible
vertical tickets.

## November 13 interactive follow-up: invalid native recovery and repair UI

A user Project failed Open with
`Native Project recovery cannot prepare dirty content: Cannot prepare invalid working
record rooms/director-completion-demo`. The **disk manifest was not invalid**.
The native dirty checkpoint carried two unsaved Room changes: a normal display
name and an unfinished text-source switch to `localized` with an empty key.
The failed native replay preparation was misclassified as a damaged pre-admission
Project Candidate, and **Fix it** consequently opened the unrelated
`project.yaml` source (at a locale-list line).

Native editor projection now retains an invalid dirty Room in the native
journal without publishing an unvalidated record as typed editor content.
The initial fix incorrectly left the invalid draft invisible, showing only
the last valid saved Room instead. The corrected editor projection now includes
the saved valid Room as a typed baseline, then displays its exact **native
working source** for schema-invalid dirty owners, including zero-length
localization keys. The renderer does not replay native raw-source deltas onto
normalized defaults. Native working snapshots and the checkpoint remain the
sole mutable authority. The renderer never uses this invalid view for native
validation, Save, runtime Tests or export.

On Open, main publishes **replayed** validation diagnostics rather than stale
saved-source diagnostics. The regression reproduces the exact two-owner
checkpoint pattern on a disposable Feature Lab copy, verifies successful Open,
the exact invalid key and unrelated display-name change in the actual
main→renderer Open projection, two successive reopen cycles, retained dirty
recovery, Room-owned diagnostics and unchanged physical YAML.

The embedded Terminal may load additional PATH entries from a user's shell
startup files that the Electron main process never sees. Repair discovery,
model lookup, and launch now query the same selected shell used by Terminal
for its effective PATH, using a fixed, bounded shell command. No user
installation directories are hardcoded; if shell startup fails, the inherited
environment remains in force. The independent probe regression demonstrates
discovery from a custom tool directory absent from the GUI PATH and validates
`opencode v2.0.28` as well as bare-version formats. A second
repair UI problem was an auto-sized CodeMirror host inside an overflow-clipped
candidate panel; the candidate editor now supplies a full-height, minimum-zero
host so CodeMirror's own scrolling element receives the bounded viewport.

**Limits requiring interactive confirmation:** The structured form now
shows the native invalid draft, not the last saved description; invalid unsaved
fields remain in native recovery and are not silently written to physical
YAML. Verify direct field repair and explicit discard on a real desktop, rather
than assuming an AI tool's disk edits also resolve an unsaved native draft. Recheck candidate YAML scrolling by mouse wheel, trackpad and
scrollbar, and confirm Codex/OpenCode appear and can launch via the **Fix**
prompt in a real desktop session. The `Fix it` action for malformed physical
candidates remains a raw-source editor, not an automatic AI invocation; scoped
Fix/Run or Copy is the separate diagnostic action.

**Verification:** Native addon integration (including the new exact checkpoint
reproduction) and repair harness host tests: 51 passed. Native
`native_authoring_project_session`, `invalid_manifest`, `repairable_records`,
and `working_preparation` CTests: 4/4 passed on the locally rebuilt
`linux-debug` target. The first full editor run reached 2,365 passed and four
failures in Character editor and workspace recovery debounce; rerunning both
affected suites in isolation passed 48/48. A second full run reached 2,368
passed and one remaining workspace recovery-debounce failure; that entire
41-test suite passed again in isolation. This is an unresolved aggregate-run
intermittence, not a passing full-suite certification. Editor
`check` (format, lint, typechecking and schema policy) passed. The pinned C++
format-check target was attempted but the developer machine lacks `uv`,
required by the repository's clang-format 18.1.8 runner. This does not certify
formatter success. Do not close #622 on these automated results alone.

### Repeated-open regression: defaulted fields and Recent Projects

A later actual Feature Lab checkpoint contained four dirty native batches, not
just the original two-owner example. A Room description had an `add` operation
for `markup: active-text` because the authored YAML omitted that field, whereas
the native baseline projection had already supplied a default `markup`.
Applying the raw-source `add` against that normalized baseline threw
`Object key already exists for add operation` and prevented Open again.

The integration now transports **the complete native working source** for
invalid dirty owners, instead of attempting a second interpretation of native
patches in the renderer. The affected record is replaced only in the editable
projection, not in saved disk state, native validation, or the durable checkpoint.
A disposable copy of the user's **exact Feature Lab files and four-batch
checkpoint**, with only the checkpoint Project root rewritten to the copied
root, passed real native Open and renderer reconstruction: three empty
localized keys and the `active-text` selection were visible; all four recovery
batches remained; physical Room YAML bytes were unchanged. The temporary copy
was destroyed after certification, without editing the original Project.
The regression also checks native acknowledgement of a subsequent valid
localization-key correction.

Renderer/recovery Open failures no longer automatically remove the Project
from Recent Projects. A failed Open does not establish that a Project was
deleted; entries remain for retry until the user explicitly removes them.
Tests cover both missing paths and a renderer exception during recovery.

Follow-up verification: editor check (format, lint, typecheck and schema policy)
passed; complete editor suite **2,371 passed / 200 skipped** (no failures);
real native-addon checkpoint and post-reopen correction tests passed.
A human GUI pass remains required for #622. A successfully repaired Project
is added back to Recent Projects on a subsequent successful Open.

### AI repair prompt: working-state evidence and Project read scope

The **Fix** prompt has been shortened to the selected diagnostic(s), Project
root and scope, optional saved/working field differences, and three instructions:
stay inside the Project root for reads/searches/writes (including symlinks),
follow its AGENTS.md for CLI usage, and consider unsaved native editor state.
It omits duplicated Agent Kit/CLI walkthroughs, separate file lists and
dependency exploration. Failed-open candidate prompts describe disk-source
diagnostics; active-Project prompts may describe unsaved native working state.
A difference in a record does not by itself establish which revision caused
a diagnostic. Untrusted out-of-root source paths are not advertised as places
to inspect.

The file-backed repair design from #624–#629 supersedes the earlier proposal
for an editor-connected mutation interface. The native editor publishes a
verified, Project-local working-source projection at
`.noveltea/editor/working/files/<physical-source-path>`. An agent can edit this
ordinary YAML/text using **Copy prompt** even when the editor is closed.
When the editor is open, a separate working-source observation path imports
external changes into the current native working revision; offline changes
are reconciled during Project admission. The saved Project YAML remains
unchanged until explicit Save. The prompt uses main-confirmed working-source
representations, avoids claiming that an unsaved edit caused the diagnostic,
and does not direct the agent to browse undocumented editor APIs.
Instructions are not a filesystem sandbox; enforcement still depends on
harness permissions independent of prompt text.

**Storage boundary:** `.noveltea/editor/native-dirty-state.json` is a single
atomic, native-owned per-Project checkpoint of acknowledged unsaved mutations,
source evidence, conflicts and pending fields. Renderer drafts and UI recovery
metadata are persisted separately in `.noveltea/editor/state.json`.
The ordinary native *authored-source* observer still excludes `.noveltea/`.
The narrowly scoped working-source observer watches the published projection
without exposing the private recovery JSON files as an agent API.
Revision-checked imports and safe atomic publication preserve the native
checkpoint's authority; agents must never edit either internal JSON file.

The earlier focused repair prompt and dialog tests (20) and editor checks passed.
File-backed projection, offline/live import, standalone validation and prompt
integration have since landed in #624–#629. Their end-to-end **desktop
acceptance**, not an editor socket or MCP mutation API, remains open for #622.
## November 14 UTC file-backed repair integration verification

Starting checkout: `82c098ee` on local `master`, initially clean. Host:
Linux x64 with an Xvfb display but **no physical interactive desktop**.
Toolchain: Node 24.18.0, existing native authoring addon and configured
`VCPKG_ROOT`. Only disposable Projects were mutated; the canonical
Feature Lab authored source was not changed.

- `pnpm -C editor run check`: **pass**, including post-fix format, lint
  (zero warnings), TypeScript and schema-policy checks.
- `pnpm -C editor run noveltea:build`: **pass**, fresh native CLI and relocated
  smoke; `node editor/scripts/certify-native-cli-working.mjs
  build/cli/linux/noveltea`: **pass**, relocated standalone `validate --working`
  for valid/invalid working YAML, external repairs, baseline/identity, pending
  field and unsafe source cases.
- `python3 tests/native_cli/repair_project.py build/cli/linux/noveltea`:
  **pass** (repair preparation, Agent Kit, consent, atomic rollback);
  `node editor/scripts/certify-native-cli-public-contracts.mjs
  build/cli/linux/noveltea --production`: **pass** (27 public JSON commands).
- Rebuilt `noveltea-project-session-certify` and
  `ctest --test-dir build/native-authoring-host --output-on-failure`:
  **pass**, all 45 native CTests.
- `pnpm -C editor run test` with the real native addon: initial two runs
  **failed 1 test each** (2,527 passing / 95 skipped), first in a native
  Project Explorer source transaction and second in temporary Project teardown
  with `ENOTEMPTY` under `.noveltea/editor/working`. The isolated controller
  suite passed 43/43. Investigation identified a race: closing a native
  Project canceled queued working-source publication but did not wait for
  an **already-running** atomic publication before releasing the worker or
  deleting test directories. The publisher now exposes a cancellation-drain
  barrier; Project close, candidate promotion and offline imports await it
  without changing existing synchronous controller close/dispose APIs.
  Added deterministic publisher/handoff drain regressions and awaited drain
  in real-native controller teardown.
- Post-fix focused real-native tests: **pass**, 73/73 in seven files.
  Post-fix complete real-addon editor suite: **pass**, 324 files /
  **2,530 tests passed**, nine files / 95 tests skipped, zero failures.
  The earlier failed runs remain recorded above.
- `pnpm -C editor run package && pnpm -C editor run package:smoke`:
  **pass** against the post-fix Linux x64 packaged editor (development identity
  `1.0.0-dev.82c098eebf92`, built from locally modified sources).
  Candidate repair, offline recovery, bundled native CLI, preload/renderer,
  Terminal node-pty and media/package checks passed. The package smoke now
  proves `userDataIsolation` against its explicit temporary profile rather
  than reusing the developer's normal Electron preferences.
- `node editor/scripts/certify-native-editor-lifecycle.mjs`:
  real Electron/Xvfb host certification for native Project creation/open,
  working-file observation, agent-style external edit, native import without
  physical YAML Save and React project creation. The harness now isolates
  XDG config/cache and refuses a spurious successful result if the renderer
  reports a Project Open failure from an old recent-project preference.

**Still not run:** a human-operated normal desktop pass exercising the
Project Candidate repair dialog, actual terminal-hosted authenticated
Codex/OpenCode/Claude sessions and approval/cancellation, Copy prompt with
the editor closed, live focus/field refresh and conflict dialogs, and Windows
or macOS packaged GUI behavior. Codex CLI 0.167.2 and OpenCode 1.18.35 were
detected; Claude Code was not installed. No provider authentication or
completed interactive harness turn was established in this verification.
The Xvfb/IPC smoke is useful automated evidence, **not** a substitute for
human focus, dialog and TUI acceptance. Keep #622 **open** until those
specified checks are recorded.

## November 14, 2026 — user-confirmed manual acceptance

The user explicitly confirmed that they **verified all five outstanding manual
workflows** identified in the final #622 review. This is user-reported
interactive desktop acceptance; no screenshots, exact test commands, package
identity, or platform details were supplied with the confirmation, so none
are inferred here:

1. **AI candidate repair and admission:** native readiness, the Project-ready
   confirmation and explicit Open, including the case where a different
   Project is already open.
2. **Offline recovery:** external changes across editor close/reopen,
   including disjoint edits surviving and overlapping edits producing
   conflicts.
3. **Conflict controls:** Continue Editing, field-scoped Use Disk and
   stale-revision Keep Mine rejection.
4. **Interactive agent lifecycle:** authenticated OpenCode/Codex repair,
   including execution and cancellation.
5. **Recovery safety:** damaged checkpoints and deleted sources do not
   destroy recoverable user changes.

The user also reported that their **editor test run passed**. This statement
is recorded separately from the exact command/results already captured in
earlier automated runs, and does not claim a fresh CI, CLI, or packaged test
execution. The previously reported intermittent aggregate debounce test is
not claimed to have been fixed by this certification.

The previously certified Linux native CLI, real-addon, CTest, packaged
Electron/PTY and live working-source checks remain the automated evidence.
All #611–#621 and #624–#629 prerequisite issues are closed. Windows/macOS
packaged GUI execution and unavailable harness combinations remain **not
run**, not silently promoted to passed. This project-wide certification
closes on the Linux native and user-confirmed desktop evidence; it does not
claim cross-platform release qualification. Parent #610 remains unchanged.

## Feature Lab and documentation

Feature Lab: **already covered as a valid authored reference**; use only a
disposable deliberately damaged copy for this acceptance. Committing broken
source into the canonical Lab would make runtime acceptance unreliable.

The existing current Project, CLI, Agent Kit, Terminal and conflict docs were
reviewed against the #610 contract and remain the behavioral references.
This evidence ledger and the status correction in ADR 0001 reconcile the
certification state. No editor localization string changes are needed because
the new smoke proof is non-user-facing and introduces no new visible copy.
