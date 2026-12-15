import { z } from 'zod';

export const WORKING_VALIDATION_PROTOCOL_VERSION = 1;
// A logical request consists of one or more frames. The high bit indicates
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
  };
  const encoder = new TextEncoder();
  return [
    encoder.encode(JSON.stringify(envelope).slice(0, -1) + ',"changes":'),
    target.payload,
    encoder.encode('}'),
  ];
}
