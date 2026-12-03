import { describe, expect, it } from 'vite-plus/test';
import { nativeDirtyPathsForOwner } from '../../shared/native-dirty-owner-paths';
import {
  createNativeDirtyIndex,
  nativePathIsDirty,
  updateNativeDirtyIndex,
} from '@/project/native-dirty-index';
import { rejectedPatchAck } from '../test-support/patch-ack-fixture';

describe('native dirty owner evidence', () => {
  it('distinguishes logical Save units within the same physical manifest and editor owner', () => {
    const editor = nativeDirtyPathsForOwner('editor', {
      source: { recordMetadata: { rooms: { hall: { tags: ['new'] } } } },
      baseline: {},
      dirtyPatches: [{ path: '/recordMetadata' }],
    });
    const index = createNativeDirtyIndex({
      editor,
      project: ['/export/profiles/windows', '/project/name'],
    });
    expect(nativePathIsDirty(index, '/editor/recordMetadata/rooms/hall')).toBe(true);
    expect(nativePathIsDirty(index, '/editor/recordMetadata/rooms/foyer')).toBe(false);
    expect(nativePathIsDirty(index, '/editor/tags')).toBe(false);
    expect(nativePathIsDirty(index, '/export/profiles')).toBe(true);
    expect(nativePathIsDirty(index, '/export/assetMemoryPolicies')).toBe(false);
    expect(nativePathIsDirty(index, '/project')).toBe(true);
  });

  it('keeps deleted records dirty and leaves unrelated owners alone on an acknowledgment', () => {
    const before = createNativeDirtyIndex({ 'stages/stage': ['/stages/stage/data/label'] });
    const ack = {
      ...rejectedPatchAck('', 1),
      accepted: true,
      affectedRecords: ['compositions/composition'],
      affectedSnapshots: { 'compositions/composition': null },
      dirtyOwnerUpdates: {
        'compositions/composition': {
          dirty: true,
          deleted: true,
          conflictingPaths: [],
          diskSourceRevision: 'sha256:' + '0'.repeat(64),
        },
      },
    };
    const after = updateNativeDirtyIndex(before, ack)!;
    expect(after.owners).toEqual(new Set(['stages/stage', 'compositions/composition']));
    expect(nativePathIsDirty(after, '/compositions/composition')).toBe(true);
    expect(nativePathIsDirty(after, '/compositions/other')).toBe(false);
    expect(updateNativeDirtyIndex(after, rejectedPatchAck('rejected', 1))).toBe(after);
    ack.dirtyOwnerUpdates['compositions/composition'].dirty = false;
    expect(updateNativeDirtyIndex(after, ack)?.owners).toEqual(before.owners);
  });
});
