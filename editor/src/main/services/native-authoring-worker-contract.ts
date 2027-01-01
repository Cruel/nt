import { z } from 'zod';
import { workingValidationOfferSchema } from '../../shared/working-validation-worker-contract';
import {
  speechFingerprintSchema,
  speechTrackKeySchema,
} from '../../shared/project-schema/authoring-speech';
import { entityIdSchema } from '../../shared/project-schema/authoring-common';
import { workingValidationFailureCodeSchema } from './working-validation-error';
import {
  compositionPreviewInputsSchema,
  previewDisplayPreferenceSchema,
  stagePreviewInputsSchema,
  modelPreviewWorkingInputsSchema,
  characterPreviewInputsSchema,
  materialPreviewInputsSchema,
  textStylePreviewInputsSchema,
  dialogueSpeechPreviewInputsSchema,
} from '../../shared/focused-preview-contracts';

// Certification-only transport. The main process never sends a renderer-selected
// filesystem path to the worker: its root is resolved from active Project authority.
export const nativeAuthoringDiagnosticSchema = z
  .object({
    path: z.string(),
    code: z.string(),
    message: z.string(),
    severity: z.enum(['error', 'warning', 'info']),
    sourcePath: z.string().optional(),
    line: z.number().int().positive().optional(),
    column: z.number().int().positive().optional(),
  })
  .strict();

export const nativeWorkingDiagnosticLocationsSchema = z
  .object({
    workingRevision: z.number().int().nonnegative(),
    projectionId: z.string().min(1),
    diagnostics: z.array(nativeAuthoringDiagnosticSchema),
  })
  .strict();

const workingSnapshotFields = {
  workingRevision: z.number().int().nonnegative(),
  diskSourceRevision: z.string(),
  source: z.unknown(),
  baseline: z.unknown().optional(),
  normalized: z.unknown().nullable(),
  normalizedBaseline: z.unknown().nullable().optional(),
  editableDraft: z.unknown().optional(),
  dirtyPatches: z.array(
    z
      .object({
        operation: z.enum(['add', 'replace', 'remove']),
        path: z.string(),
        value: z.unknown().optional(),
      })
      .strict(),
  ),
  dirty: z.boolean(),
  valid: z.boolean(),
  diagnostics: z.array(nativeAuthoringDiagnosticSchema),
  conflictingPaths: z.array(z.string()).optional(),
};

export const nativeAuthoringRecordSnapshotSchema = z.object(workingSnapshotFields).strict();

/** The words one Voice Cue covers, and what its timing must match to be current. */
export const nativeSpeechTextSchema = z
  .object({
    units: z.array(z.string()).min(1),
    spanStart: z.number().int().nonnegative(),
    lineLength: z.number().int().positive(),
    displayFingerprint: speechFingerprintSchema,
    spokenFingerprint: speechFingerprintSchema,
    recordingFingerprint: speechFingerprintSchema,
  })
  .strict();
export const nativeSpeechTextReplySchema = z
  .object({
    workingRevision: z.number().int().nonnegative(),
    speechText: nativeSpeechTextSchema.nullable(),
    error: z.string().nullable(),
  })
  .strict();
export type NativeSpeechText = z.infer<typeof nativeSpeechTextSchema>;
export type NativeSpeechTextReply = z.infer<typeof nativeSpeechTextReplySchema>;

export const nativeSaveUnitPathsSchema = z
  .object({
    kind: z.literal('save-unit-paths'),
    pathsByOwner: z.record(z.string(), z.array(z.string().startsWith('/'))),
  })
  .strict();

export const nativeAuthoringSnapshotSchema = z
  .object({
    ...workingSnapshotFields,
    inventory: z.array(z.string()).optional(),
    recordSnapshots: z.record(z.string(), nativeAuthoringRecordSnapshotSchema).optional(),
  })
  .strict();

export const nativeAuthoringObservationSchema = z
  .object({
    authoritative: z.boolean(),
    scopedAuthority: z.boolean(),
    unchanged: z.boolean(),
    fullRescan: z.boolean(),
    error: z.string(),
    added: z.array(z.string()),
    changed: z.array(z.string()),
    removed: z.array(z.string()),
    revisions: z.record(z.string(), z.string()),
    watchPaths: z.array(z.string()),
    invalidSources: z.array(z.object({ path: z.string(), error: z.string() }).strict()),
    recordDiagnostics: z.array(nativeAuthoringDiagnosticSchema),
  })
  .strict();

export const nativeAuthoringResultSchema = z
  .object({
    accepted: z.boolean(),
    error: z.string(),
    snapshot: nativeAuthoringSnapshotSchema,
    affectedRecords: z.array(z.string()),
    diagnosticsAdded: z.array(nativeAuthoringDiagnosticSchema),
    diagnosticsRemoved: z.array(nativeAuthoringDiagnosticSchema),
    textSourceStaged: z.boolean().optional(),
    textSourceDiskRevision: z.string().optional(),
    textSourceDiskRevisions: z.record(z.string(), z.string()).optional(),
    assetTrashMoves: z
      .array(z.object({ projectRelativePath: z.string(), trashRelativePath: z.string() }).strict())
      .optional(),
    commentImpacts: z
      .array(
        z
          .object({
            file: z.string(),
            path: z.string(),
            comment: z.string(),
            kind: z.enum(['changed', 'deleted']),
          })
          .strict(),
      )
      .optional(),
  })
  .strict();
export type NativeAuthoringPatchResult = z.infer<typeof nativeAuthoringResultSchema> & {
  /** Added by the main-owned editor session after lifecycle operations, not
   * part of the internal native worker result schema. */
  dirtyOwnerPaths?: import('../../shared/native-dirty-owner-paths').NativeDirtyOwnerPaths;
};

const patchOwnerStatusSchema = z
  .object({
    dirty: z.boolean(),
    diskSourceRevision: z.string(),
    conflictingPaths: z.array(z.string()),
    deleted: z.boolean(),
  })
  .strict();

const patchAckFields = {
  accepted: z.boolean(),
  error: z.string(),
  baseWorkingRevision: z.number().int().nonnegative(),
  workingRevision: z.number().int().nonnegative(),
  affectedRecords: z.array(z.string()),
  dirtyOwnerUpdates: z.record(z.string(), patchOwnerStatusSchema),
  projectDirty: z.boolean(),
  projectValid: z.boolean(),
  diagnosticsGeneration: z.number().int().nonnegative(),
  // Null is an exact proof against the caller's known diagnostics generation.
  projectDiagnostics: z.array(nativeAuthoringDiagnosticSchema).nullable(),
  diagnosticsAdded: z.array(nativeAuthoringDiagnosticSchema),
  diagnosticsRemoved: z.array(nativeAuthoringDiagnosticSchema),
  commentImpacts: nativeAuthoringResultSchema.shape.commentImpacts,
  assetTrashMoves: nativeAuthoringResultSchema.shape.assetTrashMoves,
  graphProof: z
    .object({
      graphGeneration: z.number().int().nonnegative().nullable(),
      graphComplete: z.boolean(),
      incompleteOwners: z.array(z.string()),
    })
    .strict(),
};

export const nativePatchAckSchema = z
  .object({
    ...patchAckFields,
    affectedSnapshots: z.record(z.string(), nativeAuthoringRecordSnapshotSchema.nullable()),
  })
  .strict();
export type PatchAck = z.infer<typeof nativePatchAckSchema>;

// Worker already validated the same-build native DTO. At the main boundary
// verify the envelope, owner membership and revision continuity without
// re-parsing every affected owner's document and diagnostic lists.
const nativePatchAckEnvelopeSchema = z
  .object({
    ...patchAckFields,
    projectDiagnostics: z.custom<PatchAck['projectDiagnostics']>(
      (value) => value === null || Array.isArray(value),
    ),
    diagnosticsAdded: z.custom<PatchAck['diagnosticsAdded']>(Array.isArray),
    diagnosticsRemoved: z.custom<PatchAck['diagnosticsRemoved']>(Array.isArray),
    affectedSnapshots: z.record(
      z.string(),
      z.custom<PatchAck['affectedSnapshots'][string]>(
        (value) => value === null || (typeof value === 'object' && !Array.isArray(value)),
      ),
    ),
  })
  .strict();

export function assertPatchAck(
  ack: PatchAck,
  expectedRevision: number,
  knownDiagnosticsGeneration?: number,
): void {
  if (ack.projectDiagnostics === null && ack.diagnosticsGeneration !== knownDiagnosticsGeneration)
    throw new Error('Native PatchAck claimed unchanged diagnostics without matching evidence.');
  const owners = new Set(ack.affectedRecords);
  if (
    ack.baseWorkingRevision !== expectedRevision ||
    owners.size !== ack.affectedRecords.length ||
    Object.keys(ack.affectedSnapshots).length !== owners.size ||
    Object.keys(ack.dirtyOwnerUpdates).length !== owners.size ||
    (ack.accepted
      ? ack.workingRevision !== expectedRevision + (owners.size ? 1 : 0)
      : owners.size !== 0)
  )
    throw new Error('Invalid native PatchAck revision or owner coverage.');
  for (const owner of owners) {
    if (
      !Object.hasOwn(ack.affectedSnapshots, owner) ||
      !Object.hasOwn(ack.dirtyOwnerUpdates, owner)
    )
      throw new Error('Native PatchAck omitted affected owner evidence.');
    const snapshot = ack.affectedSnapshots[owner];
    const status = ack.dirtyOwnerUpdates[owner]!;
    if (
      status.deleted !== (snapshot === null) ||
      (owner === 'project' && snapshot === null) ||
      (snapshot !== null &&
        (!snapshot ||
          snapshot.diskSourceRevision !== status.diskSourceRevision ||
          !Number.isSafeInteger(snapshot.workingRevision) ||
          snapshot.workingRevision < 0 ||
          (owner === 'project' && snapshot.workingRevision !== ack.workingRevision) ||
          !Array.isArray(snapshot.dirtyPatches) ||
          status.dirty !==
            (owner === 'project' ? snapshot.dirtyPatches.length > 0 : snapshot.dirty) ||
          !Object.hasOwn(snapshot, 'source') ||
          !Object.hasOwn(snapshot, 'normalized') ||
          JSON.stringify(snapshot.conflictingPaths ?? []) !==
            JSON.stringify(status.conflictingPaths))) ||
      (status.deleted && status.dirty !== (status.diskSourceRevision !== 'absent'))
    )
      throw new Error('Invalid native PatchAck owner evidence.');
  }
  if (ack.graphProof.graphComplete && ack.graphProof.graphGeneration === null)
    throw new Error('Native PatchAck claimed graph completeness without a generation.');
}

export const nativeAuthoringPreparationSchema = z
  .object({
    accepted: z.boolean(),
    error: z.string(),
    workingRevision: z.number().int().nonnegative(),
    project: z.unknown().nullable(),
    recordOverrides: z.record(z.string(), z.record(z.string(), z.unknown())),
    sourceRevisions: z.record(z.string(), z.string()),
    textOverlays: z.record(z.string(), z.string()),
    shaderOverlays: z.record(z.string(), z.string()),
    diagnostics: z.array(nativeAuthoringDiagnosticSchema),
    completeProject: z.unknown().nullable().optional(),
    referencedAssetIds: z.array(z.string()).optional(),
  })
  .strict();

const focusedWorkingRequestFields = {
  recordId: z.string().min(1).max(256),
  locale: z.string().max(256),
  displayPreference: previewDisplayPreferenceSchema,
};

export const nativeFocusedWorkingRequestSchema = z.discriminatedUnion('subject', [
  z
    .object({
      ...focusedWorkingRequestFields,
      subject: z.literal('dialogue-speech'),
      previewInputs: dialogueSpeechPreviewInputsSchema.pick({ lineId: true }),
    })
    .strict(),
  z
    .object({
      ...focusedWorkingRequestFields,
      subject: z.literal('character'),
      previewInputs: characterPreviewInputsSchema.omit({ displayPreference: true }),
    })
    .strict(),
  z
    .object({
      ...focusedWorkingRequestFields,
      subject: z.literal('material'),
      previewInputs: materialPreviewInputsSchema.omit({ displayPreference: true }),
    })
    .strict(),
  z
    .object({
      ...focusedWorkingRequestFields,
      subject: z.literal('model'),
      previewInputs: modelPreviewWorkingInputsSchema,
    })
    .strict(),
  z
    .object({
      ...focusedWorkingRequestFields,
      subject: z.literal('stage'),
      previewInputs: stagePreviewInputsSchema.omit({ displayPreference: true }),
    })
    .strict(),
  z
    .object({
      ...focusedWorkingRequestFields,
      subject: z.literal('composition'),
      previewInputs: compositionPreviewInputsSchema.omit({ displayPreference: true }),
    })
    .strict(),
  z
    .object({
      ...focusedWorkingRequestFields,
      subject: z.literal('room'),
      previewInputs: z.object({}).strict(),
    })
    .strict(),
  z
    .object({
      ...focusedWorkingRequestFields,
      subject: z.literal('layout'),
      previewInputs: z.object({}).strict(),
    })
    .strict(),
  z
    .object({
      ...focusedWorkingRequestFields,
      subject: z.literal('text-style'),
      previewInputs: textStylePreviewInputsSchema.omit({ displayPreference: true }),
    })
    .strict(),
]);
export type NativeFocusedWorkingRequest = z.infer<typeof nativeFocusedWorkingRequestSchema>;

export const nativeFocusedWorkingPreparationSchema = z
  .object({
    accepted: z.boolean(),
    error: z.string(),
    workingRevision: z.number().int().nonnegative(),
    graphGeneration: z.number().int().positive().nullable(),
    owners: z.array(z.string()),
    project: z.record(z.string(), z.unknown()).nullable(),
    locale: z.string(),
    sourceRevision: z
      .string()
      .regex(/^xxh3-128:[0-9a-f]{32}$/)
      .nullable(),
    sourceRevisions: z.record(z.string(), z.string()),
    textOverlays: z.record(z.string(), z.string()),
    shaderOverlays: z.record(z.string(), z.string()),
    localizedAssets: z.record(z.string(), z.string()),
    inlineStageOrigin: z
      .object({ room: z.string().min(1), local: z.string().min(1) })
      .strict()
      .optional(),
    diagnostics: z.array(nativeAuthoringDiagnosticSchema),
  })
  .strict()
  .superRefine((value, ctx) => {
    if (
      value.accepted
        ? !value.project ||
          !value.graphGeneration ||
          !value.sourceRevision ||
          !value.locale ||
          value.owners.length === 0 ||
          value.error !== ''
        : value.project !== null || value.sourceRevision !== null || value.error === ''
    ) {
      ctx.addIssue({ code: 'custom', message: 'Invalid focused working admission proof.' });
    }
    for (const path of [...Object.keys(value.textOverlays), ...Object.keys(value.shaderOverlays)]) {
      if (value.accepted && !Object.hasOwn(value.sourceRevisions, path))
        ctx.addIssue({ code: 'custom', message: 'Unpinned focused working overlay.' });
    }
    if (
      value.accepted &&
      value.inlineStageOrigin &&
      !value.owners.includes(`rooms/${value.inlineStageOrigin.room}`)
    )
      ctx.addIssue({ code: 'custom', message: 'Unpinned inline Stage Room owner.' });
  });
export type NativeFocusedWorkingPreparation = z.infer<typeof nativeFocusedWorkingPreparationSchema>;

export const nativeValidationWorkCountersSchema = z
  .object({
    directoryEnumerations: z.number().int().nonnegative(),
    statReadlinkCalls: z.number().int().nonnegative(),
    fileByteReads: z.number().int().nonnegative(),
    fileBytesRead: z.number().int().nonnegative(),
    contentHashes: z.number().int().nonnegative(),
    contentBytesHashed: z.number().int().nonnegative(),
    sourceCaptures: z.number().int().nonnegative(),
    parsedYaml: z.number().int().nonnegative(),
    parsedLua: z.number().int().nonnegative(),
    parsedRml: z.number().int().nonnegative(),
    parsedRcss: z.number().int().nonnegative(),
    recordContributions: z.number().int().nonnegative(),
    dependencyContributions: z.number().int().nonnegative(),
    localizationChecks: z.number().int().nonnegative(),
    fontPreparations: z.number().int().nonnegative(),
    materialShaderPreparations: z.number().int().nonnegative(),
    portableSourceChecks: z.number().int().nonnegative(),
    fullResultAssemblies: z.number().int().nonnegative(),
    fontProofReads: z.number().int().nonnegative(),
    fontProofHashes: z.number().int().nonnegative(),
    fontAssetReads: z.number().int().nonnegative(),
    shaderProofReads: z.number().int().nonnegative(),
    shaderProofHashes: z.number().int().nonnegative(),
    generationAssetProofReads: z.number().int().nonnegative(),
    generationAssetProofHashes: z.number().int().nonnegative(),
    generationTextProofReads: z.number().int().nonnegative(),
    sourceGenerationFences: z.number().int().nonnegative(),
    diskSafetyChecks: z.number().int().nonnegative(),
    stageLedgerSerializations: z.number().int().nonnegative(),
    stageLedgerBytesSerialized: z.number().int().nonnegative(),
    completeProjectPreparations: z.number().int().nonnegative(),
    completeProjectPhysicalProjections: z.number().int().nonnegative(),
    completeProjectSerializationMicros: z.number().int().nonnegative(),
    completeProjectBytesSerialized: z.number().int().nonnegative(),
    validationResponseSerializations: z.number().int().nonnegative(),
    sessionValidationMicros: z.number().int().nonnegative(),
    fontCoverageMicros: z.number().int().nonnegative(),
    shaderValidationMicros: z.number().int().nonnegative(),
    sourceGenerationMicros: z.number().int().nonnegative(),
    stageLedgerMicros: z.number().int().nonnegative(),
    diskSafetyMicros: z.number().int().nonnegative(),
    brokerAuthorityObservations: z.number().int().nonnegative(),
    brokerAuthorityMicros: z.number().int().nonnegative(),
    completeProjectPreparationMicros: z.number().int().nonnegative(),
    portableInputPreparationMicros: z.number().int().nonnegative(),
    portableSourceValidationMicros: z.number().int().nonnegative(),
    noticeInputPreparationMicros: z.number().int().nonnegative(),
    noticeValidationMicros: z.number().int().nonnegative(),
    stageLedgerConstructionMicros: z.number().int().nonnegative(),
    stageLedgerJsonSerializationMicros: z.number().int().nonnegative(),
    deferredPublicationMicros: z.number().int().nonnegative(),
    deferredPublications: z.number().int().nonnegative(),
    validationResponseSerializationMicros: z.number().int().nonnegative(),
    fontBytesRead: z.number().int().nonnegative(),
    fontBytesHashed: z.number().int().nonnegative(),
    shaderBytesRead: z.number().int().nonnegative(),
    shaderBytesHashed: z.number().int().nonnegative(),
    generationAssetBytesRead: z.number().int().nonnegative(),
    generationAssetBytesHashed: z.number().int().nonnegative(),
  })
  .strict();

export const nativeAuthoringWorkingValidationSchema = z
  .object({
    valid: z.boolean(),
    semanticValid: z.boolean(),
    entrypointConfigured: z.boolean(),
    workingRevision: z.number().int().nonnegative(),
    diagnostics: z.array(nativeAuthoringDiagnosticSchema),
    work: nativeValidationWorkCountersSchema.optional(),
  })
  .strict();
export type NativeAuthoringWorkingValidation = z.infer<
  typeof nativeAuthoringWorkingValidationSchema
>;

export const nativeAuthoringCleanValidationSchema = z
  .object({
    valid: z.boolean(),
    cacheHit: z.boolean(),
    diagnostics: z.array(nativeAuthoringDiagnosticSchema),
    work: z
      .object({
        recheckedRecords: z.number().int().nonnegative(),
        retainedRecords: z.number().int().nonnegative(),
        recheckedContributions: z.number().int().nonnegative(),
        retainedContributions: z.number().int().nonnegative(),
        endToEnd: nativeValidationWorkCountersSchema.optional(),
      })
      .strict(),
  })
  .strict();

const nativeGraphNodeKeySchema = z.discriminatedUnion('kind', [
  z.object({ kind: z.literal('record'), collection: z.string(), id: z.string() }).strict(),
  z
    .object({
      kind: z.literal('nested'),
      ownerCollection: z.string(),
      ownerId: z.string(),
      family: z.string(),
      id: z.string(),
    })
    .strict(),
  z.object({ kind: z.literal('trait-definition'), id: z.string() }).strict(),
  z.object({ kind: z.literal('project-field'), path: z.string() }).strict(),
  z
    .object({ kind: z.literal('localization-message'), locale: z.string(), messageId: z.string() })
    .strict(),
]);

// A read-only native projection, not a request to reconstruct semantics in JS.
// Incomplete evidence can be displayed, but may not admit destructive actions.
export const nativeSemanticGraphSchema = z
  .object({
    mode: z.literal('full'),
    graphGeneration: z.number().int().positive(),
    projectSessionId: z.string().min(1),
    generation: z.number().int().positive(),
    workingRevision: z.number().int().nonnegative(),
    sourceRevisions: z.record(z.string(), z.string()),
    textSourceRevisions: z.record(z.string(), z.string()),
    // Native-owned physical/inline source ownership. Absence in an older DTO
    // must cause conservative preview rebuilds, never guessed attribution.
    sourceOwners: z.record(z.string(), z.array(z.string().startsWith('/'))).default({}),
    complete: z.boolean(),
    incompleteOwners: z.array(z.string()),
    nodes: z.array(
      z
        .object({
          key: nativeGraphNodeKeySchema,
          keyText: z.string(),
          owningPath: z.string(),
          label: z.string(),
        })
        .strict(),
    ),
    edges: z.array(
      z
        .object({
          id: z.string(),
          source: nativeGraphNodeKeySchema,
          target: nativeGraphNodeKeySchema,
          sourcePath: z.string(),
          targetPath: z.string(),
          role: z.string(),
          facets: z.array(z.string()),
          targetImpactPaths: z.array(z.string()),
          repair: z.discriminatedUnion('kind', [
            z.object({ kind: z.literal('blocked'), reason: z.string() }).strict(),
            z.object({ kind: z.literal('set-null'), path: z.string() }).strict(),
          ]),
        })
        .strict(),
    ),
    occurrences: z.array(
      z
        .object({
          ownerPath: z.string(),
          sourceUrl: z.string(),
          sourceRevision: z.string(),
          line: z.number().int().positive(),
          column: z.number().int().positive(),
          startUtf16: z.number().int().nonnegative().optional(),
          endUtf16: z.number().int().nonnegative().optional(),
          value: z.string(),
          classification: z.enum(['possible-lexical', 'exact-manual', 'exact-rewriteable']),
          recognizedBy: z.string().optional(),
          rewriteRange: z
            .object({
              startUtf16: z.number().int().nonnegative(),
              endUtf16: z.number().int().nonnegative(),
              expectedText: z.string(),
            })
            .strict()
            .optional(),
          target: nativeGraphNodeKeySchema,
        })
        .strict(),
    ),
    diagnostics: z.array(
      z
        .object({
          severity: z.enum(['error', 'warning']),
          code: z.string(),
          path: z.string(),
          message: z.string(),
        })
        .strict(),
    ),
  })
  .strict();
export type NativeSemanticGraph = z.infer<typeof nativeSemanticGraphSchema>;

const graphReplyIdentity = {
  projectSessionId: nativeSemanticGraphSchema.shape.projectSessionId,
  generation: nativeSemanticGraphSchema.shape.generation,
  workingRevision: nativeSemanticGraphSchema.shape.workingRevision,
  graphGeneration: nativeSemanticGraphSchema.shape.graphGeneration,
};
const graphArrayDelta = <T extends z.ZodType>(array: z.ZodArray<T>) =>
  z.object({ removed: array, added: array }).strict();
const graphMapDelta = <T extends z.ZodType>(values: T) =>
  z.object({ removed: z.array(z.string()), upserted: values }).strict();
export const nativeSemanticGraphReplySchema = z.discriminatedUnion('mode', [
  nativeSemanticGraphSchema,
  z.object({ ...graphReplyIdentity, mode: z.literal('unchanged') }).strict(),
  z
    .object({
      ...graphReplyIdentity,
      mode: z.literal('delta'),
      baseGraphGeneration: graphReplyIdentity.graphGeneration,
      complete: nativeSemanticGraphSchema.shape.complete,
      incompleteOwners: nativeSemanticGraphSchema.shape.incompleteOwners,
      nodes: graphArrayDelta(nativeSemanticGraphSchema.shape.nodes),
      edges: graphArrayDelta(nativeSemanticGraphSchema.shape.edges),
      occurrences: graphArrayDelta(nativeSemanticGraphSchema.shape.occurrences),
      diagnostics: graphArrayDelta(nativeSemanticGraphSchema.shape.diagnostics),
      sourceRevisions: graphMapDelta(nativeSemanticGraphSchema.shape.sourceRevisions),
      textSourceRevisions: graphMapDelta(nativeSemanticGraphSchema.shape.textSourceRevisions),
      sourceOwners: graphMapDelta(z.record(z.string(), z.array(z.string().startsWith('/')))),
    })
    .strict(),
]);
export type NativeSemanticGraphReply = z.infer<typeof nativeSemanticGraphReplySchema>;
export type NativeSemanticGraphDelta = Extract<NativeSemanticGraphReply, { mode: 'delta' }>;

export function assertNativeSemanticGraphReply(
  reply: NativeSemanticGraphReply,
  expectedRevision: number,
  knownGraphGeneration?: number,
) {
  if (reply.workingRevision !== expectedRevision)
    throw new Error('Native semantic graph revision mismatch.');
  if (
    (reply.mode === 'unchanged' && reply.graphGeneration !== knownGraphGeneration) ||
    (reply.mode === 'delta' &&
      (reply.baseGraphGeneration !== knownGraphGeneration ||
        reply.graphGeneration !== reply.baseGraphGeneration + 1))
  )
    throw new Error('Native semantic graph generation mismatch.');
}

const base = { sessionId: z.string(), generation: z.number().int().positive() };
export const nativeAuthoringEventSchema = z.discriminatedUnion('type', [
  z
    .object({
      ...base,
      type: z.literal('snapshot'),
      sequence: z.literal(0),
      snapshot: nativeAuthoringSnapshotSchema,
    })
    .strict(),
  z
    .object({
      ...base,
      type: z.literal('delta'),
      sequence: z.number().int().positive(),
      observation: nativeAuthoringObservationSchema,
      changedRecords: z.array(z.string()),
      changedSourcePaths: z.array(z.string()),
    })
    .strict(),
  z
    .object({
      ...base,
      type: z.literal('response'),
      requestId: z.number().int().positive(),
      result: z.union([
        nativePatchAckEnvelopeSchema,
        nativeAuthoringResultSchema,
        nativeAuthoringObservationSchema,
        nativeAuthoringPreparationSchema,
        nativeFocusedWorkingPreparationSchema,
        nativeAuthoringCleanValidationSchema,
        nativeAuthoringWorkingValidationSchema,
        workingValidationOfferSchema,
        nativeWorkingDiagnosticLocationsSchema,
        nativeSemanticGraphReplySchema,
        nativeSaveUnitPathsSchema,
        nativeSpeechTextReplySchema,
        z.null(),
      ]),
    })
    .strict(),
  z.object({ ...base, type: z.literal('failure'), error: z.string() }).strict(),
  z
    .object({
      ...base,
      type: z.literal('requestFailure'),
      requestId: z.number().int().positive(),
      code: workingValidationFailureCodeSchema,
      error: z.string(),
    })
    .strict(),
]);

export const nativeAuthoringCommandSchema = z.discriminatedUnion('operation', [
  z
    .object({ requestId: z.number().int().positive(), operation: z.literal('validateClean') })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('validateWorking'),
      expectedRevision: z.number().int().nonnegative(),
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('workingValidationProjection'),
      expectedRevision: z.number().int().nonnegative(),
      baseProjectionId: z.string().min(1).nullable(),
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('locateWorkingDiagnostics'),
      expectedRevision: z.number().int().nonnegative(),
      projectionId: z.string().min(1),
      diagnostics: z.array(nativeAuthoringDiagnosticSchema),
    })
    .strict(),
  z.object({ requestId: z.number().int().positive(), operation: z.literal('observe') }).strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('prepareWorking'),
      expectedRevision: z.number().int().nonnegative(),
      testId: z.string().max(256).default(''),
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('prepareCompleteWorking'),
      expectedRevision: z.number().int().nonnegative(),
      testId: z.string().max(256).default(''),
      editorProjection: z.boolean().default(false),
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('prepareFocusedWorking'),
      expectedRevision: z.number().int().nonnegative(),
      request: nativeFocusedWorkingRequestSchema,
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('semanticGraph'),
      expectedRevision: z.number().int().nonnegative(),
      knownGraphGeneration: z.number().int().nonnegative().optional(),
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('speechText'),
      expectedRevision: z.number().int().nonnegative(),
      assetId: entityIdSchema,
      key: speechTrackKeySchema,
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('stageTextSource'),
      expectedRevision: z.number().int().nonnegative(),
      path: z.string().min(1).max(2048),
      text: z.string().max(4 * 1024 * 1024),
      diskPrecondition: z.string().min(1).optional(),
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('recoverDeletedTextSource'),
      expectedRevision: z.number().int().nonnegative(),
      path: z.string().min(1).max(2048),
      text: z.string().max(4 * 1024 * 1024),
      diskPrecondition: z.literal('absent'),
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('saveTextSources'),
      expectedRevision: z.number().int().nonnegative(),
      paths: z.array(z.string().min(1).max(2048)).min(1).max(128),
      diskPreconditions: z.record(z.string(), z.string()),
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('mutateSourceDirectory'),
      expectedRevision: z.number().int().nonnegative(),
      kind: z.enum(['create', 'move', 'delete']),
      from: z.string().min(1).max(2048),
      to: z.string().max(2048),
    })
    .strict(),
  z
    .object({ requestId: z.number().int().positive(), operation: z.literal('coverageLost') })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('inspect'),
      owner: z.string().min(1).max(2048),
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('reconcile'),
      owner: z.string().min(1).max(2048),
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('recoverOwner'),
      expectedRevision: z.number().int().nonnegative(),
      owner: z.string().min(1).max(2048),
      diskRevision: z.union([z.literal('absent'), z.string().regex(/^xxh3-128:[a-f0-9]{32}$/)]),
      baseline: z.record(z.string(), z.unknown()),
      working: z.record(z.string(), z.unknown()),
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('useDisk'),
      owner: z.string().min(1).max(2048),
      expectedRevision: z.number().int().nonnegative(),
      paths: z.array(z.string().startsWith('/')).max(256).optional(),
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('saveOwners'),
      saveMode: z.enum(['journaled', 'explicit-single-file']).optional(),
      owners: z.array(z.string().min(1).max(2048)).max(2100),
      expectedRevision: z.number().int().nonnegative(),
      keepMine: z.boolean(),
      comments: z.enum(['keep', 'remove', 'cancel', 'perEdit']),
      pathsByOwner: z.record(z.string(), z.array(z.string().startsWith('/'))).optional(),
      textPaths: z.array(z.string().min(1).max(2048)).max(128).optional(),
      assetTransition: z
        .discriminatedUnion('kind', [
          z
            .object({
              kind: z.literal('source-files'),
              files: z
                .array(
                  z
                    .object({
                      path: z.string().min(1).max(2048),
                      expectedRevision: z.string().max(128),
                      contents: z
                        .string()
                        .max(4 * 1024 * 1024)
                        .nullable(),
                    })
                    .strict(),
                )
                .min(1)
                .max(256),
            })
            .strict(),
          z
            .object({
              kind: z.literal('publish'),
              files: z
                .array(
                  z
                    .object({
                      projectRelativePath: z.string(),
                      stagedRelativePath: z.string(),
                      sourceRevision: z.string(),
                    })
                    .strict(),
                )
                .min(1)
                .max(2000),
            })
            .strict(),
          z
            .object({
              kind: z.literal('move'),
              moves: z
                .array(z.object({ fromPath: z.string(), toPath: z.string() }).strict())
                .min(1)
                .max(128),
            })
            .strict(),
          z
            .object({
              kind: z.literal('trash'),
              projectRelativePaths: z.array(z.string()).max(2000),
            })
            .strict(),
          z
            .object({
              kind: z.literal('restore'),
              moves: z
                .array(
                  z
                    .object({ projectRelativePath: z.string(), trashRelativePath: z.string() })
                    .strict(),
                )
                .max(2000),
            })
            .strict(),
        ])
        .optional(),
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('resolveSaveUnits'),
      expectedRevision: z.number().int().nonnegative(),
      saveUnitIds: z.array(z.string().min(1).max(2048)).min(1).max(2100),
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('restoreConflicts'),
      expectedRevision: z.number().int().nonnegative(),
      conflicts: z.record(z.string(), z.array(z.string().startsWith('/'))),
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('useDiskOwners'),
      expectedRevision: z.number().int().nonnegative(),
      pathsByOwner: z.record(z.string(), z.array(z.string().startsWith('/'))),
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('hint'),
      path: z.string().min(1).max(2048),
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('patch'),
      expectedRevision: z.number().int().nonnegative(),
      patches: z
        .array(
          z
            .object({
              operation: z.enum(['add', 'replace', 'remove']),
              path: z.string().max(2048),
              value: z.unknown().optional(),
            })
            .strict(),
        )
        .max(2100),
      diskPreconditions: z.record(z.string(), z.string()).optional(),
      layoutCopySources: z.record(z.string(), z.string()).optional(),
      knownDiagnosticsGeneration: z.number().int().nonnegative().optional(),
    })
    .strict(),
  z
    .object({
      requestId: z.number().int().positive(),
      operation: z.literal('save'),
      diskRevision: z.string().max(128),
    })
    .strict(),
]);

export type NativeAuthoringEvent = z.infer<typeof nativeAuthoringEventSchema>;
export type NativeAuthoringCommand = z.infer<typeof nativeAuthoringCommandSchema>;
export type NativeAssetTransition = Extract<
  NativeAuthoringCommand,
  { operation: 'saveOwners' }
>['assetTransition'];
export type NativeAuthoringPreparation = z.infer<typeof nativeAuthoringPreparationSchema>;
export type NativeAuthoringCleanValidation = z.infer<typeof nativeAuthoringCleanValidationSchema>;
