#!/usr/bin/env python3
"""Partition exact Build or Coverage CTest selections, preserving CTest dependencies."""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess

BUILD = Path("build/linux-debug")
PLAN = BUILD / "ci-native-shards.json"
CLI = r"^(native_cli_|native_authoring_cli_commands$)"
CLI_EXCLUDED = r"^(native_cli_(incremental_validation_certification|dependency_mutation_certification|shader_validation_cache|portable_validation_cache)|native_authoring_cli_commands)$"
SUITES = {
    "native": (["-E", CLI], 2),
    "cli": (["-R", CLI, "-E", CLI_EXCLUDED], 1),
}
SHARDS = {"native": 4, "cli": 2}
COVERAGE_CLI = r"^(native_cli_|native_authoring_cli_)"
COVERAGE_SUITES = {
    "native": (["-E", COVERAGE_CLI], 2),
    "cli": (["-R", COVERAGE_CLI, "-E", CLI_EXCLUDED], 1),
}
COVERAGE_SHARDS = {"native": 2, "cli": 3}

# The optimized CLI certification job already owns these exhaustive matrices.
# The cold relocated Feature Lab suite also runs all 43 authored Tests.
LOCAL_CERTIFICATION = re.compile(
    r"^(native_cli_(incremental_validation_certification|dependency_mutation_certification|"
    r"shader_validation_cache|portable_validation_cache|feature_lab_cold)|"
    r"native_authoring_cli_commands)$"
)
QUICK_EXECUTABLES = {
    "noveltea_domain_tests", "noveltea_content_tests", "noveltea_runtime_tests",
    "noveltea_presentation_tests", "noveltea_script_lua_tests", "noveltea_host_tests",
    "noveltea_text_tests", "noveltea_asset_tests", "noveltea_asset_telemetry_tests",
    "noveltea_tween_tests", "noveltea_render_backend_tests", "noveltea_ui_tests",
    "noveltea_ui_backend_tests", "noveltea_reactive_driver_allocation_tests",
}


def local_tier(test):
    if LOCAL_CERTIFICATION.fullmatch(test["name"]):
        return "certification"
    command = test.get("command", [])
    executable = Path(command[0]).stem if command else ""
    if executable in QUICK_EXECUTABLES:
        return "quick"
    return "regression"


def local_selection(tests, tier):
    # Regression is cumulative; certification is separately invoked against
    # optimized binaries by the certification driver. New registrations are
    # included in regression unless explicitly assigned to certification.
    tiers = {"quick": {"quick"}, "regression": {"quick", "regression"},
             "all": {"quick", "regression", "certification"}}[tier]
    return [i + 1 for i, test in enumerate(tests) if local_tier(test) in tiers]


def run_local(build, tier, parallel, list_only=False, junit=None):
    tests = inventory(build)
    counts = Counter(local_tier(test) for test in tests)
    indices = local_selection(tests, tier)
    if not indices:
        raise ValueError(f"No tests selected for local {tier} tier")
    verify_selection(build, tests, indices)
    selected_names = {tests[i - 1]["name"] for i in indices}
    for i in indices:
        test = tests[i - 1]
        missing_dependencies = set(properties(test).get("DEPENDS", [])) - selected_names
        if missing_dependencies:
            raise ValueError(f"{test['name']} depends on another tier: {missing_dependencies}")
    print(f"Inventory: {len(tests)} registrations; quick={counts['quick']}, "
          f"additional regression={counts['regression']}, "
          f"optimized certification={counts['certification']}. "
          f"Selected {len(indices)} for {tier}.", flush=True)
    # Preserve the exact CTest registration selection and its fixtures,
    # resource locks and RUN_SERIAL properties. CI sharding is unchanged.
    # Public CLI integration tests have the existing CI one-worker contract.
    # Keep their process/global-state interactions separate from the native
    # component pool; do not infer safe concurrency from the CPU count.
    native = [i for i in indices if not re.search(CLI, tests[i - 1]["name"])]
    cli = [i for i in indices if re.search(CLI, tests[i - 1]["name"])]
    groups = [(label, group, jobs) for label, group, jobs in
              (("native", native, parallel), ("cli", cli, 1)) if group]
    for label, group, jobs in groups:
        verify_selection(build, tests, group)
        names = {tests[i - 1]["name"] for i in group}
        for i in group:
            if set(properties(tests[i - 1]).get("DEPENDS", [])) - names:
                raise ValueError(f"{tests[i - 1]['name']} depends on another execution group")
    if list_only:
        return
    missing = [tests[i - 1]["name"] for i in indices if not tests[i - 1].get("command")]
    if missing:
        raise ValueError("Build the missing test executables before running: " + ", ".join(missing))
    for label, group, jobs in groups:
        report = junit.with_name(f"{junit.stem}-{label}{junit.suffix}") if junit else None
        subprocess.run(["ctest", "--test-dir", str(build), "--output-on-failure",
                        "--no-tests=error", "--parallel", str(jobs),
                        *(["--output-junit", str(report)] if report else []),
                        *flags_for(group)], check=True)


def configuration(profile):
    if profile == "coverage":
        return COVERAGE_CLI, COVERAGE_SUITES, COVERAGE_SHARDS
    return CLI, SUITES, SHARDS


def inventory(build, flags=()):
    output = subprocess.check_output(
        ["ctest", "--test-dir", str(build), "--show-only=json-v1", *flags],
        text=True,
    )
    data = json.loads(output)
    if data["kind"] != "ctestInfo" or data["version"]["major"] != 1:
        raise ValueError("Unsupported CTest inventory")
    return data["tests"]


def properties(test):
    return {p["name"]: p["value"] for p in test["properties"]}


def identity(test):
    # CTest can add fixture-derived DEPENDS when filtering. The command,
    # working directory and name distinguish registered test occurrences.
    return (test["name"], tuple(test.get("command", [])),
            properties(test).get("WORKING_DIRECTORY"))


def members(tests):
    return Counter(identity(test) for test in tests)


def digest(tests):
    return hashlib.sha256(json.dumps(tests, sort_keys=True).encode()).hexdigest()


def flags_for(indices):
    # CTest's 1-based registration indices handle duplicate names and names
    # containing regex metacharacters. Set a one-test range explicitly: an
    # omitted range silently selects every registration, not just the list.
    if not indices:
        raise ValueError("Empty native test shard")
    return ["-I", f"{indices[0]},{indices[0]},1," + ",".join(map(str, indices))]


def partition(tests, weights, profile="build"):
    cli, suites, counts = configuration(profile)
    by_name = defaultdict(list)
    parent = list(range(len(tests)))
    for i, test in enumerate(tests):
        by_name[test["name"]].append(i)

    def root(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i

    def join(i, j):
        parent[root(j)] = root(i)

    fixtures = defaultdict(list)
    locks = defaultdict(list)
    selected = {}
    for i, test in enumerate(tests):
        name = test["name"]
        if not re.search(cli, name):
            selected[i] = "native"
        elif not re.search(CLI_EXCLUDED, name):
            selected[i] = "cli"
        for j in by_name[name]:
            join(i, j)
        props = properties(test)
        for dependency in props.get("DEPENDS", []):
            if dependency not in by_name:
                raise ValueError(f"Unknown dependency {dependency} for {name}")
            for j in by_name[dependency]:
                join(i, j)
        for kind in ("FIXTURES_SETUP", "FIXTURES_REQUIRED", "FIXTURES_CLEANUP"):
            for fixture in props.get(kind, []):
                fixtures[fixture].append(i)
        for lock in props.get("RESOURCE_LOCK", []):
            # This lock serializes instrumented CLI processes only within a
            # runner. Independent shards have private counter trees and each
            # still runs serial CTest; preserve all other lock groups.
            if profile != "coverage" or lock != "noveltea_gcov_cli":
                locks[lock].append(i)
    for group in [*fixtures.values(), *locks.values()]:
        for j in group[1:]:
            join(group[0], j)

    groups = defaultdict(list)
    for i in range(len(tests)):
        groups[root(i)].append(i)
    result = {}
    for suite, (_, parallel) in suites.items():
        candidates = []
        for group in groups.values():
            if not any(selected.get(i) == suite for i in group):
                continue
            if any(selected.get(i) != suite for i in group):
                raise ValueError("Dependency/fixture/lock group crosses the original " + profile.capitalize() + " selectors: "
                                 + ", ".join(tests[i]["name"] for i in group))
            # Serial tests consume both native execution slots. Unknown cases
            # receive a small positive cost; weights never affect membership.
            cost = sum(weights.get(tests[i]["name"], 0.25) *
                       (parallel if properties(tests[i]).get("RUN_SERIAL") else 1)
                       for i in group)
            candidates.append((cost, group))
        bins = [[] for _ in range(counts[suite])]
        costs = [0.0] * counts[suite]
        for cost, group in sorted(candidates, key=lambda pair: (-pair[0], pair[1])):
            target = min(range(counts[suite]), key=lambda i: (costs[i], i))
            bins[target].extend(i + 1 for i in group)
            costs[target] += cost
        for i, indices in enumerate(bins):
            result[f"{suite}-{i + 1}"] = sorted(indices)
            flags_for(indices)
            print(f"{suite}-{i + 1}: {len(indices)} tests, estimated slot-seconds {costs[i]:.1f}")
    # The partition is over registration occurrences, not unique names.
    expected = Counter(i + 1 for i in selected)
    actual = Counter(i for indices in result.values() for i in indices)
    if actual != expected:
        raise ValueError("Native shard union is incomplete or overlapping")
    return result


def verify_selection(build, tests, indices):
    expected = members(tests[i - 1] for i in indices)
    if members(inventory(build, flags_for(indices))) != expected:
        raise ValueError("CTest selected a different shard (including implicit fixtures)")


def make_plan(build, plan, weights, profile="build"):
    _, suites, _ = configuration(profile)
    tests = inventory(build)
    shards = partition(tests, weights, profile)
    for suite, (flags, _) in suites.items():
        indices = [i for key, values in shards.items() if key.startswith(suite + "-")
                   for i in values]
        if members(inventory(build, flags)) != members(tests[i - 1] for i in indices):
            raise ValueError(f"Shard union differs from original {suite} CTest selection")
    for indices in shards.values():
        verify_selection(build, tests, indices)
    plan.write_text(json.dumps({"profile": profile, "inventory": digest(tests), "shards": shards}, indent=2) + "\n")


def run_shard(build, plan, shard, profile="build", junit=None):
    _, suites, counts = configuration(profile)
    tests = inventory(build)
    recorded = json.loads(plan.read_text())
    if recorded["profile"] != profile or set(recorded["shards"]) != {
            f"{suite}-{i+1}" for suite in suites for i in range(counts[suite])}:
        raise ValueError("Restored CTest shard profile differs from consumer")
    if digest(tests) != recorded["inventory"]:
        raise ValueError("Restored CTest inventory differs from producer")
    indices = recorded["shards"][shard]
    verify_selection(build, tests, indices)
    subprocess.run(["ctest", "--test-dir", str(build),
                    "--output-on-failure", "--no-tests=error",
                    "--parallel", str(suites[shard.split("-")[0]][1]),
                    *(["--output-junit", str(junit)] if junit else []),
                    *flags_for(indices)], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=BUILD)
    parser.add_argument("--plan", type=Path, default=PLAN)
    parser.add_argument("--profile", choices=["build", "coverage"], default="build")
    sub = parser.add_subparsers(dest="mode", required=True)
    sub.add_parser("plan")
    run = sub.add_parser("run")
    run.add_argument("shard")
    run.add_argument("--junit", type=Path)
    local = sub.add_parser("local", help="Run a local development test tier without recompiling")
    local.add_argument("tier", choices=["quick", "regression", "all"])
    local.add_argument("--parallel", type=int, default=int(os.environ.get("CTEST_PARALLEL_LEVEL") or 2))
    local.add_argument("--list-only", action="store_true")
    local.add_argument("--junit", type=Path)
    args = parser.parse_args()
    if args.mode == "plan":
        weights = json.loads(Path(__file__).with_name("linux-native-test-costs.json").read_text())
        if args.profile == "coverage":
            coverage_weights = json.loads(Path(__file__).with_name("linux-coverage-test-costs.json").read_text())
            weights["seconds"].update(coverage_weights["seconds"])
        make_plan(args.build, args.plan, weights["seconds"], args.profile)
    elif args.mode == "run":
        run_shard(args.build, args.plan, args.shard, args.profile, args.junit)
    else:
        if args.parallel < 1:
            parser.error("--parallel must be positive")
        if args.profile != "build":
            parser.error("local tiers do not replace the coverage profile")
        run_local(args.build, args.tier, args.parallel, args.list_only, args.junit)


if __name__ == "__main__":
    main()
