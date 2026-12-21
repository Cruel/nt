import path from 'node:path';
import type { PlayVideoQualityMode } from '../../shared/project-schema/authoring-video';
import type { ShaderVariant } from '../../shared/shader-variants';
import type { EnginePreviewServer } from '../engine-preview-server';
import type { NativeEditorSessionController } from './native-editor-session-controller';

// The sole Play publication seam. Only the scoped capability and diagnostics
// leave main; a failed final generation fence relinquishes the native lease.
export async function publishNativeRuntimePreview(
  controller: Pick<NativeEditorSessionController, 'prepareRuntime'>,
  server: EnginePreviewServer,
  projectRoot: string,
  projectSessionId: string,
  expectedRevision: number,
  shaderVariant: ShaderVariant,
  previewLocale: string | null,
  videoQuality?: PlayVideoQualityMode,
  profileId?: string | null,
) {
  server.setProjectFilePath(path.join(projectRoot, 'project.yaml'), projectSessionId);
  const expectedGeneration = server.captureFocusedGeneration(projectSessionId);
  const result = await controller.prepareRuntime(
    projectSessionId,
    expectedRevision,
    shaderVariant,
    previewLocale,
    videoQuality,
    profileId,
    videoQuality !== 'export',
  );
  if (result.status !== 'prepared') return result;
  let artifactHandle: string | undefined;
  try {
    artifactHandle = await server.registerRuntimeArtifact({
      projectSessionId,
      expectedGeneration,
      lease: result.lease,
      release: result.release,
    });
    await result.assertPublicationCurrent();
    return {
      status: 'prepared' as const,
      artifactHandle,
      sourceFingerprint: result.lease.sourceFingerprint,
      diagnostics: result.lease.diagnostics,
    };
  } catch (error) {
    if (artifactHandle) await server.releaseRuntimeArtifact(artifactHandle);
    else await result.release();
    throw error;
  }
}
