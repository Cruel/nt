import { z } from 'zod';
import type { ShaderVariant } from './shader-variants';

// This contract is also loaded directly by Node's native TypeScript runner.
const shaderVariantSchema = z.enum(['glsl-330', 'essl-300', 'metal'] satisfies ShaderVariant[]);
const playVideoQualitySchema = z.enum(['editor', 'export']);

export const WORKING_VALIDATION_PROTOCOL_VERSION = 1;
// A logical request or response consists of one or more frames. The high bit indicates
// that another frame follows; the remaining bits encode the payload length.
export const WORKING_VALIDATION_REQUEST_CONTINUATION = 0x80000000;
export const WORKING_VALIDATION_MAX_REQUEST_BYTES = 32 * 1024 * 1024;
export const WORKING_VALIDATION_MAX_RESPONSE_BYTES = 16 * 1024 * 1024;

const revision = z.number().int().nonnegative();
const identity = z.string().min(1);
const generationMetadata = {
  workingRevision: revision,
  semanticValid: z.boolean(),
  entrypointConfigured: z.boolean(),
  sourceWatchEpoch: revision,
  baseProjectionId: identity.nullable(),
};
export const workingValidationProjectionSchema = z
  .object({
    ...generationMetadata,
    status: z.literal('ok'),
    projectionId: identity,
  })
  .strict();
export type WorkingValidationProjection = z.infer<typeof workingValidationProjectionSchema>;
export const workingValidationOfferSchema = z.discriminatedUnion('status', [
  workingValidationProjectionSchema.extend({ payload: z.instanceof(Uint8Array) }),
  z
    .object({
      ...generationMetadata,
      status: z.literal('invalid'),
      projectionId: z.null(),
      payload: z.instanceof(Uint8Array),
    })
    .strict(),
  z
    .object({
      ...generationMetadata,
      status: z.literal('resync-required'),
      projectionId: z.null(),
      payload: z.instanceof(Uint8Array),
    })
    .strict(),
]);
export type WorkingValidationOffer = z.infer<typeof workingValidationOfferSchema>;
export type AdmittedWorkingValidationOffer = Extract<WorkingValidationOffer, { status: 'ok' }>;

const protocol = { protocolVersion: z.literal(WORKING_VALIDATION_PROTOCOL_VERSION) };
export const workingRuntimePreparationSchema = z
  .object({
    shaderVariant: shaderVariantSchema,
    previewLocale: identity.nullable(),
    videoQuality: playVideoQualitySchema.optional(),
    profileId: identity.nullable().optional(),
    deferUnreadyVideos: z.boolean().optional(),
  })
  .strict();
export type WorkingRuntimePreparation = z.infer<typeof workingRuntimePreparationSchema>;
export const workingExportAssessmentRequestSchema = z
  .object({ profileId: identity.nullable() })
  .strict();
export type WorkingExportAssessmentRequest = z.infer<typeof workingExportAssessmentRequestSchema>;
export const workingTestOperationSchema = z
  .object({ testId: identity.nullable(), execute: z.boolean() })
  .strict()
  .refine((operation) => operation.testId !== null || operation.execute);
export type WorkingTestOperation = z.infer<typeof workingTestOperationSchema>;

export const workingValidationRequestSchema = z.discriminatedUnion('type', [
  z
    .object({
      ...protocol,
      type: z.literal('init'),
      projectRoot: identity,
      sessionId: identity,
    })
    .strict(),
  z
    .object({
      ...protocol,
      type: z.literal('validate'),
      requestId: identity,
      baseProjectionId: identity.nullable(),
      targetProjectionId: identity,
      workingRevision: revision,
      semanticValid: z.boolean(),
      entrypointConfigured: z.boolean(),
      sourceWatchEpoch: revision,
      includeWorkCounters: z.boolean().optional(),
      includePrediction: z.boolean().optional(),
      includeTestCatalog: z.boolean().optional(),
      runtimePreparation: workingRuntimePreparationSchema.optional(),
      exportAssessment: workingExportAssessmentRequestSchema.optional(),
      testOperation: workingTestOperationSchema.optional(),
      knownDiagnosticsId: identity.nullable().optional(),
      changes: z
        .object({
          replacements: z.record(z.string(), z.unknown()),
          removals: z.array(z.string()),
        })
        .strict(),
    })
    .strict(),
  z.object({ ...protocol, type: z.literal('shutdown') }).strict(),
  z.object({ ...protocol, type: z.literal('cancel'), requestId: identity }).strict(),
  z
    .object({
      ...protocol,
      type: z.literal('releaseRuntimeArtifact'),
      requestId: identity,
      leaseId: identity,
    })
    .strict(),
]);
export type WorkingValidationRequest = z.infer<typeof workingValidationRequestSchema>;

export const workingValidationDiagnosticSchema = z
  .object({
    code: z.string(),
    path: z.string(),
    message: z.string(),
    severity: z.enum(['error', 'warning', 'info']),
    sourcePath: z.string().optional(),
    line: z.number().int().positive().optional(),
    column: z.number().int().positive().optional(),
  })
  .strict();
export type WorkingValidationDiagnostic = z.infer<typeof workingValidationDiagnosticSchema>;

const runtimeArtifactDiagnosticSchema = workingValidationDiagnosticSchema.extend({
  category: z.string().optional(),
  boundaries: z.array(z.enum(['authoring', 'runtime-package', 'platform-export'])).optional(),
  ownerPaths: z.array(z.string()).optional(),
});
export const workingRuntimeArtifactSchema = z.discriminatedUnion('status', [
  z
    .object({
      status: z.literal('prepared'),
      leaseId: identity,
      artifactId: identity,
      root: identity,
      manifestPath: identity,
      sourceFingerprint: identity,
      diagnosticCount: z.number().int().nonnegative(),
      diagnosticsPath: identity,
      diagnostics: z.array(runtimeArtifactDiagnosticSchema),
    })
    .strict(),
  z
    .object({ status: z.literal('blocked'), diagnostics: z.array(runtimeArtifactDiagnosticSchema) })
    .strict(),
]);
export type WorkingRuntimeArtifact = z.infer<typeof workingRuntimeArtifactSchema>;
export type WorkingRuntimeArtifactLease = Extract<WorkingRuntimeArtifact, { status: 'prepared' }>;

const exportSummarySchema = z
  .object({
    sourceFingerprint: identity,
    manifestPreview: z
      .object({ projectName: z.string(), projectVersion: z.string(), entryCount: revision })
      .strict(),
    fileCount: revision,
    requiredFeatures: z.array(z.string()),
    excludedUnusedAssetCount: revision,
    localization: z
      .object({
        includedLocales: z.array(z.string()),
        sourceFallback: z.object({ messageCount: revision, assetCount: revision }).strict(),
      })
      .strict(),
  })
  .strict();
export type NativeExportSummary = z.infer<typeof exportSummarySchema>;
export const workingExportAssessmentSchema = z.discriminatedUnion('status', [
  z
    .object({
      status: z.literal('prepared'),
      summary: exportSummarySchema,
      diagnostics: z.array(runtimeArtifactDiagnosticSchema),
    })
    .strict(),
  z
    .object({ status: z.literal('blocked'), diagnostics: z.array(runtimeArtifactDiagnosticSchema) })
    .strict(),
]);
const testDiagnosticSchema = runtimeArtifactDiagnosticSchema.extend({
  code: z.string().optional(),
});
export const workingTestResponseSchema = z
  .object({
    ok: z.boolean(),
    success: z.boolean().optional(),
    report: z.unknown().optional(),
    error: z.string().optional(),
    diagnostics: z.array(testDiagnosticSchema).default([]),
    compiledProjectAdmissionRejected: z.literal(true).optional(),
  })
  .strict();
export type WorkingTestResponse = z.infer<typeof workingTestResponseSchema>;
const workingTestResultSchema = z.discriminatedUnion('status', [
  z.object({ status: z.literal('ready') }).strict(),
  z.object({ status: z.literal('blocked'), diagnostics: z.array(testDiagnosticSchema) }).strict(),
  z
    .object({
      status: z.literal('executed'),
      responsePath: identity,
    })
    .strict(),
]);
export type WorkingTestResult = z.infer<typeof workingTestResultSchema>;

export const workingTestProgressSchema = z
  .object({
    ...protocol,
    type: z.literal('testProgress'),
    requestId: identity,
    completed: revision,
    total: revision,
    testId: identity.nullable(),
  })
  .strict()
  .refine((progress) =>
    progress.testId === null
      ? progress.completed === progress.total
      : progress.completed < progress.total,
  );
export type WorkingTestProgress = z.infer<typeof workingTestProgressSchema>;

export const workingValidationAckSchema = z
  .object({
    ...protocol,
    requestId: z.string(),
    status: z.enum(['ok', 'superseded', 'resync-required', 'error']),
    acknowledgedProjectionId: identity.nullable(),
    diagnostics: z.array(workingValidationDiagnosticSchema),
    diagnosticsId: identity.optional(),
    diagnosticsUnchanged: z.literal(true).optional(),
    // The native-only Node certification harness imports this protocol
    // directly. Main validates the complete compiled index before projection.
    prediction: z.record(z.string(), z.unknown()).nullable().optional(),
    testCatalog: z.record(z.string(), z.unknown()).optional(),
    runtimeArtifact: workingRuntimeArtifactSchema.optional(),
    exportAssessment: workingExportAssessmentSchema.optional(),
    testResult: workingTestResultSchema.optional(),
    releasedRuntimeArtifact: z.boolean().optional(),
    work: z.record(z.string(), revision).optional(),
    error: z.string().optional(),
  })
  .strict();
export type WorkingValidationAck = z.infer<typeof workingValidationAckSchema>;

// Only the small envelope is serialized in JavaScript. The native changes
// already contain a complete JSON value; never parse or stringify them here.
export function workingValidationRequestParts(
  requestId: string,
  target: AdmittedWorkingValidationOffer,
  includeWorkCounters = false,
  knownDiagnosticsId?: string | null,
  includePrediction = false,
  runtimePreparation?: WorkingRuntimePreparation,
  testOperation?: WorkingTestOperation,
  exportAssessment?: WorkingExportAssessmentRequest,
): Uint8Array[] {
  const envelope = {
    protocolVersion: WORKING_VALIDATION_PROTOCOL_VERSION,
    type: 'validate',
    requestId,
    baseProjectionId: target.baseProjectionId,
    targetProjectionId: target.projectionId,
    workingRevision: target.workingRevision,
    semanticValid: target.semanticValid,
    entrypointConfigured: target.entrypointConfigured,
    sourceWatchEpoch: target.sourceWatchEpoch,
    includeWorkCounters,
    ...(knownDiagnosticsId !== undefined ? { knownDiagnosticsId } : {}),
    ...(includePrediction ? { includePrediction: true } : {}),
    ...(runtimePreparation ? { runtimePreparation } : {}),
    ...(exportAssessment ? { exportAssessment } : {}),
    ...(testOperation ? { testOperation } : {}),
  };
  const encoder = new TextEncoder();
  return [
    encoder.encode(JSON.stringify(envelope).slice(0, -1) + ',"changes":'),
    target.payload,
    encoder.encode('}'),
  ];
}
