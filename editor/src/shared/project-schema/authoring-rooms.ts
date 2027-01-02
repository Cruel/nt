import { z } from 'zod';
import { nativeCheck } from './native-schema-operations';
import { withSchemaDocumentation } from './schema-documentation';
import { parseAssetData } from './authoring-assets';
import type { AudioSpatialBinding } from './authoring-audio';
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
import { resolveMaterialData } from './authoring-materials';
import type { AuthoringProject, AuthoringRecordBase } from './authoring-project';
import { validateCondition as validateSharedCondition } from './authoring-condition-validation';
import {
  featureDataSchema,
  interactionSubjectSchema,
  roomHotspotTargetSchema,
} from './authoring-features';
import { parseCharacterData } from './authoring-characters';
import { layoutUsesCameraFeeds } from './authoring-layouts';
import { interactableInstanceRefSchema } from './authoring-interactables';
import { resolveGameplayInstanceRecord } from './authoring-archetypes';
import {
  normalizeInlineStage,
  roomDropSurfaceClaimSchema,
  roomStageEntrySchema,
  roomStageSlotId,
  type StageData,
  type StageNodeData,
} from './authoring-spatial';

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

export const roomAssetRefSchema = assetRefSchema;
export const roomMaterialRefSchema = materialRefSchema;
export const roomLayoutRefSchema = layoutRefSchema;
export const roomCharacterRefSchema = characterRefSchema;
export const roomInteractableRefSchema = interactableInstanceRefSchema;
export const roomScriptRefSchema = scriptRefSchema;
export const roomRoomRefSchema = roomRefSchema;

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
export const roomScriptHookKindValues = [
  'can-enter',
  'can-leave',
  'reject-enter',
  'reject-leave',
  'before-enter',
  'after-enter',
  'before-leave',
  'after-leave',
  'resolve',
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
export const roomRegionBindingSchema = withSchemaDocumentation(
  roomDropSurfaceClaimSchema.extend({
    regionId: entityIdSchema,
    target: roomHotspotTargetSchema,
  }),
  {
    notes: [
      'The target is Room-local; the Node and Input Region are Stage-owned. An empty compositionInstances path addresses a direct Stage Node.',
    ],
    examples: [
      {
        title: 'Bind a scenic door region to a Room Exit',
        value: {
          slotId: 'default',
          node: { compositionInstances: [], terminal: ['door'] },
          regionId: 'enter',
          target: { kind: 'exit', exitId: 'kitchen' },
        },
      },
    ],
  },
);
export const roomDataSchema = strict({
  kind: z.literal('room'),
  stages: z.array(roomStageEntrySchema),
  dropSurfaces: z.array(roomDropSurfaceClaimSchema).optional(),
  reachability: z.array(reachabilityRuleSchema).optional(),
  regionBindings: z.array(roomRegionBindingSchema).optional(),
  displayName: z.string(),
  description: textContentSchema,
  scriptHooks: z.array(roomScriptHookMappingSchema),
  lifecycle: roomLifecycleDataSchema,
  exits: z.array(roomExitDataSchema),
  features: z.array(featureDataSchema),
});

export type RoomAssetRef = z.infer<typeof roomAssetRefSchema>;
export type RoomMaterialRef = z.infer<typeof roomMaterialRefSchema>;
export type RoomLayoutRef = z.infer<typeof roomLayoutRefSchema>;
export type RoomCharacterRef = z.infer<typeof roomCharacterRefSchema>;
export type RoomRoomRef = z.infer<typeof roomRoomRefSchema>;
export type RoomNavigationTransition = z.infer<typeof roomNavigationTransitionSchema>;
export type RoomExitData = z.infer<typeof roomExitDataSchema>;
export type RoomData = z.infer<typeof roomDataSchema>;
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

/** Audio pan addresses use Room-local Anchor IDs derived from mounted Canvas nodes,
 * not a second Room-owned geometry array. Composition instances do not contribute
 * unqualified Anchor IDs. */
export function roomStageAnchorIds(project: AuthoringProject, roomId: string): string[] {
  const record = project.rooms[roomId];
  const room =
    record && parseRoomData(resolveGameplayInstanceRecord(project, 'room', record)?.data);
  if (!room) return [];
  const result = new Map<string, number>();
  const visit = (nodes: readonly StageNodeData[]) => {
    for (const node of nodes) {
      if (node.composition) continue;
      if (node.anchor && node.bounds) result.set(node.id, (result.get(node.id) ?? 0) + 1);
      visit(node.children ?? []);
    }
  };
  for (const mount of room.stages) {
    try {
      const stage =
        'inline' in mount
          ? normalizeInlineStage(mount.inline)
          : project.stages[mount.stage.$ref.id]?.data;
      if (stage?.space === 'canvas-2d') visit(stage.nodes);
    } catch {
      // Invalid Inline Stage shorthand is diagnosed by Room validation.
    }
  }
  return [...result].flatMap(([id, count]) => (count === 1 ? [id] : []));
}
export interface StageNodeChoice {
  slotId: string;
  terminal: string[];
  label: string;
}

function mountedRoomStages(project: AuthoringProject, roomId: string) {
  const record = project.rooms[roomId];
  const room =
    record && parseRoomData(resolveGameplayInstanceRecord(project, 'room', record)?.data);
  return (room?.stages ?? []).flatMap((mount) => {
    try {
      const stage =
        'inline' in mount
          ? normalizeInlineStage(mount.inline)
          : project.stages[mount.stage.$ref.id]?.data;
      return stage ? [{ slotId: 'inline' in mount ? mount.inline.id : mount.slotId, stage }] : [];
    } catch {
      // Invalid Inline Stage shorthand is diagnosed by Room validation.
      return [];
    }
  });
}

export function roomStageCast(project: AuthoringProject, roomId: string) {
  return mountedRoomStages(project, roomId).flatMap(({ slotId, stage }) =>
    (stage.cast ?? []).map((entry) => ({ slotId, entryId: entry.id })),
  );
}

/** Public Nodes of every Stage a Room mounts. Nodes inside a Composition stay private. */
export function roomStageNodeChoices(project: AuthoringProject, roomId: string): StageNodeChoice[] {
  return mountedRoomStages(project, roomId).flatMap(({ slotId, stage }) =>
    stageNodeChoices(slotId, stage.nodes),
  );
}

export function stageNodeChoices(
  slotId: string,
  nodes: readonly StageNodeData[],
  parent: readonly string[] = [],
): StageNodeChoice[] {
  return nodes.flatMap((node) => {
    const terminal = [...parent, node.id];
    return [
      { slotId, terminal, label: `${slotId} / ${terminal.join(' / ')}` },
      ...stageNodeChoices(slotId, node.children ?? [], terminal),
    ];
  });
}

/** Checks the records and names an Audio Spatial Binding points at. */
export function audioSpatialTargetIssues(
  project: AuthoringProject,
  binding: AudioSpatialBinding,
  context: { sceneActorSlots?: readonly string[]; dialogueSlots?: readonly string[] },
): { path: string; message: string }[] {
  const missingRoom = (path: string, roomId: string) =>
    project.rooms[roomId] ? [] : [{ path, message: `Missing Room '${roomId}'.` }];
  if (binding.kind === 'room-anchor') {
    const roomId = binding.room.$ref.id;
    if (!project.rooms[roomId]) return missingRoom('room', roomId);
    return roomStageAnchorIds(project, roomId).includes(binding.anchorId)
      ? []
      : [{ path: 'anchorId', message: `Room Anchor '${binding.anchorId}' does not exist.` }];
  }
  if (binding.kind === 'scene-actor')
    return !context.sceneActorSlots || context.sceneActorSlots.includes(binding.slotId)
      ? []
      : [{ path: 'slotId', message: `Scene Actor slot '${binding.slotId}' does not exist.` }];
  if (binding.kind === 'stage-node') {
    if (!binding.room) return [];
    const roomId = binding.room.$ref.id;
    if (!project.rooms[roomId]) return missingRoom('room', roomId);
    const nodes = roomStageNodeChoices(project, roomId).filter(
      (choice) => choice.slotId === binding.slotId,
    );
    // A command may mount a Stage in a slot the Room does not author.
    const path = binding.address.terminal.join('/');
    return nodes.length === 0 || nodes.some((choice) => choice.terminal.join('/') === path)
      ? []
      : [{ path: 'address', message: `Stage Node '${path}' does not exist.` }];
  }
  const { actor } = binding;
  if (actor.kind === 'character')
    return project.characters[actor.character.$ref.id]
      ? []
      : [
          {
            path: 'actor/character',
            message: `Missing Character '${actor.character.$ref.id}'.`,
          },
        ];
  if (actor.kind === 'room-cast') {
    const roomId = actor.room.$ref.id;
    if (!project.rooms[roomId]) return missingRoom('actor/room', roomId);
    return roomStageCast(project, roomId).some(
      (entry) => entry.slotId === actor.slotId && entry.entryId === actor.entryId,
    )
      ? []
      : [{ path: 'actor/entryId', message: `Room cast entry '${actor.entryId}' does not exist.` }];
  }
  if (actor.kind === 'dialogue-slot' && !context.dialogueSlots?.includes(actor.slotId))
    return [
      {
        path: 'actor/slotId',
        message: context.dialogueSlots
          ? `Missing Stage Slot '${actor.slotId}'.`
          : 'Only a Dialogue cue can bind to a Dialogue Stage Slot.',
      },
    ];
  return [];
}

export function defaultRoomData(label = 'Room'): RoomData {
  return {
    kind: 'room',
    stages: [{ inline: { id: 'default', space: 'canvas-2d', nodes: [] } }],
    displayName: label,
    description: inlineTextContent(),
    scriptHooks: [],
    exits: [],
    features: [],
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
  const slots = new Set<string>();
  const mountedStages = new Map<string, StageData>();
  const claimedPlacements = new Set<string>();
  const anchorIds = new Set<string>();
  const claimedOccupants = new Set<string>();
  data.stages?.forEach((mount, index) => {
    const slot = roomStageSlotId(mount);
    const path = `${base}/stages/${index}`;
    if (slots.has(slot))
      diagnostics.push(
        diagnostic(
          `${path}/${'inline' in mount ? 'inline/id' : 'slotId'}`,
          `Duplicate Room mount slot: ${slot}`,
          'error',
          'spatial.duplicate_mount',
        ),
      );
    slots.add(slot);
    let stage: StageData | undefined;
    if ('inline' in mount) {
      try {
        stage = normalizeInlineStage(mount.inline);
        const stageCast = stage.cast ?? [];
        uniqueIds(stageCast, `${path}/inline/cast`, 'cast', diagnostics);
        stageCast.forEach((entry, castIndex) => {
          const castPath = `${path}/inline/cast/${castIndex}`;
          const character = project.characters[entry.character.$ref.id];
          const characterData = character ? parseCharacterData(character.data) : null;
          if (!character)
            diagnostics.push(
              diagnostic(
                `${castPath}/character/$ref`,
                `Missing character '${entry.character.$ref.id}'.`,
              ),
            );
          const profileId = entry.profileId ?? characterData?.defaults.profileId ?? null;
          const profile = characterData?.profiles.find((item) => item.id === profileId);
          const poseId = entry.poseId ?? profile?.defaultPoseId ?? null;
          if (entry.profileId && !profile)
            diagnostics.push(
              diagnostic(`${castPath}/profileId`, `Missing profile '${entry.profileId}'.`),
            );
          if (entry.poseId && !profile?.poses.some((item) => item.id === poseId))
            diagnostics.push(diagnostic(`${castPath}/poseId`, `Missing pose '${entry.poseId}'.`));
          for (const [selector, collection] of [
            ['expressionId', 'expressions'],
            ['appearanceId', 'appearances'],
            ['idleId', 'idles'],
          ] as const) {
            const selected = entry[selector];
            if (selected && !characterData?.[collection]?.some((item) => item.id === selected))
              diagnostics.push(
                diagnostic(`${castPath}/${selector}`, `Missing ${selector} '${selected}'.`),
              );
          }
          validateCondition(project, entry.condition, `${castPath}/condition`, diagnostics);
        });
        const checkVisual = (
          node: Pick<StageNodeData, 'visual' | 'materialApplication' | 'canvasLayout' | 'layoutSurface'>,
          nodePath: string,
        ) => {
          if (node.canvasLayout) {
            const id = node.canvasLayout.layout.$ref.id;
            const layout = project.layouts[id];
            if (!layout)
              diagnostics.push(
                diagnostic(
                  `${nodePath}/canvasLayout/layout/$ref`,
                  `Missing Canvas Layout '${id}'.`,
                  'error',
                  'spatial.invalid_canvas_layout',
                ),
              );
            else if (layoutUsesCameraFeeds(layout.data))
              diagnostics.push(
                diagnostic(
                  `${nodePath}/canvasLayout/layout/$ref`,
                  `Canvas Layout '${id}' cannot declare feed ports or embed <nt-camera-feed> elements.`,
                  'error',
                  'layout.camera_feed_unsupported_context',
                ),
              );
            if (node.canvasLayout.condition)
              validateCondition(
                project,
                node.canvasLayout.condition,
                `${nodePath}/canvasLayout/condition`,
                diagnostics,
              );
          }
          if (node.layoutSurface) {
            const id = node.layoutSurface.layout.$ref.id;
            const layout = project.layouts[id];
            if (layout && layoutUsesCameraFeeds(layout.data))
              diagnostics.push(
                diagnostic(
                  `${nodePath}/layoutSurface/layout/$ref`,
                  `LayoutSurface '${id}' cannot declare feed ports or embed <nt-camera-feed> elements.`,
                  'error',
                  'layout.camera_feed_unsupported_context',
                ),
              );
          }
          const visual = node.visual;
          if (visual?.kind === 'image') {
            const id = visual.image.$ref.id;
            if (parseAssetData(project.assets[id]?.data)?.kind !== 'image')
              diagnostics.push(
                diagnostic(
                  `${nodePath}/visual/image/$ref`,
                  `Visual must reference a valid Image Asset '${id}'.`,
                  'error',
                  'spatial.invalid_visual_image',
                ),
              );
          } else if (visual?.kind === 'video') {
            const id = visual.video.$ref.id;
            if (parseAssetData(project.assets[id]?.data)?.kind !== 'video')
              diagnostics.push(
                diagnostic(
                  `${nodePath}/visual/video/$ref`,
                  `Visual must reference a valid Video Asset '${id}'.`,
                  'error',
                  'spatial.invalid_visual_video',
                ),
              );
          } else if (visual?.kind === 'animation') {
            const id = visual.animation.$ref.id;
            const animation = project.animations[id];
            if (!animation)
              diagnostics.push(
                diagnostic(
                  `${nodePath}/visual/animation/$ref`,
                  `Missing or invalid Animation '${id}'.`,
                  'error',
                  'spatial.invalid_visual_animation',
                ),
              );
            else if (
              visual.motionId &&
              !animation.data.motions.some((motion) => motion.id === visual.motionId)
            )
              diagnostics.push(
                diagnostic(
                  `${nodePath}/visual/motionId`,
                  `Animation '${id}' has no motion '${visual.motionId}'.`,
                  'error',
                  'spatial.invalid_visual_motion',
                ),
              );
          }
          if (node.materialApplication) {
            const id = node.materialApplication.material.$ref.id;
            if (!project.materials[id])
              diagnostics.push(
                diagnostic(
                  `${nodePath}/materialApplication/material/$ref`,
                  `Missing material '${id}'.`,
                ),
              );
            else if (
              stage?.space === 'canvas-2d' &&
              resolveMaterialData(project, id).data?.role !== 'engine-2d'
            )
              diagnostics.push(
                diagnostic(
                  `${nodePath}/materialApplication/material/$ref`,
                  'Canvas Stage Material must use the engine-2d role.',
                ),
              );
          }
        };
        const visit = (nodes: readonly StageNodeData[], nodePath: string) => {
          nodes.forEach((node, i) => {
            const current = `${nodePath}/${i}`;
            checkVisual(node, current);
            visit(node.children ?? [], `${current}/children`);
          });
        };
        visit(mount.inline.nodes, `${path}/inline/nodes`);
        if (mount.inline.background)
          checkVisual(mount.inline.background, `${path}/inline/background`);
      } catch (error) {
        diagnostics.push(
          diagnostic(`${path}/inline`, String(error), 'error', 'spatial.inline_stage_shorthand'),
        );
      }
    } else stage = project.stages[mount.stage.$ref.id]?.data;
    if (stage) mountedStages.set(slot, stage);
    if (stage && mount.camera && mount.camera !== 'inherit') {
      const countCameras = (nodes: readonly StageNodeData[]): number =>
        nodes.reduce(
          (count, node) =>
            count +
            Number(node.id === mount.camera && !!node.camera) +
            countCameras(node.children ?? []),
          0,
        );
      if (countCameras(stage.nodes) !== 1)
        diagnostics.push(
          diagnostic(
            `${path}/camera`,
            'Room mount Camera must identify a unique authored Camera in its Stage.',
            'error',
            'spatial.invalid_mount_camera',
          ),
        );
    }
    if (stage?.space === 'canvas-2d') {
      const visitAnchors = (nodes: readonly StageNodeData[]) => {
        nodes.forEach((node) => {
          if (node.anchor) {
            if (!node.bounds || node.composition || anchorIds.has(node.id))
              diagnostics.push(
                diagnostic(
                  path,
                  'Stage Anchor requires unique Room-local identity and Canvas bounds.',
                  'error',
                  'spatial.invalid_room_anchor',
                ),
              );
            anchorIds.add(node.id);
          }
          if (!node.composition) visitAnchors(node.children ?? []);
        });
      };
      visitAnchors(stage.nodes);
    }
    const claimedNodes = new Set<string>();
    mount.slotClaims?.forEach((claim, claimIndex) => {
      const claimPath = `${path}/slotClaims/${claimIndex}`;
      const key = JSON.stringify(claim.node);
      if (claimedPlacements.has(claim.placementId) || claimedNodes.has(key))
        diagnostics.push(
          diagnostic(
            claimPath,
            'Duplicate Room slot claim.',
            'error',
            'spatial.duplicate_slot_claim',
          ),
        );
      claimedPlacements.add(claim.placementId);
      claimedNodes.add(key);
      let nodes: StageNodeData[] | undefined = stage?.nodes;
      let node: StageNodeData | undefined;
      for (const segment of claim.node) {
        node = nodes?.find((candidate) => candidate.id === segment);
        if (!node || node.composition) {
          node = undefined;
          break;
        }
        nodes = node.children;
      }
      if (!node || stage?.space !== 'canvas-2d' || !node.bounds)
        diagnostics.push(
          diagnostic(
            claimPath,
            'Slot claim requires a valid Stage node with Canvas bounds.',
            'error',
            'spatial.invalid_slot_geometry',
          ),
        );
      claim.occupants?.forEach((occupant, occupantIndex) => {
        const occupantPath = `${claimPath}/occupants/${occupantIndex}`;
        if (claimedOccupants.has(occupant.id))
          diagnostics.push(
            diagnostic(
              occupantPath,
              'Duplicate Interactable occurrence ID.',
              'error',
              'spatial.duplicate_slot_occupant',
            ),
          );
        claimedOccupants.add(occupant.id);
        if (!project.interactableInstances[occupant.interactable.$ref.id])
          diagnostics.push(
            diagnostic(
              `${occupantPath}/interactable`,
              'Missing Interactable Instance.',
              'error',
              'spatial.invalid_slot_occupant',
            ),
          );
      });
    });
  });
  const boundRegions = new Set<string>();
  const findNode = (nodes: readonly StageNodeData[] | undefined, path: readonly string[]) => {
    let node: StageNodeData | undefined;
    for (const segment of path) {
      node = nodes?.find((candidate) => candidate.id === segment);
      if (!node) return undefined;
      nodes = node.children;
    }
    return node;
  };
  data.regionBindings?.forEach((binding, index) => {
    const path = `${base}/regionBindings/${index}`;
    const identity = JSON.stringify([binding.slotId, binding.node, binding.regionId]);
    let nodes: readonly StageNodeData[] | undefined = mountedStages.get(binding.slotId)?.nodes;
    for (const instancePath of binding.node.compositionInstances) {
      const instance = findNode(nodes, instancePath);
      nodes = instance?.composition
        ? project.compositions[instance.composition.$ref.id]?.data.nodes
        : undefined;
    }
    const node = findNode(nodes, binding.node.terminal);
    const region =
      node?.inputRegions?.find((candidate) => candidate.id === binding.regionId) ??
      (node?.id === binding.regionId ? node.inputRegion : undefined);
    if (
      !slots.has(binding.slotId) ||
      boundRegions.has(identity) ||
      !region ||
      region.target ||
      region.signal
    )
      diagnostics.push(
        diagnostic(
          path,
          'Binding requires one unique neutral mounted Input Region.',
          'error',
          'spatial.invalid_region_binding',
        ),
      );
    boundRegions.add(identity);
    const target = binding.target;
    if (target.kind === 'exit' && !data.exits.some((exit) => exit.id === target.exitId))
      diagnostics.push(
        diagnostic(
          `${path}/target/exitId`,
          'Room Exit target is missing.',
          'error',
          'spatial.invalid_region_target',
        ),
      );
    else if (
      target.kind === 'owner-feature' &&
      !data.features.some((feature) => feature.id === target.featureId)
    )
      diagnostics.push(
        diagnostic(
          `${path}/target/featureId`,
          'Room Feature target is missing.',
          'error',
          'spatial.invalid_region_target',
        ),
      );
  });
  if (
    !data.description.source ||
    (data.description.source.kind === 'inline' && !data.description.source.text.trim())
  )
    diagnostics.push(diagnostic(`${base}/description`, 'Room description is empty.', 'warning'));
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
  uniqueIds(data.features, `${base}/features`, 'Feature', diagnostics);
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
