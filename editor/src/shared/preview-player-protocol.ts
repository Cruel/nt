import { z } from 'zod';
import { testStepDataSchema } from './project-schema/authoring-tests';

const generation = z.number().int().positive().max(Number.MAX_SAFE_INTEGER);
const count = z.number().int().nonnegative().max(Number.MAX_SAFE_INTEGER);
export const previewPlayerSeedSchema = testStepDataSchema.shape.setProfileState.unwrap();
export type PreviewPlayerSeed = z.infer<typeof previewPlayerSeedSchema>;

export const previewPlayerHandleSchema = z
  .object({
    leaseId: z.string().uuid(),
    transportGeneration: generation,
    sessionGeneration: generation,
    backendGeneration: generation,
  })
  .strict();
export type PreviewPlayerHandle = z.infer<typeof previewPlayerHandleSchema>;

export const previewPlayerOperationSchema = z.discriminatedUnion('type', [
  previewPlayerSeedSchema.extend({ type: z.literal('preview.profile.seed') }),
  z.object({ type: z.literal('preview.profile.reset') }).strict(),
  z
    .object({
      type: z.literal('preview.settings.setVoiceLocale'),
      locale: z
        .string()
        .min(1)
        .max(16 * 1024)
        .nullable(),
    })
    .strict(),
  z.object({ type: z.literal('preview.rollback.inspect') }).strict(),
  z.object({ type: z.literal('preview.rollback.setEnabled'), enabled: z.boolean() }).strict(),
]);
export type PreviewPlayerOperation = z.infer<typeof previewPlayerOperationSchema>;

export const previewRollbackInspectionSchema = z
  .object({
    enabled: z.boolean(),
    canRollback: z.boolean(),
    canRollforward: z.boolean(),
    rollbackDepth: count,
    rollforwardDepth: count,
    retainedBytes: count,
    memoryBudgetBytes: count,
  })
  .strict();
export type PreviewRollbackInspection = z.infer<typeof previewRollbackInspectionSchema>;

const nativeResponseBase = z.object({
  schema: z.literal('noveltea.editor.preview-player-response'),
  version: z.literal(1),
  sessionGeneration: generation,
  backendGeneration: generation,
  diagnostics: z.array(
    z.object({ code: z.string(), message: z.string(), path: z.string() }).strict(),
  ),
});
export const previewPlayerNativeResponseSchema = z.discriminatedUnion('ok', [
  nativeResponseBase
    .extend({
      ok: z.literal(true),
      result: z.union([previewRollbackInspectionSchema, z.object({}).strict()]),
    })
    .strict(),
  nativeResponseBase.extend({ ok: z.literal(false) }).strict(),
]);
export type PreviewPlayerNativeResponse = z.infer<typeof previewPlayerNativeResponseSchema>;

export interface PreviewPlayerResult {
  handle: PreviewPlayerHandle;
  rollback?: PreviewRollbackInspection;
}

export function samePreviewPlayerHandle(a: PreviewPlayerHandle, b: PreviewPlayerHandle): boolean {
  return (
    a.leaseId === b.leaseId &&
    a.transportGeneration === b.transportGeneration &&
    a.sessionGeneration === b.sessionGeneration &&
    a.backendGeneration === b.backendGeneration
  );
}
