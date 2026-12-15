// Read-only release verification of the executable produced by native export.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import * as ResEdit from 'resedit';

const executable = ResEdit.NtExecutable.from(readFileSync(process.argv[2]));
const resources = ResEdit.NtExecutableResource.from(executable);
assert.equal(executable.newHeader.optionalHeader.subsystem, 2, 'Expected a Windows GUI player');
assert.match(resources.getResourceEntriesAsString(24, 1)[0]?.[1] ?? '', /longPathAware/u);
for (const type of [3, 14, 16, 24]) {
  assert.ok(
    resources.entries.some((entry) => entry.type === type),
    `Missing PE resource ${type}`,
  );
}
