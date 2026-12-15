import type { PackageExportOptions } from '../editor-tooling';
import type { AssetKind } from './authoring-assets';

// Display-only export result types. The complete private Prepared Runtime
// Artifact is owned and consumed by native code, not the renderer.
export interface ExportFileEntry {
  expectedSha256?: string;
  source: string;
  packagePath: string;
  storage: 'auto' | 'stored' | 'compressed';
  assetId: string;
  kind: AssetKind | 'script-source' | 'shader-source' | 'prepared-media' | 'prepared-model-image';
}

export interface ExportManifestPreview {
  projectName: string;
  projectVersion: string;
  entryCount: number;
  assetCount: number;
  shaderVariants: string[];
  requiredShaderBinaryPaths: string[];
  display: NonNullable<PackageExportOptions['display']>;
  accessibility: NonNullable<PackageExportOptions['accessibility']>;
  platform: NonNullable<PackageExportOptions['platform']>;
}
