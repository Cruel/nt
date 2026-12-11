import { z } from 'zod';

export const workingValidationFailureCodeSchema = z.enum([
  'editor.native-validation.failed',
  'editor.native-validation.payload-too-large',
  'editor.native-validation.source-conflict',
  'editor.native-validation.source-generation-unproved',
]);
export type WorkingValidationFailureCode = z.infer<typeof workingValidationFailureCodeSchema>;

export class WorkingValidationError extends Error {
  constructor(
    readonly code: WorkingValidationFailureCode,
    message: string,
  ) {
    super(message);
  }
}

// N-API errors carry a machine-readable code independently of their message.
export function workingValidationFailureCode(error: unknown): WorkingValidationFailureCode {
  const parsed = workingValidationFailureCodeSchema.safeParse(
    error instanceof Error && 'code' in error ? error.code : undefined,
  );
  return parsed.success ? parsed.data : 'editor.native-validation.failed';
}

export function workingValidationSourceConflict(message: string): WorkingValidationError {
  return new WorkingValidationError('editor.native-validation.source-conflict', message);
}
