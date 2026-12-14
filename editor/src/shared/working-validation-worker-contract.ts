import { z } from 'zod';

export const WORKING_VALIDATION_PROTOCOL_VERSION = 1;
// A logical request consists of one or more frames. The high bit indicates
// that another frame follows; the remaining bits encode the payload length.
export const WORKING_VALIDATION_REQUEST_CONTINUATION = 0x80000000;
export const WORKING_VALIDATION_MAX_REQUEST_BYTES = 32 * 1024 * 1024;
export const WORKING_VALIDATION_MAX_RESPONSE_BYTES = 16 * 1024 * 1024;

const revision = z.number().int().nonnegative();
const identity = z.string().min(1);
const sourceMap = z.record(z.string(), z.string());
const domain = <T extends z.ZodType>(data: T) => z.object({ digest: identity, data }).strict();
const fullDomains = z
  .object({
    completeProject: domain(z.record(z.string(), z.unknown()).nullable()),
    sourceRevisions: domain(sourceMap),
    overlays: domain(sourceMap),
    deletions: domain(z.array(z.string())),
  })
  .strict();

export const workingValidationProjectionSchema = z
  .object({
    workingRevision: revision,
    semanticValid: z.boolean(),
    entrypointConfigured: z.boolean(),
    sourceWatchEpoch: revision,
    projectionId: identity,
    domains: fullDomains,
  })
  .strict();
export type WorkingValidationProjection = z.infer<typeof workingValidationProjectionSchema>;

const unchanged = z.literal('unchanged');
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
      knownDiagnosticsId: identity.nullable().optional(),
      domains: z
        .object({
          completeProject: fullDomains.shape.completeProject.or(unchanged),
          sourceRevisions: fullDomains.shape.sourceRevisions.or(unchanged),
          overlays: fullDomains.shape.overlays.or(unchanged),
          deletions: fullDomains.shape.deletions.or(unchanged),
        })
        .strict(),
    })
    .strict(),
  z.object({ ...protocol, type: z.literal('shutdown') }).strict(),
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
    status: z.enum(['ok', 'resync-required', 'error']),
    acknowledgedProjectionId: identity.nullable(),
    diagnostics: z.array(workingValidationDiagnosticSchema),
    diagnosticsId: identity.optional(),
    diagnosticsUnchanged: z.literal(true).optional(),
    work: z.record(z.string(), revision).optional(),
    error: z.string().optional(),
  })
  .strict();
export type WorkingValidationAck = z.infer<typeof workingValidationAckSchema>;

// The caller passes only the last acknowledged projection, never the last
// enqueued edit. The worker may explicitly request a full resynchronization.
export function workingValidationRequest(
  requestId: string,
  target: WorkingValidationProjection,
  acknowledged: WorkingValidationProjection | null,
  includeWorkCounters = false,
  knownDiagnosticsId?: string | null,
): Extract<WorkingValidationRequest, { type: 'validate' }> {
  const choose = <K extends keyof WorkingValidationProjection['domains']>(key: K) =>
    acknowledged?.domains[key].digest === target.domains[key].digest
      ? ('unchanged' as const)
      : target.domains[key];
  return {
    protocolVersion: WORKING_VALIDATION_PROTOCOL_VERSION,
    type: 'validate',
    requestId,
    baseProjectionId: acknowledged?.projectionId ?? null,
    targetProjectionId: target.projectionId,
    workingRevision: target.workingRevision,
    semanticValid: target.semanticValid,
    entrypointConfigured: target.entrypointConfigured,
    sourceWatchEpoch: target.sourceWatchEpoch,
    includeWorkCounters,
    ...(knownDiagnosticsId !== undefined ? { knownDiagnosticsId } : {}),
    domains: {
      completeProject: choose('completeProject'),
      sourceRevisions: choose('sourceRevisions'),
      overlays: choose('overlays'),
      deletions: choose('deletions'),
    },
  };
}
