import { z } from 'zod';
import { nativeCheck } from './native-schema-operations';
import { withSchemaDocumentation } from './schema-documentation';
import { parseAssetData } from './authoring-assets';
import { entityIdSchema } from './authoring-common';
import {
  assetRefSchema,
  characterRefSchema,
  conditionSchema,
  gameplayCommandSchema,
  type GameplayCommand,
  inlineTextContent,
  layoutRefSchema,
  materialRefSchema,
  stageRefSchema,
  motionTrackRefSchema,
  roomRefSchema,
  scriptRefSchema,
  textContentSchema,
  verbRefSchema,
} from './authoring-flow';
import { parseLayoutData } from './authoring-layouts';
import { materialApplicationSchema } from './authoring-material-applications';
import { resolveMaterialData } from './authoring-materials';
import type { AuthoringProject, AuthoringRecordBase } from './authoring-project';
import { validateCondition as validateSharedCondition } from './authoring-condition-validation';
import { hotspotCommonShape, rectHotspotShapeSchema } from './authoring-hotspots';
import { cursorTargetSchema } from './authoring-cursor-vocabulary';
import {
  featureDataSchema,
  interactionSubjectSchema,
  roomHotspotTargetSchema,
} from './authoring-features';
import { parseCharacterData } from './authoring-characters';
import { interactableInstanceRefSchema, parseInteractableData } from './authoring-interactables';
import { resolveGameplayInstanceRecord } from './authoring-archetypes';
import { visualSchema } from './authoring-animations';
import { roomDropSurfaceClaimSchema, roomStageMountSchema } from './authoring-spatial';

const strict = <T extends z.ZodRawShape>(shape: T) => z.object(shape).strict();

export const roomBackgroundFitValues = ['cover', 'contain', 'stretch', 'center'] as const;
export const roomExitDirectionValues = [
  'northwest',
  'north',
  'northeast',
  'west',
  'east',
  'southwest',
  'south',
  'southeast',
  'custom',
] as const;
export const roomNavigationTransitionKindValues = [
  'cut',
  'fade',
  'dissolve',
  'material',
  'camera-blend',
  'camera-track',
] as const;
export const roomNavigationTransitionEasingValues = [
  'linear',
  'ease-in',
  'ease-out',
  'ease-in-out',
] as const;
export const roomEnvironmentPlaneValues = [
  'world-background',
  'world-content',
  'world-overlay',
] as const;
export const roomEnvironmentClockValues = ['gameplay', 'unscaled-presentation'] as const;

export const roomAssetRefSchema = assetRefSchema;
export const roomMaterialRefSchema = materialRefSchema;
export const roomLayoutRefSchema = layoutRefSchema;
export const roomCharacterRefSchema = characterRefSchema;
export const roomInteractableRefSchema = interactableInstanceRefSchema;
export const roomScriptRefSchema = scriptRefSchema;
export const roomRoomRefSchema = roomRefSchema;
export const roomNormalizedRectSchema = strict({
  x: z.number().finite().min(0).max(1),
  y: z.number().finite().min(0).max(1),
  width: z.number().finite().positive().max(1),
  height: z.number().finite().positive().max(1),
});
export const roomWorldPointSchema = strict({
  x: z.number().finite(),
  y: z.number().finite(),
});
export const roomWorldRectSchema = strict({
  x: z.number().finite(),
  y: z.number().finite(),
  width: z.number().finite().positive(),
  height: z.number().finite().positive(),
});
export const roomCameraViewSchema = strict({
  center: roomWorldPointSchema,
  zoom: z.number().finite().positive(),
  rotationDegrees: z.number().finite(),
});
export const roomNamedCameraViewSchema = strict({
  id: entityIdSchema,
  view: roomCameraViewSchema,
});
export const roomPresentationSpaceSchema = strict({
  size: strict({
    width: z.number().finite().positive(),
    height: z.number().finite().positive(),
  }),
  bounds: roomWorldRectSchema.nullable(),
  edgePolicy: z.enum(['contain', 'overscan']),
  defaultView: roomCameraViewSchema,
  views: z.array(roomNamedCameraViewSchema),
});
export const roomAnchorDataSchema = strict({
  id: entityIdSchema,
  bounds: roomNormalizedRectSchema,
});

export const roomBackgroundDataSchema = strict({
  asset: roomAssetRefSchema.nullable(),
  materialApplication: materialApplicationSchema.nullable(),
  fit: z.enum(roomBackgroundFitValues),
  color: z.string().nullable(),
});
export const roomNavigationTransitionSchema = strict({
  kind: z.enum(roomNavigationTransitionKindValues),
  durationMs: z.number().int().nonnegative(),
  color: z.string().nullable(),
  skippable: z.boolean(),
  resetContinuous: z.boolean().optional(),
  material: roomMaterialRefSchema.nullable().optional(),
  stage: stageRefSchema.nullable().optional(),
  track: motionTrackRefSchema.nullable().optional(),
  easing: z.enum(roomNavigationTransitionEasingValues).optional(),
});
export const roomOverlayDataSchema = strict({
  id: entityIdSchema,
  layout: roomLayoutRefSchema,
  condition: conditionSchema,
  visible: z.boolean(),
  order: z.number().int().min(-2147483648).max(2147483647),
});
export const roomPlacementDataSchema = withSchemaDocumentation(
  strict({
    id: entityIdSchema,
    bounds: roomNormalizedRectSchema,
    presentation: z.union([
      strict({
        label: textContentSchema.nullable(),
        layout: z.null(),
      }),
      strict({
        label: textContentSchema.nullable(),
        layout: roomLayoutRefSchema,
        layoutOrder: z.number().int().min(-2147483648).max(2147483647),
      }),
    ]),
  }),
  {
    notes: [
      'Placement bounds are normalized to the Room presentation-space reference frame. They do not change when the Room background uses cover, contain, stretch, or center fitting.',
    ],
  },
);
export const roomCastDataSchema = strict({
  id: entityIdSchema,
  character: roomCharacterRefSchema,
  condition: conditionSchema,
  placementId: entityIdSchema,
  profileId: entityIdSchema.nullable().optional(),
  poseId: entityIdSchema.nullable(),
  expressionId: entityIdSchema.nullable(),
  appearanceId: entityIdSchema.nullable().optional(),
  idleId: entityIdSchema.nullable().default(null),
  visible: z.boolean(),
  order: z.number().int().min(-2147483648).max(2147483647),
});
export const roomPropDataSchema = strict({
  id: entityIdSchema,
  condition: conditionSchema,
  placementId: entityIdSchema,
  asset: roomAssetRefSchema.nullable(),
  materialApplication: materialApplicationSchema.nullable(),
  visible: z.boolean(),
  order: z.number().int().min(-2147483648).max(2147483647),
});
export const roomInteractableDataSchema = withSchemaDocumentation(
  strict({
    id: entityIdSchema,
    interactable: roomInteractableRefSchema,
    condition: conditionSchema,
    placementId: entityIdSchema,
    visible: z.boolean(),
    order: z.number().int().min(-2147483648).max(2147483647),
  }),
  {
    notes: [
      'This is Room-local presentation linkage for one exact declared Interactable Instance. The referenced Instance owns Location, quantity, enabled/visible state, Traits, and Properties.',
    ],
    related: ['InteractableInstance', 'InteractableLocation', 'Room placement'],
  },
);
export const roomEnvironmentDataSchema = strict({
  id: entityIdSchema,
  condition: conditionSchema,
  visual: visualSchema.nullable(),
  materialApplication: materialApplicationSchema,
  bounds: roomNormalizedRectSchema,
  plane: z.enum(roomEnvironmentPlaneValues),
  order: z.number().int().min(-2147483648).max(2147483647),
  clock: z.enum(roomEnvironmentClockValues),
  scrollPerSecond: strict({ x: z.number().finite(), y: z.number().finite() }),
  opacity: z.number().finite().min(0).max(1),
  visible: z.boolean(),
});
export const roomScriptHookKindValues = [
  'can-enter',
  'can-leave',
  'reject-enter',
  'reject-leave',
  'before-enter',
  'after-enter',
  'before-leave',
  'after-leave',
  'compose',
] as const;
export const roomScriptHookMappingSchema = strict({
  hook: z.enum(roomScriptHookKindValues),
  handler: strict({
    module: roomScriptRefSchema,
    export: z.string().check(nativeCheck('string.trim', z.trim()), z.minLength(1)),
  }),
});
export const roomExitDataSchema = strict({
  id: entityIdSchema,
  label: z.string().min(1),
  direction: z.enum(roomExitDirectionValues),
  target: roomRoomRefSchema,
  condition: conditionSchema,
  transition: roomNavigationTransitionSchema.nullable().optional(),
  onRejected: z.array(gameplayCommandSchema),
});
export const roomHotspotDataSchema = withSchemaDocumentation(
  strict({
    ...hotspotCommonShape,
    cursor: cursorTargetSchema.nullable().optional(),
    shape: rectHotspotShapeSchema,
    target: roomHotspotTargetSchema,
  }),
  {
    notes: [
      'Rect bounds are normalized to the complete Room background source image in image/UV space, not to the fitted on-screen background rectangle.',
      "A Hotspot selects a semantic target; it does not own the target's Verb or Interaction behavior.",
    ],
  },
);
export const roomLifecycleDataSchema = withSchemaDocumentation(
  strict({
    canEnter: conditionSchema,
    canLeave: conditionSchema,
    beforeEnter: z.array(gameplayCommandSchema),
    afterEnter: z.array(gameplayCommandSchema),
    beforeLeave: z.array(gameplayCommandSchema),
    afterLeave: z.array(gameplayCommandSchema),
    onEnterRejected: z.array(gameplayCommandSchema),
    onLeaveRejected: z.array(gameplayCommandSchema),
  }),
  {
    lifecycle: [
      'canEnter/canLeave are Exploration guards.',
      'beforeEnter/beforeLeave run before the Room switch commits and therefore admit only immediate commands.',
      'Pre-commit eligibility is checked recursively through if branches. call-scene, call-dialogue, notify, and run-lua are Flow-capable and forbidden here regardless of Lua source; use an immediate before-enter/before-leave Script Hook for Lua pre-commit work.',
      'afterEnter/afterLeave run after the Room switch commits and may use Flow-capable commands.',
      'onEnterRejected runs when target canEnter rejects; onLeaveRejected runs when source canLeave rejects and is also the fallback for an Exit rejection without its own onRejected commands.',
      'Exploration rejection keeps the Current Room unchanged while rejection commands execute.',
    ],
  },
);
const reachabilityMatchSchema = z.union([
  strict({ subject: interactionSubjectSchema }),
  strict({ slotGroup: entityIdSchema }),
  strict({ room: roomRefSchema }),
]);
const reachabilityRuleSchema = z.union([
  strict({ match: reachabilityMatchSchema, mode: z.enum(['full', 'visual-only']) }),
  strict({
    match: reachabilityMatchSchema,
    mode: z.literal('distant'),
    verbs: z.array(verbRefSchema).min(1),
  }),
  strict({
    match: reachabilityMatchSchema,
    mode: z.literal('distant'),
    approachExit: entityIdSchema,
  }),
]);
export const roomDataSchema = strict({
  kind: z.literal('room'),
  stages: z.array(roomStageMountSchema).optional(),
  dropSurfaces: z.array(roomDropSurfaceClaimSchema).optional(),
  reachability: z.array(reachabilityRuleSchema).optional(),
  displayName: z.string(),
  background: roomBackgroundDataSchema,
  description: textContentSchema,
  presentationSpace: roomPresentationSpaceSchema,
  anchors: z.array(roomAnchorDataSchema),
  overlays: z.array(roomOverlayDataSchema),
  cast: z.array(roomCastDataSchema),
  props: z.array(roomPropDataSchema),
  interactables: z.array(roomInteractableDataSchema),
  environments: z.array(roomEnvironmentDataSchema).default([]),
  scriptHooks: z.array(roomScriptHookMappingSchema),
  lifecycle: roomLifecycleDataSchema,
  exits: z.array(roomExitDataSchema),
  placements: z.array(roomPlacementDataSchema),
  fallbackInteractablePlacementId: entityIdSchema.nullable().default(null),
  features: z.array(featureDataSchema),
  hotspots: z.array(roomHotspotDataSchema),
});

export type RoomAssetRef = z.infer<typeof roomAssetRefSchema>;
export type RoomMaterialRef = z.infer<typeof roomMaterialRefSchema>;
export type RoomLayoutRef = z.infer<typeof roomLayoutRefSchema>;
export type RoomCharacterRef = z.infer<typeof roomCharacterRefSchema>;
export type RoomRoomRef = z.infer<typeof roomRoomRefSchema>;
export type RoomNormalizedRect = z.infer<typeof roomNormalizedRectSchema>;
export type RoomCameraView = z.infer<typeof roomCameraViewSchema>;
export type RoomPresentationSpace = z.infer<typeof roomPresentationSpaceSchema>;
export type RoomAnchorData = z.infer<typeof roomAnchorDataSchema>;
export type RoomOverlayData = z.infer<typeof roomOverlayDataSchema>;
export type RoomPlacementData = z.infer<typeof roomPlacementDataSchema>;
export type RoomCastData = z.infer<typeof roomCastDataSchema>;
export type RoomPropData = z.infer<typeof roomPropDataSchema>;
export type RoomInteractableData = z.infer<typeof roomInteractableDataSchema>;
export type RoomEnvironmentData = z.infer<typeof roomEnvironmentDataSchema>;
export type RoomNavigationTransition = z.infer<typeof roomNavigationTransitionSchema>;
export type RoomExitData = z.infer<typeof roomExitDataSchema>;
export type RoomData = z.infer<typeof roomDataSchema>;
export type RoomHotspotData = z.infer<typeof roomHotspotDataSchema>;
export type RoomFeatureData = z.infer<typeof featureDataSchema>;

export interface RoomSchemaDiagnostic {
  severity: 'error' | 'warning' | 'info';
  path: string;
  message: string;
  category?: string;
  code?: string;
}
const diagnostic = (
  path: string,
  message: string,
  severity: RoomSchemaDiagnostic['severity'] = 'error',
  code?: string,
): RoomSchemaDiagnostic => ({
  path,
  message,
  severity,
  category: 'Rooms',
  ...(code ? { code } : {}),
});

export function parseRoomData(value: unknown): RoomData | null {
  const parsed = roomDataSchema.safeParse(value);
  return parsed.success ? parsed.data : null;
}
export function defaultRoomData(label = 'Room'): RoomData {
  return {
    kind: 'room',
    displayName: label,
    background: { asset: null, materialApplication: null, fit: 'cover', color: null },
    description: inlineTextContent(),
    presentationSpace: {
      size: { width: 1920, height: 1080 },
      bounds: null,
      edgePolicy: 'contain',
      defaultView: { center: { x: 960, y: 540 }, zoom: 1, rotationDegrees: 0 },
      views: [],
    },
    anchors: [],
    overlays: [],
    placements: [],
    fallbackInteractablePlacementId: null,
    cast: [],
    props: [],
    interactables: [],
    environments: [],
    scriptHooks: [],
    exits: [],
    features: [],
    hotspots: [],
    lifecycle: {
      canEnter: { kind: 'always' },
      canLeave: { kind: 'always' },
      beforeEnter: [],
      afterEnter: [],
      beforeLeave: [],
      afterLeave: [],
      onEnterRejected: [],
      onLeaveRejected: [],
    },
  };
}
export function isRoomRecord(
  record: AuthoringRecordBase | undefined | null,
): record is AuthoringRecordBase & { data: RoomData } {
  return !!record && parseRoomData(record.data) !== null;
}
export const roomAssetRef = (id: string): RoomAssetRef => ({ $ref: { collection: 'assets', id } });
export const roomMaterialRef = (id: string): RoomMaterialRef => ({
  $ref: { collection: 'materials', id },
});
export const roomLayoutRef = (id: string): RoomLayoutRef => ({
  $ref: { collection: 'layouts', id },
});
export const roomCharacterRef = (id: string): RoomCharacterRef => ({
  $ref: { collection: 'characters', id },
});
export const roomInteractableRef = (id: string): z.infer<typeof roomInteractableRefSchema> => ({
  $ref: { registry: 'interactableInstances', id },
});
export const roomRoomRef = (id: string): RoomRoomRef => ({ $ref: { collection: 'rooms', id } });

function uniqueIds(
  items: readonly { id: string }[],
  path: string,
  label: string,
  diagnostics: RoomSchemaDiagnostic[],
) {
  const seen = new Set<string>();
  items.forEach((item, index) => {
    if (seen.has(item.id))
      diagnostics.push(diagnostic(`${path}/${index}/id`, `Duplicate ${label} ID '${item.id}'.`));
    seen.add(item.id);
  });
}
function validateCondition(
  project: AuthoringProject,
  condition: z.infer<typeof conditionSchema>,
  path: string,
  diagnostics: RoomSchemaDiagnostic[],
) {
  diagnostics.push(
    ...validateSharedCondition(project, condition, path, { allowCurrentRoom: true }),
  );
}
export function validateRoomNavigationTransition(
  value: z.infer<typeof roomNavigationTransitionSchema>,
  path: string,
  diagnostics: RoomSchemaDiagnostic[],
  project: AuthoringProject,
) {
  if ((value.kind === 'material') !== Boolean(value.material))
    diagnostics.push(
      diagnostic(`${path}/material`, 'Only Material transitions require a Material reference.'),
    );
  if (
    value.material &&
    resolveMaterialData(project, value.material.$ref.id).data?.role !== 'transition'
  )
    diagnostics.push(
      diagnostic(`${path}/material`, 'Room navigation requires a Transition Material.'),
    );
  const camera = value.kind === 'camera-blend' || value.kind === 'camera-track';
  if (
    value.stage &&
    (!camera || project.stages?.[value.stage.$ref.id]?.data.continuity !== 'continuous')
  )
    diagnostics.push(diagnostic(`${path}/stage`, 'Camera navigation requires a continuous Stage.'));
  if (camera && value.resetContinuous)
    diagnostics.push(
      diagnostic(`${path}/resetContinuous`, 'Camera navigation cannot reset the continuous Stage.'),
    );
  if (
    (value.kind === 'camera-track') !== Boolean(value.track) ||
    (value.track && !project['motion-tracks']?.[value.track.$ref.id])
  )
    diagnostics.push(
      diagnostic(`${path}/track`, 'Camera Track navigation requires a Motion Track reference.'),
    );
  if (value.kind !== 'cut' && value.durationMs === 0)
    diagnostics.push(
      diagnostic(`${path}/durationMs`, 'Animated transitions require a positive duration.'),
    );
}

export function compileRoomNavigationTransition(
  value: z.infer<typeof roomNavigationTransitionSchema>,
) {
  const { material, stage, track, ...fields } = value;
  return {
    ...fields,
    durationMs: value.kind === 'cut' ? 0 : value.durationMs,
    color: value.kind === 'fade' ? value.color : null,
    ...(material !== undefined
      ? { material: material ? { kind: 'material' as const, id: material.$ref.id } : null }
      : {}),
    ...(stage !== undefined
      ? { stage: stage ? { kind: 'stage' as const, id: stage.$ref.id } : null }
      : {}),
    ...(track !== undefined
      ? { track: track ? { kind: 'motion-track' as const, id: track.$ref.id } : null }
      : {}),
  };
}
export function validateRoomPrecommitCommands(
  lifecycle: RoomData['lifecycle'],
  path: string,
): RoomSchemaDiagnostic[] {
  const diagnostics: RoomSchemaDiagnostic[] = [];
  const visit = (commands: GameplayCommand[], base: string) => {
    commands.forEach((command, index) => {
      const commandPath = `${base}/${index}`;
      if (command.kind === 'if') {
        visit(command.then, `${commandPath}/then`);
        visit(command.else, `${commandPath}/else`);
      } else if (
        command.kind === 'call-scene' ||
        command.kind === 'call-dialogue' ||
        command.kind === 'notify' ||
        command.kind === 'run-lua'
      ) {
        diagnostics.push(
          diagnostic(
            commandPath,
            'Before Leave and Before Enter Room programs admit only immediate Gameplay Commands; use an immediate Script Hook for Lua pre-commit work.',
            'error',
            'room.lifecycle.non-immediate-command',
          ),
        );
      }
    });
  };
  for (const stage of ['beforeEnter', 'beforeLeave'] as const)
    visit(lifecycle[stage], `${path}/${stage}`);
  return diagnostics;
}

export function validateRoomData(
  project: AuthoringProject,
  roomId: string,
  record: AuthoringRecordBase,
): RoomSchemaDiagnostic[] {
  const base = `/rooms/${roomId}/data`;
  const parsed = roomDataSchema.safeParse(record.data);
  if (!parsed.success)
    return parsed.error.issues.map((issue) =>
      diagnostic(`${base}/${issue.path.join('/')}`, issue.message),
    );
  const data = parsed.data;
  const diagnostics: RoomSchemaDiagnostic[] = [];
  if (
    !data.description.source ||
    (data.description.source.kind === 'inline' && !data.description.source.text.trim())
  )
    diagnostics.push(diagnostic(`${base}/description`, 'Room description is empty.', 'warning'));
  if (data.background.asset) {
    const asset = project.assets[data.background.asset.$ref.id];
    if (!asset)
      diagnostics.push(
        diagnostic(
          `${base}/background/asset/$ref`,
          `Missing background asset '${data.background.asset.$ref.id}'.`,
        ),
      );
    else if (parseAssetData(asset.data)?.kind !== 'image')
      diagnostics.push(
        diagnostic(
          `${base}/background/asset/$ref`,
          'Room background asset must be an image.',
          'warning',
        ),
      );
  }
  if (data.background.materialApplication) {
    const materialId = data.background.materialApplication.material.$ref.id;
    const material = project.materials[materialId];
    if (!material)
      diagnostics.push(
        diagnostic(
          `${base}/background/materialApplication/material/$ref`,
          `Missing material '${materialId}'.`,
        ),
      );
    else if (resolveMaterialData(project, materialId).data?.role !== 'engine-2d')
      diagnostics.push(
        diagnostic(
          `${base}/background/materialApplication/material/$ref`,
          'Room background Material must use the engine-2d role.',
        ),
      );
  }
  uniqueIds(
    data.presentationSpace.views,
    `${base}/presentationSpace/views`,
    'Camera View',
    diagnostics,
  );
  uniqueIds(data.anchors, `${base}/anchors`, 'Anchor', diagnostics);
  uniqueIds(data.overlays, `${base}/overlays`, 'overlay', diagnostics);
  uniqueIds(data.exits, `${base}/exits`, 'exit', diagnostics);
  const exitDirections = new Set<RoomExitData['direction']>();
  data.exits.forEach((exit, index) => {
    if (exitDirections.has(exit.direction))
      diagnostics.push(
        diagnostic(
          `${base}/exits/${index}/direction`,
          `Duplicate exit direction '${exit.direction}'. Each Room direction may be used once.`,
        ),
      );
    exitDirections.add(exit.direction);
  });
  uniqueIds(data.placements, `${base}/placements`, 'placement', diagnostics);
  uniqueIds(data.cast, `${base}/cast`, 'cast', diagnostics);
  uniqueIds(data.props, `${base}/props`, 'prop', diagnostics);
  uniqueIds(data.interactables, `${base}/interactables`, 'Interactable instance', diagnostics);
  uniqueIds(data.environments, `${base}/environments`, 'environment', diagnostics);
  uniqueIds(data.features, `${base}/features`, 'Feature', diagnostics);
  uniqueIds(data.hotspots, `${base}/hotspots`, 'hotspot', diagnostics);
  const namedCursorIds = new Set(project.settings.cursors.named.map((cursor) => cursor.id));
  data.hotspots.forEach((hotspot, index) => {
    if (hotspot.cursor?.kind === 'named' && !namedCursorIds.has(hotspot.cursor.id))
      diagnostics.push(
        diagnostic(
          `${base}/hotspots/${index}/cursor`,
          `Hotspot cursor references missing named cursor '${hotspot.cursor.id}'.`,
        ),
      );
  });
  const presentationBounds = data.presentationSpace.bounds ?? {
    x: 0,
    y: 0,
    width: data.presentationSpace.size.width,
    height: data.presentationSpace.size.height,
  };
  if (
    presentationBounds.x < 0 ||
    presentationBounds.y < 0 ||
    presentationBounds.x + presentationBounds.width > data.presentationSpace.size.width ||
    presentationBounds.y + presentationBounds.height > data.presentationSpace.size.height
  )
    diagnostics.push(
      diagnostic(
        `${base}/presentationSpace/bounds`,
        'Presentation bounds must stay inside the World Presentation Space size.',
      ),
    );
  const validateView = (view: RoomCameraView, path: string) => {
    if (
      view.center.x < presentationBounds.x ||
      view.center.y < presentationBounds.y ||
      view.center.x > presentationBounds.x + presentationBounds.width ||
      view.center.y > presentationBounds.y + presentationBounds.height
    )
      diagnostics.push(
        diagnostic(`${path}/center`, 'Camera View center must stay inside presentation bounds.'),
      );
  };
  validateView(data.presentationSpace.defaultView, `${base}/presentationSpace/defaultView`);
  data.presentationSpace.views.forEach((entry, index) =>
    validateView(entry.view, `${base}/presentationSpace/views/${index}/view`),
  );
  const placements = new Set(data.placements.map((placement) => placement.id));
  if (data.fallbackInteractablePlacementId && !placements.has(data.fallbackInteractablePlacementId))
    diagnostics.push(
      diagnostic(
        `${base}/fallbackInteractablePlacementId`,
        `Missing fallback Interactable placement '${data.fallbackInteractablePlacementId}'.`,
      ),
    );
  data.overlays.forEach((overlay, index) => {
    const layout = project.layouts[overlay.layout.$ref.id];
    if (!layout)
      diagnostics.push(
        diagnostic(
          `${base}/overlays/${index}/layout/$ref`,
          `Missing layout '${overlay.layout.$ref.id}'.`,
        ),
      );
    else if (!parseLayoutData(layout.data))
      diagnostics.push(
        diagnostic(
          `${base}/overlays/${index}/layout/$ref`,
          `Layout '${overlay.layout.$ref.id}' is invalid.`,
          'warning',
        ),
      );
    validateCondition(
      project,
      overlay.condition,
      `${base}/overlays/${index}/condition`,
      diagnostics,
    );
  });
  data.exits.forEach((exit, index) => {
    if (!project.rooms[exit.target.$ref.id])
      diagnostics.push(
        diagnostic(
          `${base}/exits/${index}/target/$ref`,
          `Missing target room '${exit.target.$ref.id}'.`,
        ),
      );
    validateCondition(project, exit.condition, `${base}/exits/${index}/condition`, diagnostics);
    if (exit.transition)
      validateRoomNavigationTransition(
        exit.transition,
        `${base}/exits/${index}/transition`,
        diagnostics,
        project,
      );
  });
  data.placements.forEach((placement, index) => {
    if (placement.presentation.layout && !project.layouts[placement.presentation.layout.$ref.id])
      diagnostics.push(
        diagnostic(
          `${base}/placements/${index}/presentation/layout/$ref`,
          `Missing layout '${placement.presentation.layout.$ref.id}'.`,
        ),
      );
  });
  const presentationOrders = new Map<string, Map<number, string>>();
  const registerPresentationOrder = (plane: string, order: number, path: string) => {
    const orders = presentationOrders.get(plane) ?? new Map<number, string>();
    const existing = orders.get(order);
    if (existing)
      diagnostics.push(
        diagnostic(
          path,
          `Presentation order ${order} is already used in '${plane}' by '${existing}'.`,
          'error',
          'room.presentation-order-duplicate',
        ),
      );
    else orders.set(order, path);
    presentationOrders.set(plane, orders);
  };
  data.cast.forEach((entry, index) =>
    registerPresentationOrder('world-content', entry.order, `${base}/cast/${index}/order`),
  );
  data.props.forEach((entry, index) =>
    registerPresentationOrder('world-content', entry.order, `${base}/props/${index}/order`),
  );
  data.interactables.forEach((entry, index) =>
    registerPresentationOrder('world-content', entry.order, `${base}/interactables/${index}/order`),
  );
  data.environments.forEach((entry, index) =>
    registerPresentationOrder(entry.plane, entry.order, `${base}/environments/${index}/order`),
  );
  data.overlays.forEach((entry, index) =>
    registerPresentationOrder('world-overlay', entry.order, `${base}/overlays/${index}/order`),
  );
  data.placements.forEach((entry, index) => {
    if (entry.presentation.layout)
      registerPresentationOrder(
        'world-overlay',
        entry.presentation.layoutOrder,
        `${base}/placements/${index}/presentation/layoutOrder`,
      );
  });
  data.cast.forEach((entry, index) => {
    const path = `${base}/cast/${index}`;
    const character = project.characters[entry.character.$ref.id];
    const characterData = character ? parseCharacterData(character.data) : null;
    if (!character)
      diagnostics.push(
        diagnostic(`${path}/character/$ref`, `Missing character '${entry.character.$ref.id}'.`),
      );
    if (!placements.has(entry.placementId))
      diagnostics.push(
        diagnostic(`${path}/placementId`, `Missing placement '${entry.placementId}'.`),
      );
    const profileId = entry.profileId ?? characterData?.defaults.profileId ?? null;
    const profile = characterData?.profiles.find((item) => item.id === profileId);
    const poseId = entry.poseId ?? profile?.defaultPoseId ?? null;
    const pose = profile?.poses.find((item) => item.id === poseId);
    const expression = characterData?.expressions?.find((item) => item.id === entry.expressionId);
    const appearance = characterData?.appearances?.find((item) => item.id === entry.appearanceId);
    const idle = characterData?.idles?.find((item) => item.id === entry.idleId);
    if (entry.profileId && !profile)
      diagnostics.push(diagnostic(`${path}/profileId`, `Missing profile '${entry.profileId}'.`));
    if (entry.poseId && !pose)
      diagnostics.push(diagnostic(`${path}/poseId`, `Missing pose '${entry.poseId}'.`));
    if (entry.expressionId && !expression)
      diagnostics.push(
        diagnostic(`${path}/expressionId`, `Missing expression '${entry.expressionId}'.`),
      );
    if (entry.idleId && !idle)
      diagnostics.push(diagnostic(`${path}/idleId`, `Missing idle '${entry.idleId}'.`));
    if (entry.appearanceId && !appearance)
      diagnostics.push(
        diagnostic(`${path}/appearanceId`, `Missing appearance '${entry.appearanceId}'.`),
      );
    validateCondition(project, entry.condition, `${path}/condition`, diagnostics);
  });
  data.props.forEach((entry, index) => {
    const path = `${base}/props/${index}`;
    if (!placements.has(entry.placementId))
      diagnostics.push(
        diagnostic(`${path}/placementId`, `Missing placement '${entry.placementId}'.`),
      );
    if (!entry.asset && !entry.materialApplication)
      diagnostics.push(diagnostic(path, 'Room prop requires an asset and/or Material.'));
    if (entry.asset && !project.assets[entry.asset.$ref.id])
      diagnostics.push(diagnostic(`${path}/asset/$ref`, `Missing asset '${entry.asset.$ref.id}'.`));
    if (entry.materialApplication) {
      const materialId = entry.materialApplication.material.$ref.id;
      if (!project.materials[materialId])
        diagnostics.push(
          diagnostic(
            `${path}/materialApplication/material/$ref`,
            `Missing material '${materialId}'.`,
          ),
        );
      else if (resolveMaterialData(project, materialId).data?.role !== 'engine-2d')
        diagnostics.push(
          diagnostic(
            `${path}/materialApplication/material/$ref`,
            'Room prop Material must use the engine-2d role.',
          ),
        );
    }
    validateCondition(project, entry.condition, `${path}/condition`, diagnostics);
  });
  data.interactables.forEach((entry, index) => {
    const path = `${base}/interactables/${index}`;
    const instance = project.interactableInstances[entry.interactable.$ref.id];
    const interactableRecord = instance
      ? project.interactables[instance.definition.$ref.id]
      : undefined;
    const effectiveRecord = interactableRecord
      ? resolveGameplayInstanceRecord(project, 'interactable', interactableRecord)
      : null;
    const interactable = effectiveRecord ? parseInteractableData(effectiveRecord.data) : null;
    if (!instance)
      diagnostics.push(
        diagnostic(
          `${path}/interactable/$ref`,
          `Missing Interactable Instance '${entry.interactable.$ref.id}'.`,
        ),
      );
    else if (!interactableRecord)
      diagnostics.push(
        diagnostic(
          `${path}/interactable/$ref`,
          `Interactable Instance '${entry.interactable.$ref.id}' has no valid definition.`,
        ),
      );
    else if (entry.visible && interactable && !interactable.presentation.visual)
      diagnostics.push(
        diagnostic(
          `${path}/interactable/$ref`,
          `Visible Interactable '${entry.interactable.$ref.id}' has no Visual and will not render.`,
          'warning',
          'room.interactable.visual-missing',
        ),
      );
    if (!placements.has(entry.placementId))
      diagnostics.push(
        diagnostic(`${path}/placementId`, `Missing placement '${entry.placementId}'.`),
      );
    validateCondition(project, entry.condition, `${path}/condition`, diagnostics);
  });
  data.environments.forEach((entry, index) => {
    const path = `${base}/environments/${index}`;
    if (entry.visual?.kind === 'image') {
      const assetId = entry.visual.image.$ref.id;
      const asset = project.assets[assetId];
      if (!asset)
        diagnostics.push(diagnostic(`${path}/visual/image/$ref`, `Missing asset '${assetId}'.`));
      else if (parseAssetData(asset.data)?.kind !== 'image')
        diagnostics.push(
          diagnostic(`${path}/visual/image/$ref`, `Visual Asset '${assetId}' must be an image.`),
        );
    } else if (entry.visual?.kind === 'animation') {
      const visual = entry.visual;
      const animationId = visual.animation.$ref.id;
      const animation = project.animations[animationId];
      if (!animation)
        diagnostics.push(
          diagnostic(`${path}/visual/animation/$ref`, `Missing Animation '${animationId}'.`),
        );
      else if (
        visual.motionId &&
        !animation.data.motions.some((motion) => motion.id === visual.motionId)
      )
        diagnostics.push(
          diagnostic(
            `${path}/visual/motionId`,
            `Animation '${animationId}' has no motion '${visual.motionId}'.`,
          ),
        );
    }
    const materialId = entry.materialApplication.material.$ref.id;
    if (!project.materials[materialId])
      diagnostics.push(
        diagnostic(
          `${path}/materialApplication/material/$ref`,
          `Missing material '${materialId}'.`,
        ),
      );
    else if (resolveMaterialData(project, materialId).data?.role !== 'engine-2d')
      diagnostics.push(
        diagnostic(
          `${path}/materialApplication/material/$ref`,
          'Room environment Material must use the engine-2d role.',
        ),
      );
    validateCondition(project, entry.condition, `${path}/condition`, diagnostics);
  });
  const scriptHookKinds = new Set<string>();
  data.scriptHooks.forEach((mapping, index) => {
    const path = `${base}/scriptHooks/${index}`;
    if (scriptHookKinds.has(mapping.hook))
      diagnostics.push(
        diagnostic(`${path}/hook`, `Duplicate Room script hook mapping '${mapping.hook}'.`),
      );
    scriptHookKinds.add(mapping.hook);
    if (!project.scripts[mapping.handler.module.$ref.id])
      diagnostics.push(
        diagnostic(
          `${path}/handler/module/$ref`,
          `Missing Script Module '${mapping.handler.module.$ref.id}'.`,
        ),
      );
  });
  validateCondition(project, data.lifecycle.canEnter, `${base}/lifecycle/canEnter`, diagnostics);
  validateCondition(project, data.lifecycle.canLeave, `${base}/lifecycle/canLeave`, diagnostics);
  diagnostics.push(...validateRoomPrecommitCommands(data.lifecycle, `${base}/lifecycle`));
  return diagnostics;
}
