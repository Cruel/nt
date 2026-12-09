import type { NativeProjectValidationResponse } from '../../shared/editor-tooling';
import type { NovelTeaElectronApi } from '../../shared/electron-api';

type Validate = NovelTeaElectronApi['nativeProjectValidate'];

/** Provide the same revision-pinned envelope as the real IPC boundary. */
export function nativeValidationReply(
  projectSessionId: string,
  workingRevision: number,
  projectionRevision: number,
  overrides: Partial<NativeProjectValidationResponse> = {},
): NativeProjectValidationResponse {
  return {
    ok: true,
    success: true,
    diagnostics: [],
    projectSessionId,
    workingRevision,
    projectionRevision,
    projectionId: 'fixture-projection',
    semanticValid: true,
    compiledEligible: true,
    validationStatus: 'complete',
    ...overrides,
  };
}

export function installNativeValidationFixture(
  validate: (...args: Parameters<Validate>) => Promise<Partial<NativeProjectValidationResponse>>,
) {
  Object.defineProperty(window.noveltea, 'nativeProjectValidate', {
    configurable: true,
    writable: true,
    value: async (...args: Parameters<Validate>) =>
      nativeValidationReply(args[0], args[1], args[3] ?? args[1], await validate(...args)),
  });
}
