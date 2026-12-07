import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import {
  makeReceipt,
  verifyReceipt,
  verifyTrustedQualificationRun,
  selectWindowsTestArtifact,
} from '../../scripts/ci/extended-qualification.mjs';

const contract = JSON.parse(
  readFileSync(
    new URL('../../scripts/ci/extended-qualification-contract.json', import.meta.url),
    'utf8',
  ),
);

const sha = 'a'.repeat(40);
const selected = 'b'.repeat(40);
const context = {
  sourceSha: sha,
  workflowSha: selected,
  repository: 'Cruel/nt',
  workflow: 'Extended Qualification',
  event: 'workflow_dispatch',
  ref: 'refs/heads/master',
  runId: 108,
  attempt: 2,
  buildRunId: 42,
};
const required = contract.jobs.filter((name) => name !== 'source');
const results = () => Object.fromEntries(required.map((name) => [name, { result: 'success' }]));

test('a successful exact-SHA qualification seals only the complete required job set', () => {
  const receipt = makeReceipt(context, results());
  assert.equal(receipt.sourceSha, sha);
  assert.equal(receipt.workflowSha, selected);
  assert.equal(receipt.trustedBuildRunId, 42);
  assert.equal(receipt.runId, 108);
  assert.equal(receipt.attempt, 2);
  assert.equal(receipt.contractSha256.length, 64);
  assert.deepEqual(Object.keys(receipt.jobs).sort(), required.slice().sort());
  assert.ok(verifyReceipt(receipt, sha, 108));
  assert.throws(() => verifyReceipt(receipt, selected), /different commit/);
  assert.throws(() => verifyReceipt(receipt, sha, 109), /run ID mismatch/);
  const preview = makeReceipt({
    ...context, ref: 'refs/heads/ci/cli-render-qualification-737-739', event: 'push',
  }, results());
  assert.equal(preview.mode, 'preview');
  assert.throws(() => verifyReceipt(preview, sha));
});

test('Release acceptance rejects an unsigned or unsuccessful Actions run even with a valid receipt', () => {
  const receipt = makeReceipt(context, results());
  const run = {
    id: receipt.runId,
    run_attempt: receipt.attempt,
    name: 'Extended Qualification',
    path: contract.workflow,
    repository: { full_name: 'Cruel/nt' },
    head_repository: { full_name: 'Cruel/nt' },
    head_branch: 'master',
    head_sha: context.workflowSha,
    event: 'workflow_dispatch',
    status: 'completed',
    conclusion: 'success',
  };
  assert.ok(verifyTrustedQualificationRun(receipt, run, sha));
  for (const update of [
    { conclusion: 'failure' },
    { conclusion: 'skipped' },
    { status: 'in_progress' },
    { head_branch: 'feature' },
    { head_sha: sha },
    { id: 9999 },
    { event: 'pull_request' },
    { run_attempt: 1 },
    { path: '.github/workflows/build.yml' },
    { repository: { full_name: 'attacker/nt' } },
    { head_repository: { full_name: 'attacker/nt' } },
  ])
    assert.throws(() => verifyTrustedQualificationRun(receipt, { ...run, ...update }, sha));
});

test('skipped, cancelled, failed and missing Extended jobs cannot produce valid evidence', () => {
  for (const result of ['failure', 'skipped', 'cancelled', 'neutral', 'in_progress']) {
    const needs = results();
    needs['linux-sanitize'] = { result };
    assert.throws(() => makeReceipt(context, needs), /must succeed/);
  }
  const needs = results();
  delete needs['android-emulator'];
  assert.throws(() => makeReceipt(context, needs), /needs set differs/);
  const augmented = { ...results(), extra: { result: 'success' } };
  assert.throws(() => makeReceipt(context, augmented), /needs set differs/);
});

test('receipt verification rejects forged authority, invalid contract and partial results', () => {
  const base = makeReceipt(context, results());
  for (const update of [
    { sourceSha: selected },
    { repository: 'attacker/nt' },
    { ref: 'refs/heads/feature' },
    { event: 'pull_request' },
    { workflow: 'Build' },
    { workflowPath: '.github/workflows/coverage.yml' },
    { attempt: 0 },
    { trustedBuildRunId: 0 },
    { contractSha256: '0'.repeat(64) },
    { jobs: { ...base.jobs, 'linux-sanitize': 'skipped' } },
    { version: 1 },
    { unrecognizedField: 'forged' },
  ])
    assert.throws(() => verifyReceipt({ ...base, ...update }, sha));
  for (const update of [
    { ...context, ref: 'refs/heads/feature' },
    { ...context, repository: 'attacker/nt' },
    { ...context, workflow: 'Build' },
    { ...context, event: 'pull_request' },
    { ...context, runId: 0 },
  ])
    assert.throws(() => makeReceipt(update, results()));
});

test('Extended authorizes only the exact successful Windows Build producer attempt, including on reruns', () => {
  const id = 42,
    attempt = 2,
    now = Date.now();
  const run = {
    id,
    name: 'Build',
    path: contract.producerWorkflow,
    head_sha: sha,
    head_branch: 'master',
    event: 'push',
    status: 'completed',
    conclusion: 'success',
    run_attempt: 3,
    repository: { id: 123, full_name: 'Cruel/nt' },
    head_repository: { id: 123, full_name: 'Cruel/nt' },
  };
  const jobs = ['Windows MSVC native test build', 'Windows C++ policy'].map((name, index) => ({
    name,
    run_id: id,
    head_sha: sha,
    run_attempt: attempt + index,
    status: 'completed',
    conclusion: 'success',
  }));
  const artifact = {
    id: 777,
    name: 'noveltea-windows-native-test-build-2',
    expired: false,
    size_in_bytes: 100,
    expires_at: new Date(now + 86400000).toISOString(),
    workflow_run: {
      id,
      head_sha: sha,
      head_branch: 'master',
      repository_id: 123,
      head_repository_id: 123,
    },
  };
  const select = (r = run, j = jobs, a = [artifact], preview = false) =>
    selectWindowsTestArtifact(r, j, a, sha, id, preview, now);
  assert.deepEqual(
    select(run, jobs, [
      { ...artifact, id: 776, name: 'noveltea-windows-native-test-build-1' },
      artifact,
    ]),
    { id: 777, attempt: 2 },
  );
  for (const update of [
    { head_sha: selected },
    { head_branch: 'feature' },
    { conclusion: 'failure' },
    { status: 'in_progress' },
    { event: 'pull_request' },
    { path: '.github/workflows/coverage.yml' },
    { head_repository: { id: 999, full_name: 'Other/nt' } },
    { run_attempt: 1 },
  ])
    assert.throws(() => select({ ...run, ...update }));
  for (const invalidJobs of [
    jobs.slice(0, 1),
    [jobs[0], { ...jobs[1], conclusion: 'failure' }],
    [{ ...jobs[0], run_id: 99 }, jobs[1]],
    [...jobs, jobs[0]],
  ])
    assert.throws(() => select(run, invalidJobs));
  for (const update of [
    { expired: true },
    { expires_at: new Date(now - 1).toISOString() },
    { name: 'noveltea-windows-native-test-build-3' },
    { workflow_run: { ...artifact.workflow_run, id: 99 } },
    { workflow_run: { ...artifact.workflow_run, head_sha: selected } },
    { workflow_run: { ...artifact.workflow_run, head_repository_id: 999 } },
  ])
    assert.throws(() => select(run, jobs, [{ ...artifact, ...update }]));
  assert.throws(() => select(run, jobs, []));
  assert.throws(() => select(run, jobs, [artifact, { ...artifact, id: 888 }]));
  const branch = 'ci/build-release-refactor-641';
  const previewRun = { ...run, head_branch: branch, event: 'workflow_dispatch' };
  const previewArtifact = {
    ...artifact,
    workflow_run: { ...artifact.workflow_run, head_branch: branch },
  };
  assert.deepEqual(select(previewRun, jobs, [previewArtifact], true), { id: 777, attempt: 2 });
  assert.throws(() => select(previewRun, jobs, [previewArtifact]));
});
