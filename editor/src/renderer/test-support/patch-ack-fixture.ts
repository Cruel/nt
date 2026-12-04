import type {
  NativeAuthoringPatchResult,
  PatchAck,
} from '../../main/services/native-authoring-worker-contract';

type Owner = NonNullable<PatchAck['affectedSnapshots'][string]>;
type FixtureResult = Omit<NativeAuthoringPatchResult, 'snapshot'> & {
  snapshot: Omit<NativeAuthoringPatchResult['snapshot'], 'recordSnapshots'> & {
    recordSnapshots?: Record<string, Partial<Owner>>;
  };
};

// Test fixture construction only: lifecycle Save fixtures and native patch
// fixtures share the same fake authored values, not a production DTO reader.
export function fixturePatchAck(result: FixtureResult, baseRevision?: number): PatchAck {
  const { snapshot, accepted, affectedRecords, error, diagnosticsAdded, diagnosticsRemoved } =
    result;
  const owners = accepted ? affectedRecords : [];
  const affectedSnapshots: PatchAck['affectedSnapshots'] = {};
  const dirtyOwnerUpdates: PatchAck['dirtyOwnerUpdates'] = {};
  const { inventory: _inventory, recordSnapshots, ...manifest } = snapshot;
  for (const owner of owners) {
    const record = owner === 'project' ? manifest : recordSnapshots?.[owner];
    const evidence = record
      ? { ...manifest, ...record, normalized: record.normalized ?? record.source }
      : null;
    affectedSnapshots[owner] = evidence;
    dirtyOwnerUpdates[owner] = {
      dirty: evidence
        ? owner === 'project'
          ? evidence.dirtyPatches.length > 0
          : evidence.dirty
        : false,
      deleted: evidence === null,
      conflictingPaths: evidence?.conflictingPaths ?? [],
      diskSourceRevision: evidence?.diskSourceRevision ?? 'absent',
    };
  }
  return {
    accepted,
    error,
    baseWorkingRevision: baseRevision ?? snapshot.workingRevision - (owners.length ? 1 : 0),
    workingRevision: snapshot.workingRevision,
    affectedRecords: owners,
    affectedSnapshots,
    dirtyOwnerUpdates,
    projectDirty: snapshot.dirty,
    projectValid: snapshot.valid,
    diagnosticsGeneration: 0,
    projectDiagnostics: snapshot.diagnostics,
    diagnosticsAdded,
    diagnosticsRemoved,
    graphProof: { graphGeneration: null, graphComplete: false, incompleteOwners: [] },
  };
}

export function rejectedPatchAck(error: string, revision: number): PatchAck {
  return {
    accepted: false,
    error,
    baseWorkingRevision: revision,
    workingRevision: revision,
    affectedRecords: [],
    affectedSnapshots: {},
    dirtyOwnerUpdates: {},
    projectDirty: false,
    projectValid: true,
    diagnosticsGeneration: 0,
    projectDiagnostics: [],
    diagnosticsAdded: [],
    diagnosticsRemoved: [],
    graphProof: { graphGeneration: null, graphComplete: false, incompleteOwners: [] },
  };
}
