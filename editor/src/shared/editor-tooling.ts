import type { SourceRevisionDigest } from './project-text-sources';

export type ToolSeverity = 'info' | 'warning' | 'error';
export type EditorValidationAuthority = 'disk-authoritative' | 'session-local';
/** A diagnostic's validation/observation source, not proof that an edit caused it. */
export type DiagnosticObservedAgainst = 'working' | 'disk' | 'working-file';
export type WorkingSourceRepresentations = Record<string, 'file' | 'deleted' | 'pending-only'>;

export type ToolDiagnosticNavigation = {
  kind: 'interactable-instance-property';
  instanceId: string;
  propertyId: string;
};

export interface ToolDiagnostic {
  code?: string;
  severity: ToolSeverity;
  path: string;
  message: string;
  category?: string;
  sourcePath?: string;
  line?: number;
  column?: number;
  ownerPaths?: readonly string[];
  observedAgainst?: DiagnosticObservedAgainst;
  navigation?: ToolDiagnosticNavigation;
}

/** Exact native working source for invalid dirty owners, exposed for editing only.
 * Native owns Save, validation and the durable recovery journal. */
export type NativeRecoveredInvalidDrafts = Record<string, unknown>;

export interface OpenProjectResponse {
  ok: boolean;
  success: boolean;
  contentProject?: unknown;
  savedContentProject?: unknown;
  editorState?: import('./project-schema/editor-project-state').EditorProjectState;
  repairs?: never[];
  recoveryFileRevisions?: Record<string, SourceRevisionDigest | 'absent'>;
  scriptSourcePaths?: Record<string, string>;
  diagnostics: ToolDiagnostic[];
  error?: string;
  projectPath: string;
  projectFilePath: string;
  projectSessionId?: string;
  /** Main-owned, pre-admission capability for a failed Project Candidate only. */
  repairCandidateId?: string;
  repairCandidateRecognition?: 'strong' | 'weak';
  /** Present only in explicit native-edit certification launches. */
  nativeWorkingRevision?: number;
  /** Native-authenticated dirty source owners after Open/recovery replay. */
  nativeDirtyOwnerPaths?: import('./native-dirty-owner-paths').NativeDirtyOwnerPaths;
  /** Native-only acknowledged working content restored from a local replay checkpoint. */
  nativeRecoveredContentProject?: unknown;
  nativeRecoveredConflicts?: Record<string, { paths: string[]; revision: string }>;
  /** Native-owned raw working records omitted from the valid typed projection.
   * Renderer may show them for editing only; native Save/validation stay authoritative. */
  nativeRecoveredInvalidDrafts?: NativeRecoveredInvalidDrafts;
}

export interface SaveProjectEditorMetadataResponse {
  ok: boolean;
  success: boolean;
  diagnostics: ToolDiagnostic[];
  editorState?: import('./project-schema/editor-project-state').EditorProjectState;
  error?: string;
}

export interface ValidationResponse {
  ok: boolean;
  success: boolean;
  diagnostics: ToolDiagnostic[];
  error?: string;
}

export type NativeValidationStatus =
  | 'pending'
  | 'skipped-stage1'
  | 'complete'
  | 'failed'
  | 'superseded';

export interface NativeProjectValidationResponse extends ValidationResponse {
  projectSessionId: string;
  workingRevision: number;
  projectionRevision: number;
  projectionId: string | null;
  semanticValid: boolean;
  compiledEligible: boolean;
  validationStatus: NativeValidationStatus;
  diagnosticsId?: string;
  diagnosticsUnchanged?: true;
  prediction?: import('./flow-prediction-tooling').FlowPredictionToolingProjection | null;
}

/** Spatial evidence is emitted only by Test playback, never Project validation. */
export type SpatialClickabilityReport =
  | {
      verdict: 'verified';
      witness: { x: number; y: number };
      warning?: { code: 'test.spatial.provisional'; message: string };
    }
  | { verdict: 'proven-unreachable' }
  | {
      verdict: 'inconclusive';
      warning: { code: 'test.spatial.inconclusive'; message: string };
    };

/** Current-generation, report-free progress for an authored Test operation. */
export interface NativeTestProgress {
  projectSessionId: string;
  workingRevision: number;
  requestedTestId: string | null;
  testId: string | null;
  completed: number;
  total: number;
}

export interface PlaybackReportResponse {
  ok: boolean;
  success?: boolean;
  report?: unknown;
  diagnostics: ToolDiagnostic[];
  error?: string;
}

export interface PackageExportOptions {
  kind?: 'runtime' | 'editable';
  projectName?: string;
  projectVersion?: string;
  createdBy?: string;
  includeChecksums?: boolean;
  stripShaderSources?: boolean;
  shaderAssetRoot?: string;
  shaderVariants?: string[];
  shaderMaterialMetadata?: unknown;
  requiredShaderBinaryPaths?: string[];
  assetRoots?: Array<{ root: string; packagePrefix?: string }>;
  fileEntries?: Array<{
    source: string;
    packagePath: string;
    expectedSha256?: string;
    storage?: 'auto' | 'stored' | 'compressed';
  }>;
  textEntries?: Array<{
    text: string;
    packagePath: string;
    storage?: 'auto' | 'stored' | 'compressed';
  }>;
  requiredSeekablePaths?: string[];
  display?: {
    reference_resolution: { width: number; height: number };
    world_raster_policy: 'capped' | 'native';
    bar_color: string;
  };
  accessibility?: {
    ui_scale: { enabled: boolean; minimum: number; maximum: number };
    text_scale: { enabled: boolean; minimum: number; maximum: number };
  };
  platform?: {
    orientation: 'landscape' | 'portrait';
    desktop: { initialWidth: number; initialHeight: number; arguments: string[] };
    web: { orientation: 'landscape' | 'portrait'; query: string };
    android: {
      orientation: 'landscape' | 'portrait';
      gradleProperty: string;
      screenOrientation: 'sensorLandscape' | 'sensorPortrait';
    };
  };
}

export interface PackageExportResponse {
  ok: boolean;
  success: boolean;
  diagnostics: ToolDiagnostic[];
  manifest?: unknown;
  byteCount?: number;
  checksums?: Record<string, string>;
  error?: string;
}

export interface PackagePreviewResponse {
  ok: boolean;
  success: boolean;
  diagnostics: ToolDiagnostic[];
  packagePath?: string;
  error?: string;
}

export interface ShaderCompileOptions {
  projectRoot?: string;
  outputRoot?: string;
  cacheRoot?: string;
  engineShaderRoot?: string;
  forceRebuild?: boolean;
  shaderVariants?: string[];
  /** Editor-only dirty shader buffers staged ahead of persisted Project source. */
  sourceOverlays?: Record<string, string>;
}

export interface ShaderCompileDiagnostic {
  severity: ToolSeverity;
  code?: string;
  shader?: string;
  stage?: string;
  variant?: string;
  sourcePath?: string;
  outputPath?: string;
  commandLine?: string;
  exitCode?: number;
  line?: number;
  message: string;
  path?: string;
}

export interface ShaderReflectedInput {
  name: string;
  kind: 'uniform' | 'sampled-image';
  type: string;
  arraySize: number;
  registerIndex?: number;
  registerCount?: number;
}

export interface ShaderCompileOutput {
  program: string;
  programIdentity: string;
  stage: 'vertex' | 'fragment';
  variant: string;
  sourceIdentity: string;
  dependencies: string[];
  dependencyRevisions: Array<{ identity: string; contentHash: `sha256:${string}` | 'absent' }>;
  outputPath: string;
  runtimePath: string;
  cacheKey: string;
  byteHash: `sha256:${string}`;
  byteSize: number;
  reflectedInputs: ShaderReflectedInput[];
  browserPayload?: string;
  cacheHit: boolean;
}

export interface ShaderCompileResponse {
  ok: boolean;
  success: boolean;
  diagnostics: ShaderCompileDiagnostic[];
  outputs: ShaderCompileOutput[];
  error?: string;
}

export interface SaveProjectResponse {
  commentImpacts?: readonly import('./project-workspace/project-workspace-contracts').ProjectWorkspaceCommentImpact[];
  deletedSourceTexts?: Readonly<Record<string, string>>;
  ok: boolean;
  success: boolean;
  projectPath?: string;
  projectFilePath?: string;
  projectSessionId?: string;
  workspaceRevision?: string;
  fileRevisions?: Record<string, SourceRevisionDigest>;
  contentProject?: unknown;
  editorState?: import('./project-schema/editor-project-state').EditorProjectState;
  scriptSourcePaths?: Record<string, string>;
  assetTrashMoves?: import('./project-asset-audit').ProjectAssetTrashMove[];
  diagnostics?: ToolDiagnostic[];
  error?: string;
}

export type ProjectMutationPathValue = { exists: false } | { exists: true; value: unknown };

export interface ProjectContentSaveRequest {
  commentConfirmation?: { token: string; decision: 'keep' | 'remove' | 'delete' };
  sourceRestorations?: Record<string, string>;
  saveUnitIds: string[];
  affectedPaths: string[];
  baseValueByPath: Record<string, ProjectMutationPathValue>;
  localValueByPath: Record<string, ProjectMutationPathValue>;
  operationLabel: string;
  recoveryFileOwnershipHints?: Record<string, string[]>;
  identityRemap?: Array<{ fromPath: string; toPath: string }>;
  structural?: boolean;
  assetTransition?:
    | { kind: 'trash'; projectRelativePaths: string[] }
    | { kind: 'restore'; moves: import('./project-asset-audit').ProjectAssetTrashMove[] }
    | { kind: 'publish'; projectRelativePaths: string[] }
    | { kind: 'move'; moves: Array<{ fromPath: string; toPath: string }> };
}

export interface ProjectContentSaveResponse {
  commentConfirmationRequired?: boolean;
  commentConfirmationToken?: string;
  commentImpacts?: readonly import('./project-workspace/project-workspace-contracts').ProjectWorkspaceCommentImpact[];
  deletedSourceTexts?: Readonly<Record<string, string>>;
  ok: boolean;
  success: boolean;
  projectPath?: string;
  projectFilePath?: string;
  editorState?: import('./project-schema/editor-project-state').EditorProjectState;
  committedSaveUnitIds?: string[];
  fileRevisions?: Record<string, SourceRevisionDigest | 'absent'>;
  externalValueByPath?: Record<string, ProjectMutationPathValue>;
  scriptSourcePaths?: Record<string, string>;
  assetTrashMoves?: import('./project-asset-audit').ProjectAssetTrashMove[];
  diagnostics?: ToolDiagnostic[];
  error?: string;
}

export interface ProjectWorkspaceCommitOptions {
  requireCommentConfirmation?: boolean;
  commentConfirmation?: ProjectContentSaveRequest['commentConfirmation'];
  sourceRestorations?: Record<string, string>;
  identityRemap?: Array<{ fromPath: string; toPath: string }>;
  expectedFileRevisions: Record<string, SourceRevisionDigest>;
  saveUnitIds?: string[];
  baselineProject?: unknown;
  affectedPaths?: string[];
  operationLabel: string;
  structural?: boolean;
  assetTransition?:
    | { kind: 'trash'; projectRelativePaths: string[] }
    | { kind: 'restore'; moves: import('./project-asset-audit').ProjectAssetTrashMove[] }
    | { kind: 'publish'; projectRelativePaths: string[] }
    | { kind: 'move'; moves: Array<{ fromPath: string; toPath: string }> };
}

export interface CreateProjectRequest {
  projectName: string;
  projectDirectory: string;
}
