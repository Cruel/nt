---
name: noveltea-implement
description: "Implement a piece of work based on a spec or set of tickets."
disable-model-invocation: true
---

Implement the work described by the user in the spec or tickets.

Follow `docs/agents/development.md`, including the ticket's verification level and completion reporting.

Read the area guide first: follow `docs/OVERVIEW.md` to the guide for the area you are changing, and open other documents only when it points to them.

Keep context small:

- Work in slices: read what one slice needs, edit, compile, then start the next. Do not read the whole feature before the first edit.
- Locate symbols first with `grep -n`, then read only the functions involved, about 150 lines at a time. Do not batch wide reads of several files.
- When output is too large and gets saved to a file, search it or narrow the command. Do not page through it.
- For multi-slice work, keep a short notes file outside the repository with decisions, `file:symbol` locations and remaining steps. After a compaction, continue from it instead of exploring again.
- Limit search and test output to the matches or failures you need.
- Review with `git diff --stat` first, then one file at a time. Do not reprint the full diff.

Avoid late surprises:

- Run a focused test after the first slice, not only at the end.
- Format touched files before the final build, so formatting does not trigger another rebuild.
- Put unrelated bug fixes in separate commits. If one is large, open an issue instead.

Prefer a small number of high-leverage boundary or table-driven tests over fine-grained micro-tests. Treat `/tdd` as opt-in for tricky pure algorithms, codecs, or state machines—and prune TDD stepping-stone tests before committing once a stronger boundary test covers the behavior.

Compile affected targets and run relevant typechecking and focused tests regularly. Reuse the worktree's standard CMake preset build directories per `docs/build/BUILD_AND_VERIFY.md`; do not create per-ticket `-B` build directories. Default to V1; reserve broader verification for the owning V2/V3 boundary unless the policy requires it earlier.

When behavior changes, update the affected area guide or its reference in the same change, and run `node scripts/check-docs.mjs`. Put completion reports, audits and results in the GitHub issue, never in new files under `docs/`.

Before committing, review the change against the originating spec and repository standards as two distinct axes. Perform both reviews in the root task by default; use independent `nt_reviewer` delegation only when permitted by the user and justified by the risk or size of the change. Do not invoke a workflow that mandates subagents when the user prohibits delegation. Address actionable findings and reverify affected behavior.

Commit your work to the current branch.
