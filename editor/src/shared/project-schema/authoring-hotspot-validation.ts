import { parseAssetData } from './authoring-assets';
import { animationDataSchema } from './authoring-animations';
import { parseInteractableData, type InteractableData } from './authoring-interactables';
import { resolveMaterialData } from './authoring-materials';
import { materialContractRegistry } from './material-contract-registry.generated';
import type { AuthoringProject } from './authoring-project';
import { parseRoomData } from './authoring-rooms';
import type { InteractionSubjectData } from './authoring-features';
import type { HotspotHighlight } from './authoring-hotspots';

export interface HotspotAuthoringDiagnostic {
  severity: 'error' | 'warning' | 'info';
  path: string;
  message: string;
  category: 'Rooms' | 'Interactables';
  code: string;
}

function diagnostic(
  category: HotspotAuthoringDiagnostic['category'],
  path: string,
  message: string,
  code: string,
  severity: HotspotAuthoringDiagnostic['severity'] = 'error',
): HotspotAuthoringDiagnostic {
  return { category, path, message, code, severity };
}

function validateSubject(
  project: AuthoringProject,
  category: HotspotAuthoringDiagnostic['category'],
  subject: InteractionSubjectData,
  path: string,
): HotspotAuthoringDiagnostic[] {
  if (subject.kind === 'character')
    return project.characters[subject.character.$ref.id]
      ? []
      : [
          diagnostic(
            category,
            `${path}/character/$ref`,
            `Missing Character '${subject.character.$ref.id}'.`,
            'hotspot.authoring.target.character-missing',
          ),
        ];
  if (subject.kind === 'interactable')
    return project.interactableInstances[subject.interactable.$ref.id]
      ? []
      : [
          diagnostic(
            category,
            `${path}/interactable/$ref`,
            `Missing Interactable Instance '${subject.interactable.$ref.id}'.`,
            'hotspot.authoring.target.interactable-missing',
          ),
        ];
  const feature = subject.feature;
  if (feature.ownerKind === 'room') {
    const room = parseRoomData(project.rooms[feature.room.$ref.id]?.data);
    if (!room)
      return [
        diagnostic(
          category,
          `${path}/feature/room/$ref`,
          `Missing Room '${feature.room.$ref.id}' for Feature target.`,
          'hotspot.authoring.target.feature-owner-missing',
        ),
      ];
    return room.features.some((candidate) => candidate.id === feature.featureId)
      ? []
      : [
          diagnostic(
            category,
            `${path}/feature/featureId`,
            `Missing Feature '${feature.featureId}' on Room '${feature.room.$ref.id}'.`,
            'hotspot.authoring.target.feature-missing',
          ),
        ];
  }
  const instance = project.interactableInstances[feature.interactable.$ref.id];
  const interactable = instance
    ? parseInteractableData(project.interactables[instance.definition.$ref.id]?.data)
    : null;
  if (!interactable)
    return [
      diagnostic(
        category,
        `${path}/feature/interactable/$ref`,
        `Missing Interactable Instance '${feature.interactable.$ref.id}' for Feature target.`,
        'hotspot.authoring.target.feature-owner-missing',
      ),
    ];
  return interactable.features.some((candidate) => candidate.id === feature.featureId)
    ? []
    : [
        diagnostic(
          category,
          `${path}/feature/featureId`,
          `Missing Feature '${feature.featureId}' on Interactable Instance '${feature.interactable.$ref.id}'.`,
          'hotspot.authoring.target.feature-missing',
        ),
      ];
}

function validateHighlight(
  project: AuthoringProject,
  category: HotspotAuthoringDiagnostic['category'],
  highlight: HotspotHighlight,
  mode: 'visual-alpha' | 'custom',
  path: string,
): HotspotAuthoringDiagnostic[] {
  if (highlight.kind !== 'material') return [];
  const materialId = highlight.materialApplication.material.$ref.id;
  const material = resolveMaterialData(project, materialId).data;
  if (!material)
    return [
      diagnostic(
        category,
        `${path}/materialApplication/material/$ref`,
        `Missing or invalid hotspot highlight Material '${materialId}'.`,
        'hotspot.authoring.highlight.material-missing',
      ),
    ];
  if (material.role !== 'hotspot-overlay')
    return [
      diagnostic(
        category,
        `${path}/materialApplication/material/$ref`,
        `Hotspot highlight Material '${materialId}' must use role 'hotspot-overlay'.`,
        'hotspot.authoring.highlight.material-role',
      ),
    ];
  const diagnostics: HotspotAuthoringDiagnostic[] = [];
  for (const [name, texture] of Object.entries(highlight.materialApplication.textures)) {
    if (name === 's_hotspotImage' || name === 's_hotspotMask') {
      diagnostics.push(
        diagnostic(
          category,
          `${path}/materialApplication/textures/${name}`,
          `Hotspot renderer-owned sampler '${name}' cannot be overridden by a Material Application.`,
          'hotspot.authoring.highlight.renderer-texture-override',
        ),
      );
      continue;
    }
    const asset = project.assets[texture.source.$ref.id];
    if (!asset || parseAssetData(asset.data)?.kind !== 'image')
      diagnostics.push(
        diagnostic(
          category,
          `${path}/materialApplication/textures/${name}/source/$ref`,
          `Hotspot Material texture '${name}' must reference an image Asset.`,
          'hotspot.authoring.highlight.texture-invalid',
        ),
      );
  }
  const preset = materialContractRegistry.presets.find(
    (candidate) => candidate.id === material.preset.id,
  );
  const imageState = preset?.capabilities.samplers.s_hotspotImage;
  const maskState = preset?.capabilities.samplers.s_hotspotMask;
  const samplerCompatible =
    imageState === 'required' &&
    (mode === 'visual-alpha' ? maskState === 'disabled' : maskState === 'required');
  if (!samplerCompatible)
    diagnostics.push(
      diagnostic(
        category,
        `${path}/materialApplication/material/$ref`,
        mode === 'visual-alpha'
          ? 'Default-alpha hotspot highlights require the alpha hotspot Material contract.'
          : 'Custom hotspot highlights require the custom-mask hotspot Material contract.',
        'hotspot.authoring.highlight.sampler-interface',
      ),
    );
  return diagnostics;
}

function validateSourceImage(
  project: AuthoringProject,
  category: HotspotAuthoringDiagnostic['category'],
  assetId: string | null,
  path: string,
  alphaMode: boolean,
): HotspotAuthoringDiagnostic[] {
  if (!assetId)
    return [
      diagnostic(
        category,
        path,
        category === 'Interactables'
          ? alphaMode
            ? 'Alpha hotspot mode requires a Visual. Add a Visual or switch hotspot mode.'
            : 'Custom hotspots require a Visual. Add a Visual or remove the custom hotspots.'
          : 'Clickable hotspots require an image source.',
        'hotspot.authoring.source-image-required',
        'error',
      ),
    ];
  const record = project.assets[assetId];
  const asset = record ? parseAssetData(record.data) : null;
  if (!asset || asset.kind !== 'image')
    return [
      diagnostic(
        category,
        path,
        `Hotspot source '${assetId}' must be a valid image Asset.`,
        'hotspot.authoring.source-image-invalid',
      ),
    ];
  if (!asset.imageMetadata)
    return [
      diagnostic(
        category,
        path,
        'Hotspot source image requires valid image metadata.',
        'hotspot.authoring.image-metadata-required',
      ),
    ];
  const diagnostics: HotspotAuthoringDiagnostic[] = [];
  if (asset.imageMetadata.orientation !== 1)
    diagnostics.push(
      diagnostic(
        category,
        path,
        'Hotspot source image must use identity EXIF orientation; normalize and reimport it.',
        'hotspot.authoring.image-orientation',
      ),
    );
  if (alphaMode && !asset.imageMetadata.hasAlpha)
    diagnostics.push(
      diagnostic(
        category,
        path,
        'Sprite has no alpha channel; the default hotspot covers the full image rectangle.',
        'hotspot.authoring.alpha.opaque-image',
        'warning',
      ),
    );
  return diagnostics;
}

export function validateInteractableHotspotAuthoringSemantics(
  project: AuthoringProject,
  interactable: Pick<InteractableData, 'features' | 'presentation'>,
  base: string,
  ownerLabel: string,
): HotspotAuthoringDiagnostic[] {
  const diagnostics: HotspotAuthoringDiagnostic[] = [];
  const definition = interactable.presentation.hotspots;
  const regions = interactable.presentation.inputRegions ?? [];
  const mesh = interactable.presentation.mesh;
  if (
    mesh &&
    (interactable.presentation.visual ||
      interactable.presentation.materialApplication ||
      definition.kind !== 'none')
  )
    diagnostics.push(
      diagnostic(
        'Interactables',
        `${base}/mesh`,
        'World3D mesh presentation cannot coexist with a Canvas Visual, Material or legacy Hotspots.',
        'spatial.cross_space_interactable',
      ),
    );
  if (mesh?.texture && parseAssetData(project.assets[mesh.texture.$ref.id]?.data)?.kind !== 'image')
    diagnostics.push(
      diagnostic(
        'Interactables',
        `${base}/mesh/texture`,
        'Mesh texture requires an Image.',
        'spatial.cross_space_interactable',
      ),
    );
  if (regions.length && definition.kind !== 'none')
    diagnostics.push(
      diagnostic(
        'Interactables',
        `${base}/inputRegions`,
        'Input Regions cannot coexist with legacy Hotspots.',
        'spatial.conflicting_interactable_regions',
      ),
    );
  const hotspots =
    definition.kind === 'none'
      ? []
      : definition.kind === 'visual-alpha'
        ? [definition.hotspot]
        : definition.hotspots;
  const seen = new Set<string>();
  [...hotspots, ...regions].forEach((hotspot, index) => {
    const path =
      index >= hotspots.length
        ? `${base}/inputRegions/${index - hotspots.length}`
        : definition.kind === 'visual-alpha'
          ? `${base}/hotspots/hotspot`
          : `${base}/hotspots/hotspots/${index}`;
    if (seen.has(hotspot.id))
      diagnostics.push(
        diagnostic(
          'Interactables',
          `${path}/id`,
          `Duplicate hotspot ID '${hotspot.id}'.`,
          'hotspot.authoring.id.duplicate',
        ),
      );
    seen.add(hotspot.id);
    if (hotspot.target.kind === 'none') {
      diagnostics.push(
        diagnostic(
          'Interactables',
          `${path}/target`,
          'Hotspot has no target and will not be interactive.',
          'hotspot.authoring.target.none',
          'info',
        ),
      );
    } else if (hotspot.target.kind === 'owner-feature') {
      const featureId = hotspot.target.featureId;
      if (!interactable.features.some((feature) => feature.id === featureId))
        diagnostics.push(
          diagnostic(
            'Interactables',
            `${path}/target/featureId`,
            `Interactable Feature '${featureId}' does not belong to ${ownerLabel}.`,
            'hotspot.authoring.target.feature-missing',
          ),
        );
    } else if (hotspot.target.kind === 'subject') {
      diagnostics.push(
        ...validateSubject(
          project,
          'Interactables',
          hotspot.target.subject,
          `${path}/target/subject`,
        ),
      );
    }
    diagnostics.push(
      ...validateHighlight(
        project,
        'Interactables',
        hotspot.highlight,
        index < hotspots.length && definition.kind === 'visual-alpha' ? 'visual-alpha' : 'custom',
        `${path}/highlight`,
      ),
    );
  });
  const maskKeys = new Set<string>();
  regions.forEach((region, index) => {
    const path = `${base}/inputRegions/${index}`;
    if (region.alphaMask && region.sampleVisualAlpha)
      diagnostics.push(
        diagnostic(
          'Interactables',
          path,
          'Explicit and visual-alpha masks are exclusive.',
          'spatial.invalid_input_region',
        ),
      );
    if (region.maskMode === 'indexed') {
      if (!region.alphaMask || !region.maskIndex)
        diagnostics.push(
          diagnostic(
            'Interactables',
            path,
            'Indexed masks require an Image and nonzero key.',
            'spatial.invalid_input_region',
          ),
        );
      else {
        const key = `${region.alphaMask.$ref.id}:${region.maskIndex}`;
        if (maskKeys.has(key))
          diagnostics.push(
            diagnostic(
              'Interactables',
              path,
              'Duplicate indexed mask key.',
              'spatial.duplicate_mask_index',
            ),
          );
        maskKeys.add(key);
        const mask = parseAssetData(project.assets[region.alphaMask.$ref.id]?.data);
        if (mask?.kind !== 'image' || mask.sampling !== 'nearest')
          diagnostics.push(
            diagnostic(
              'Interactables',
              `${path}/alphaMask`,
              'Indexed masks require Nearest Image sampling.',
              'spatial.indexed_mask_requires_nearest',
            ),
          );
      }
    } else if (region.maskIndex !== undefined)
      diagnostics.push(
        diagnostic(
          'Interactables',
          `${path}/maskIndex`,
          'Only indexed masks accept a key.',
          'spatial.invalid_input_region',
        ),
      );
    if (region.maskMode === 'alpha-or-luminance' && !region.alphaMask)
      diagnostics.push(
        diagnostic(
          'Interactables',
          `${path}/alphaMask`,
          'Explicit mask mode requires an Image.',
          'spatial.invalid_input_region',
        ),
      );
    if (
      region.alphaMask &&
      parseAssetData(project.assets[region.alphaMask.$ref.id]?.data)?.kind !== 'image'
    )
      diagnostics.push(
        diagnostic(
          'Interactables',
          `${path}/alphaMask`,
          'Region mask requires an Image Asset.',
          'spatial.invalid_input_region',
        ),
      );
    if (region.shape.kind === 'box') {
      const { minimum, maximum } = region.shape;
      if (
        !mesh ||
        minimum.some((v, i) => v >= maximum[i]!) ||
        region.polygon ||
        region.alphaMask ||
        region.sampleVisualAlpha ||
        (region.hitTolerance ?? 0) !== 0 ||
        region.maskMode === 'indexed' ||
        region.maskMode === 'alpha-or-luminance' ||
        region.maskIndex !== undefined ||
        region.highlight.kind !== 'none'
      )
        diagnostics.push(
          diagnostic(
            'Interactables',
            `${path}/shape`,
            'InputBox requires World3D mesh, ordered bounds and no planar mask, polygon, tolerance or highlight.',
            'spatial.cross_space_interactable',
          ),
        );
      return;
    }
    if (
      mesh &&
      (mesh.primitive !== 'plane' ||
        ((region.alphaMask || region.sampleVisualAlpha) && !mesh.texture) ||
        (region.shape.motionTracks?.length ?? 0) > 0)
    )
      diagnostics.push(
        diagnostic(
          'Interactables',
          `${path}/shape`,
          'World3D UV regions require a plane, a texture for masks and no Animation tracks.',
          'spatial.cross_space_interactable',
        ),
      );
    const { x, y, width, height } = region.shape.bounds;
    if (
      region.highlight.kind !== 'none' &&
      ((!region.alphaMask && !region.sampleVisualAlpha) ||
        (region.shape.motionTracks?.length ?? 0) > 0 ||
        x !== 0 ||
        y !== 0 ||
        width !== 1 ||
        height !== 1)
    )
      diagnostics.push(
        diagnostic(
          'Interactables',
          `${path}/highlight`,
          'Input Region highlights require a fixed, aligned planar mask.',
          'spatial.invalid_region_highlight',
        ),
      );
  });
  const requiresVisual =
    definition.kind === 'visual-alpha' ||
    (definition.kind === 'custom' && definition.hotspots.length > 0) ||
    (!mesh && regions.length > 0);
  if (requiresVisual) {
    const visual = interactable.presentation.visual;
    if (visual?.kind === 'animation') {
      const parsed = animationDataSchema.safeParse(
        project.animations[visual.animation.$ref.id]?.data,
      );
      const motion = parsed.success
        ? parsed.data.motions.find(
            (motion) => motion.id === (visual.motionId ?? parsed.data.defaultMotionId),
          )
        : null;
      if (!motion)
        diagnostics.push(
          diagnostic(
            'Interactables',
            `${base}/visual`,
            'Hotspots require a valid raster Animation motion.',
            'hotspot.authoring.visual-invalid',
          ),
        );
      else if (motion.kind === 'sprite-sequence')
        for (const frame of motion.frames)
          diagnostics.push(
            ...validateSourceImage(
              project,
              'Interactables',
              frame.image.$ref.id,
              `${base}/visual`,
              definition.kind === 'visual-alpha',
            ),
          );
    } else
      diagnostics.push(
        ...validateSourceImage(
          project,
          'Interactables',
          visual?.image.$ref.id ?? null,
          `${base}/visual`,
          definition.kind === 'visual-alpha',
        ),
      );
  }
  return diagnostics;
}

export function validateRoomHotspotAuthoringSemantics(
  project: AuthoringProject,
  roomId: string,
): HotspotAuthoringDiagnostic[] {
  const record = project.rooms[roomId];
  const room = record ? parseRoomData(record.data) : null;
  if (!room) return [];
  const diagnostics: HotspotAuthoringDiagnostic[] = [];
  const base = `/rooms/${roomId}/data`;
  if (room.hotspots.length > 0)
    diagnostics.push(
      ...validateSourceImage(
        project,
        'Rooms',
        room.background.asset?.$ref.id ?? null,
        `${base}/background/asset`,
        false,
      ),
    );
  const exits = new Set(room.exits.map((exit) => exit.id));
  room.hotspots.forEach((hotspot, index) => {
    const path = `${base}/hotspots/${index}`;
    if (hotspot.target.kind === 'none') {
      diagnostics.push(
        diagnostic(
          'Rooms',
          `${path}/target`,
          'Hotspot has no target and will not be interactive.',
          'hotspot.authoring.target.none',
          'info',
        ),
      );
    } else if (hotspot.target.kind === 'owner-feature') {
      const featureId = hotspot.target.featureId;
      if (!room.features.some((feature) => feature.id === featureId))
        diagnostics.push(
          diagnostic(
            'Rooms',
            `${path}/target/featureId`,
            `Room Feature '${featureId}' does not belong to Room '${roomId}'.`,
            'hotspot.authoring.target.feature-missing',
          ),
        );
    } else if (hotspot.target.kind === 'subject') {
      diagnostics.push(
        ...validateSubject(project, 'Rooms', hotspot.target.subject, `${path}/target/subject`),
      );
    } else if (hotspot.target.kind === 'exit' && !exits.has(hotspot.target.exitId))
      diagnostics.push(
        diagnostic(
          'Rooms',
          `${path}/target/exitId`,
          `Room hotspot exit '${hotspot.target.exitId}' does not belong to Room '${roomId}'.`,
          'hotspot.authoring.exit.foreign',
        ),
      );
    diagnostics.push(
      ...validateHighlight(project, 'Rooms', hotspot.highlight, 'custom', `${path}/highlight`),
    );
  });
  return diagnostics;
}

export function validateInteractableRecordHotspotAuthoringSemantics(
  project: AuthoringProject,
  interactableId: string,
): HotspotAuthoringDiagnostic[] {
  const record = project.interactables[interactableId];
  const interactable = record ? parseInteractableData(record.data) : null;
  if (!interactable) return [];
  return validateInteractableHotspotAuthoringSemantics(
    project,
    interactable,
    `/interactables/${interactableId}/data/presentation`,
    `Interactable '${interactableId}'`,
  );
}

export function validateHotspotAuthoringSemantics(
  project: AuthoringProject,
): HotspotAuthoringDiagnostic[] {
  const diagnostics: HotspotAuthoringDiagnostic[] = [];
  for (const roomId of Object.keys(project.rooms))
    diagnostics.push(...validateRoomHotspotAuthoringSemantics(project, roomId));
  for (const interactableId of Object.keys(project.interactables))
    diagnostics.push(
      ...validateInteractableRecordHotspotAuthoringSemantics(project, interactableId),
    );
  return diagnostics;
}
