import type { NativeExportAssessment } from '../../shared/native-export-assessment';
import type { ProjectValidationDiagnostic } from '../../shared/project-schema/project-diagnostic-projection';

/** A bounded mocked IPC response, not a semantic readiness calculation.
 * Tests that exercise native compilation/package preparation use CTest. */
export function nativeExportAssessmentFixture(
  overrides: Partial<NativeExportAssessment> = {},
): NativeExportAssessment {
  return {
    sourceFingerprint: 'fixture-native-export-generation',
    diagnostics: [],
    runtimeDiagnostics: [],
    runtimeBlockers: [],
    manifestPreview: { projectName: 'Fixture Project', projectVersion: '1.0.0', entryCount: 2 },
    fileCount: 1,
    excludedUnusedAssetCount: 0,
    localization: {
      includedLocales: ['en'],
      sourceFallback: { messageCount: 0, assetCount: 0 },
    },
    ...overrides,
  };
}

export function blockedNativeExportAssessmentFixture(
  issue: ProjectValidationDiagnostic,
): NativeExportAssessment {
  return nativeExportAssessmentFixture({
    diagnostics: [issue],
    runtimeDiagnostics: [issue],
    runtimeBlockers: [issue],
  });
}
