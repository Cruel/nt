import assert from 'node:assert/strict';
import { test } from 'node:test';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';

test('native disk reclamation skips ample runners and preserves full low-space cleanup', () => {
  const root = mkdtempSync(path.join(tmpdir(), 'nt-native-disk-'));
  try {
    const marker = path.join(root, 'sudo-args');
    writeFileSync(path.join(root, 'df'), '#!/bin/sh\nprintf "Filesystem 1024-blocks Used Available Capacity Mounted\\nfixture 1 1 %s 1%% /\\n" "$FREE_KIB"\n', { mode: 0o755 });
    writeFileSync(path.join(root, 'sudo'), '#!/bin/sh\nprintf "%s\\n" "$@" > "$MARKER"\n', { mode: 0o755 });
    const run = (free, threshold, extra = {}) => spawnSync('bash', ['scripts/ci/reclaim-native-disk.sh', String(threshold)], {
      encoding: 'utf8', env: { ...process.env, PATH: root + ':' + process.env.PATH,
        GITHUB_ACTIONS: 'true', RUNNER_OS: 'Linux', RUNNER_ENVIRONMENT: 'github-hosted',
        GITHUB_WORKSPACE: root, MARKER: marker, FREE_KIB: String(free * 1024 * 1024), ...extra }
    });
    assert.equal(run(85, 80).status, 0);
    assert.ok(!existsSync(marker));
    assert.equal(run(84, 85).status, 0);
    assert.deepEqual(readFileSync(marker, 'utf8').trim().split('\n'),
      ['rm', '-rf', '/usr/share/dotnet', '/usr/local/lib/android', '/opt/ghc', '/opt/hostedtoolcache/CodeQL']);
    rmSync(marker);
    assert.notEqual(run(10, 85, { RUNNER_ENVIRONMENT: 'self-hosted' }).status, 0);
    assert.ok(!existsSync(marker));
  } finally { rmSync(root, { recursive: true, force: true }); }
});
