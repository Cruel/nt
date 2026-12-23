# Narrative CLI

The `noveltea narrative` commands read a Story: a folder of Markdown files with typed metadata, such as
Events, Characters, Puzzles and Milestones. They report on it and never change it. The code is in
`tools/narrative/` and `tools/editor_tool/native_cli_narrative_*.cpp`. The option list is
`noveltea narrative --help`.

A Story is planning material, not engine data. A narrative Event is not a Scene Event, and a narrative
predicate is not a gameplay Condition. The commands need no Project, daemon, Node or network. Only `coverage`
opens a Project, and only `--base` uses Git.

| Command | Question it answers |
| --- | --- |
| `validate` | Is the Story well formed, and can its Events and branches be reached? |
| `readiness` | Does it meet the minimum for a stage of work? |
| `metrics` | How long are its routes, and how much must be produced? |
| `context` | Which files matter for a task? |
| `coverage` | Which Project records claim to implement it? |

## What is read

Pass the Story folder, for example `game/story`, not the game folder. Regular `.md` files are read
recursively in path order. Symbolic links are not followed.

`.story-inbox/` at the top of the Story holds private ideas. It is skipped before any file is parsed, by
every command and for Git baselines too. Its content must never appear in output.

## Results

With `--json`, the usual [envelope](CLI_COMMANDS.md#output) also has `protocolVersion: 1`. Output is compact by
default. `--full` returns every record, route and finding.

| Exit code | Meaning |
| --- | --- |
| 0 | No structural error, and no change that needs approval |
| 1 | Structural error, invalid baseline or ID, or a protected decision changed |
| 2 | Wrong usage |

A zero exit code does not mean that a requested stage passed. Read the `minimum` of the stage. No result proves
that a Story is good, approved, playable or affordable.

Compact lists such as `blockingGaps` have `{total, truncated, items}` with at most eight items. Diagnostics and
protected-decision findings are never shortened. The shortening is separate from the search limits below.

### One piece of evidence

`--detail <kind>` returns the exact rows for one question, usually with `--id`. It needs `--json` and cannot be
combined with `--full` or `--position`.

| Command | Kinds |
| --- | --- |
| `validate` | `event`, `milestone-routes`, `puzzle` |
| `validate --base` | `impact-index`, `impact` |
| `readiness`, `validate --readiness` | `obligations`, `outstanding` |
| `metrics` | `route-index`, `route`, `budget` |

`detail.selection.status` is `matched`, `no-match`, `ambiguous` or `unavailable`; the last three exit with 1.
`no-match` says only that no such evidence was listed. Check the truncation flags before concluding more. Route
IDs come from `route-index`.

Do not add a selector for record text or arbitrary JSON fields. Files can be read directly, and `context` finds
them.

## Validate

Each problem has a stable code, a path, a pointer, a line and a column. A record whose metadata is rejected is
left out of the results; a record with a broken reference stays in.

The solver treats an Event as something that happens once and does not overlap another. Results are
`reachable`, `impossible`, `incomplete` or `unverified`:

- It explores at most 4096 states per pass.
- Prose conditions, unfinished Events, invalid input and an exhausted search never become proof, neither of
  reachability nor of impossibility.
- Reaching a clue means only that the player could have met it before the solution.
- `chronologyLayer` is a position in the outline, not a play order. It is null if the Event cannot be placed.

`--position <id>` adds the state at up to 16 Narrative Positions.

### Protected decisions

`--base <commit>` compares the working files, including untracked ones, with a commit in the same Git
repository. It reads Git objects directly and never checks anything out. A commit without the Story counts as
empty. An unreadable commit or baseline record is a `baseline-invalid` error.

- A decision that was protected and is now changed, demoted or removed gives exit code 1 and
  `approval-required`, even without other errors.
- The command cannot know whether a person approved the change, so there is no option to accept one. Do not
  add one.
- Moving a file is not a change. A record that no longer parses is not reported as deleted; if its protected
  data cannot be checked, the error is `protected-record-unverified`.
- `impact` lists changed, moved and linked records to review, at most 2048. A link is a reason to look, not
  proof of an effect.

## Readiness

Stages, each including the ones before it:

| Stage | Minimum |
| --- | --- |
| `foundation` | One complete Creative Direction |
| `architecture` | An Arc and a Milestone, with each Arc affected by a Milestone |
| `interactive` | Reachable Events, branches and Milestone routes; solvable Puzzles; known Position state |
| `composition` | Every Event has finished Authored Content |
| `review` | Never better than `unverified`, because it needs a person |

- `--stage` and `--view` select the focus. `readiness` starts at `interactive`, and `validate --readiness` at
  `review`.
- The `design` view covers everything except superseded records. The `approved` view covers approved records
  only. Passing the `design` view approves nothing.
- `--milestone` (up to 16) adds a cluster with what that Milestone needs, up to 128 records. The whole Story can
  have gaps while a cluster passes, and the other way round. A cluster that hit the limit is `unverified`.
- `outstanding` lists unfinished planning, separately from what blocks the stage.
- A rejected file has no reliable status, so it always blocks.

## Metrics

All durations are the author's planning estimates, never measured playtime.

- A missing estimate is `null`, never zero. A total with a missing part is also `null`.
- Alternatives that exclude each other are never added together. An Event shared by several Milestones counts
  once per route.
- At most 128 routes are reported. `routeCoverage` says whether the search was complete.
- `wordCount` counts the words in the Markdown body without front matter. Markers and headings count.
- Authored Content and illustration ideas are counted once per ID. They are not Assets or Rooms.
- A hard budget overrun is an error finding. Soft budgets and duration targets give warnings.
- Budget findings do not change the exit code. Read `budgetFindings` or its summary.

`validate` never computes metrics.

## Context

`context --kind <kind>` lists the files for a task: `dialogue`, `event`, `character`, `puzzle`, `milestone` or
`review`. It returns paths, fingerprints, status and the reason for each file, never the text.

Every kind except `review` needs `--id` (up to 32) or `--position`. The result is the requested records and
their direct links. `--scope related` adds one more step and the Creative Direction. The list stops at 128
files and says so in `manifest.bounded`. A listed draft is still a draft, and a missing file may still matter.

## Implementation coverage

`coverage <story> --project <folder>` matches the Story with the `narrativeRefs` in the saved Project. See
[Project narrative traceability](../engine/PROJECT.md#optional-narrative-traceability-529).

- Each requirement is `unmapped`, `draft-only`, `claimed-unverified` or `ambiguous`. `dangling` and `duplicate`
  list bad references. These are findings, not Project errors.
- `routeCandidates` (up to 256) are plausible connections. They do not prove that a player can take them.
- `--test-report` (up to 16) adds results from an earlier `test run`. The files are not trusted, so
  `provenanceVerified` and `behaviorVerified` stay false.

## Updating the Story contract

The Story schema belongs to [Cruel/noveltea-skills](https://github.com/Cruel/noveltea-skills). NovelTea embeds a
generated copy in `tools/narrative/generated/`, which records the upstream revision and file hashes. Never edit
it by hand, and do not add another schema or a reader for old Stories.

To update, review the upstream changes, then run from the repository root with a clean checkout beside it:

```sh
pnpm -C ../noveltea-skills install --frozen-lockfile --ignore-scripts
node scripts/generate-narrative-contract.mjs ../noveltea-skills
cmake --build --preset linux-debug --target noveltea-native-cli
ctest --test-dir build/linux-debug -R native_cli_narrative --output-on-failure
```

- Update the schema and the expected results in `tests/fixtures/narrative/conformance.json` together.
- Unknown upstream rules make the export fail. Do not work around that; teach the exporter and the C++ reader.
- If the upstream reachability or state logic changed, review `tools/narrative/progression.cpp` as well.
- Builds and tests must keep working without the upstream checkout or Node.

## Testing

`tests/native_cli/narrative*.py` test the public command. Add cases there, not tests of private parser
functions. CTest runs them as `native_cli_narrative`, `_metrics`, `_routes`, `_coverage` and `_git`.

<!-- not-in-repo: build/linux-debug docs/noveltea-skills -->
