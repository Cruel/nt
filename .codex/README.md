# NovelTea Codex Agents

The root agent owns requirements, architecture, implementation integration, and the final answer. Custom agents exist only for work that benefits from an isolated context, independent judgment, or parallel execution.

## Default Workflow

Keep a task in the root agent when it is small, already understood, tightly sequential, architecture-heavy, or dependent on the full user conversation. Delegation adds a separate context, tool work, and summary, so it must earn that overhead.

There is no default multi-agent chain. Select only the independent work that is actually useful:

1. `nt_scout` for one bounded code-mapping or version-specific research question.
2. `nt_worker` for one well-specified implementation slice whose ownership and acceptance criteria are already clear.
3. `nt_verifier` for builds, tests, acceptance checks, and failure triage on a stable snapshot.
4. `nt_reviewer` for independent semantic review at a meaningful integration boundary.

Planning, architecture, integration and critical final judgment stay in the root agent because that thread already holds the user requirements and prior decisions. Review both standards and specification compliance in the root by default. Use an independent reviewer when the change warrants it and the user permits delegation.

## Model Routing

- Sol at medium effort is the recommended general root default; raise effort for difficult implementation, debugging and integration. Select Astra for exceptional architectural complexity and Luna for bounded routine tasks.
- Terra handles scouting and bounded implementation; Luna handles mechanical verification and structured failure triage.
- Sol at high effort handles independent semantic review, where subtle correctness and contract failures justify the additional reasoning cost.
- Low verbosity keeps subagent summaries compact.
- Reasoning effort increases only with the role's error cost.

The exact model and reasoning settings live in each `.codex/agents/*.toml` file. Reevaluate them when OpenAI changes the recommended Codex model family or relative pricing.

## Concurrency

`.codex/config.toml` owns the concurrency limit, delegation depth and default routing for untyped subagents. Treat the limit as a ceiling, not a target. Prefer separate worktrees for independent tickets. Do not parallelize writers against the same files or implementation slice. Run verification only against a stable snapshot, not while another agent is editing it. Respect the shared build resource policy in `AGENTS.md`.

## Sandbox

Agent role instructions define allowed file modifications; they are not sandbox boundaries. In particular, scout and reviewer roles must not edit files, and verifier roles may generate build and test artifacts but must not edit tracked files. The session's effective sandbox governs actual enforcement.
