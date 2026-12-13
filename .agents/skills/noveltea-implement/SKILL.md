---
name: noveltea-implement
description: "Implement a piece of work based on a spec or set of tickets."
disable-model-invocation: true
---

Implement the work described by the user in the spec or tickets.

Follow `docs/agents/development.md`, including the ticket's verification level and completion reporting.

Use /tdd where possible, at pre-agreed seams.

Compile affected targets and run relevant typechecking and focused tests regularly. Reuse the worktree's standard CMake preset build directories per `docs/build/BUILD_AND_VERIFY.md`; do not create per-ticket `-B` build directories. Default to V1; reserve broader verification for the owning V2/V3 boundary unless the policy requires it earlier.

Once done, use /code-review to review the work.

Commit your work to the current branch.
