import type {
  TemplateCompatibilityRequirements,
  TemplateCompatibilityResult,
  TemplateDescriptor,
} from './platform-export-contracts';

interface SpatialNodeFeatures {
  children?: SpatialNodeFeatures[];
  transform?: { billboard?: string };
  camera?: { projection: string };
  inputRegion?: { shape: string };
  inputRegions?: { shape: string }[];
  mesh?: unknown;
  model?: unknown;
}

export function spatialRequiredFeatures(
  stages: readonly { space: string; nodes: readonly SpatialNodeFeatures[] }[],
  compositions: readonly { nodes: readonly SpatialNodeFeatures[] }[],
  assets: Readonly<Record<string, { modelVrm?: { hasBoneTracks: boolean } }>> = {},
): string[] {
  let spatial = stages.some((stage) => stage.space === 'world-3d');
  let model = false;
  let ozz = false;
  let vrm = false;
  const pending = [...stages, ...compositions].flatMap(({ nodes }) => nodes);
  while (pending.length > 0) {
    const node = pending.pop()!;
    if (node.model) {
      model = true;
      spatial = true;
      const attachment = node.model as { asset?: { id?: string }; requiresModelVrm?: boolean };
      const capability = attachment.asset?.id ? assets[attachment.asset.id]?.modelVrm : undefined;
      if (capability || attachment.requiresModelVrm) vrm = true;
      if (capability?.hasBoneTracks) ozz = true;
      const clipCount =
        typeof node.model === 'object' && node.model !== null && 'ozzClipCount' in node.model
          ? (node.model as { ozzClipCount?: number }).ozzClipCount
          : 0;
      const catalog = (node.model as { playbackCatalog?: { clips: { channels: unknown[] }[] } })
        .playbackCatalog;
      if (catalog ? catalog.clips.some((clip) => clip.channels.length > 0) : (clipCount ?? 0) > 0)
        ozz = true;
    }
    const billboard = node.transform?.billboard;
    if (
      node.mesh ||
      (billboard && billboard !== 'none') ||
      (node.camera && node.camera.projection !== 'canvas-2d') ||
      node.inputRegion?.shape === 'box' ||
      node.inputRegions?.some((region) => region.shape === 'box')
    )
      spatial = true;
    for (const child of node.children ?? []) pending.push(child);
  }
  if (model)
    return [
      'model-3d',
      ...(ozz ? ['model-3d-ozz'] : []),
      ...(vrm ? ['model-3d-vrm'] : []),
      'spatial-3d',
    ];
  return spatial ? ['spatial-3d'] : [];
}

export function evaluateTemplateCompatibility(
  descriptor: TemplateDescriptor,
  requirements: TemplateCompatibilityRequirements,
): TemplateCompatibilityResult {
  const diagnostics: TemplateCompatibilityResult['diagnostics'] = [];
  const add = (code: string, path: string, message: string) =>
    diagnostics.push({ code, path, message });
  const profile = requirements.profile;
  if (descriptor.platform !== profile.target)
    add(
      'template-platform-mismatch',
      '/platform',
      `Template targets ${descriptor.platform}, not ${profile.target}.`,
    );
  if (descriptor.architecture !== profile.architecture)
    add(
      'template-architecture-mismatch',
      '/architecture',
      `Template architecture ${descriptor.architecture} does not match ${profile.architecture}.`,
    );
  if (descriptor.buildFlavor !== profile.buildFlavor)
    add(
      'template-flavor-mismatch',
      '/buildFlavor',
      `Template flavor ${descriptor.buildFlavor} does not match ${profile.buildFlavor}.`,
    );
  if (descriptor.playerVariant !== (profile.playerVariant ?? 'standard'))
    add(
      'template-variant-mismatch',
      '/playerVariant',
      `Player variant ${descriptor.playerVariant} does not match ${profile.playerVariant ?? 'standard'}.`,
    );
  if (!descriptor.packageAccessModes.includes(profile.packageAccess))
    add(
      'template-package-access-mismatch',
      '/packageAccessModes',
      `Template does not support package access mode '${profile.packageAccess}'.`,
    );
  if (requirements.compiledProjectFormatVersion !== descriptor.compiledProjectFormatVersion)
    add(
      'template-compiled-project-format-mismatch',
      '/compiledProjectFormatVersion',
      'Template does not support this compiled project format.',
    );
  if (requirements.playerRuntimeApiVersion !== descriptor.playerRuntimeApiVersion)
    add(
      'template-player-runtime-api-mismatch',
      '/playerRuntimeApiVersion',
      'Template does not support this player runtime API.',
    );
  for (const value of requirements.shaderVariants)
    if (!descriptor.shaderVariants.includes(value))
      add(
        'template-shader-variant-mismatch',
        '/shaderVariants',
        `Template is missing shader variant '${value}'.`,
      );
  for (const value of requirements.graphicsBackends)
    if (!descriptor.graphicsBackends.includes(value))
      add(
        'template-renderer-mismatch',
        '/graphicsBackends',
        `Template is missing graphics backend '${value}'.`,
      );
  for (const value of requirements.capabilities)
    if (!descriptor.capabilities.includes(value))
      add(
        'template-capability-mismatch',
        '/capabilities',
        `Template does not support capability '${value}'.`,
      );
  for (const value of requirements.requiredFeatures)
    if (!descriptor.compiledFeatures.includes(value))
      add(
        'template-feature-mismatch',
        '/compiledFeatures',
        `Template is missing compiled feature '${value}'.`,
      );
  if (profile.target === 'web') {
    const requiredThreadingFeature = profile.web.threaded ? 'web-threads' : 'web-single-threaded';
    if (!descriptor.compiledFeatures.includes(requiredThreadingFeature))
      add(
        'template-web-threading-mismatch',
        '/compiledFeatures',
        `Template is missing required Web build feature '${requiredThreadingFeature}'.`,
      );
  }
  if (profile.target === 'android') {
    const android = descriptor.android;
    if (!android)
      add(
        'template-android-contract-missing',
        '/android',
        'Android template is missing its platform contract.',
      );
    else {
      if (!android.supportedAbis.includes(profile.android.abi))
        add(
          'template-android-abi-mismatch',
          '/android/supportedAbis',
          `Template does not support ABI '${profile.android.abi}'.`,
        );
      const artifacts =
        profile.android.artifact === 'both'
          ? (['apk', 'aab'] as const)
          : [profile.android.artifact];
      for (const artifact of artifacts)
        if (!android.artifactKinds.includes(artifact))
          add(
            'template-android-artifact-mismatch',
            '/android/artifactKinds',
            `Template does not support Android artifact '${artifact}'.`,
          );
      if (!android.packageAccessModes.includes(profile.packageAccess))
        add(
          'template-android-package-access-mismatch',
          '/android/packageAccessModes',
          `Android template does not support package access mode '${profile.packageAccess}'.`,
        );
      if (
        profile.android.minSdk < android.minimumSdk.minimum ||
        profile.android.minSdk > android.minimumSdk.maximum
      )
        add(
          'template-android-sdk-mismatch',
          '/android/minimumSdk',
          `Requested minimum SDK ${profile.android.minSdk} is outside the template range ${android.minimumSdk.minimum}-${android.minimumSdk.maximum}.`,
        );
    }
  }
  if (
    requirements.host &&
    descriptor.host.assembly !== 'any' &&
    descriptor.host.assembly !== requirements.host.platform
  )
    add(
      'template-host-mismatch',
      '/host/assembly',
      `Template assembly requires a ${descriptor.host.assembly} host.`,
    );
  if (requirements.host && descriptor.host.requiresToolchain && profile.target !== 'android')
    for (const tool of descriptor.host.tools)
      if (!requirements.host.availableTools.includes(tool))
        add('template-toolchain-missing', '/host/tools', `Required tool '${tool}' is unavailable.`);
  return { compatible: diagnostics.length === 0, diagnostics };
}
