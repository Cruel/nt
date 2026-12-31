import { projectEdits } from '@/commands/project-editing';
import { useNativeFieldDraftStore } from '@/commands/native-field-drafts';
import {
  ProjectFieldError,
  ProjectFieldInput,
  ProjectFieldSelect,
} from '@/commands/use-project-field';
import { GameplayFieldCheckbox, useGameplayRecordField } from '@/commands/gameplay-record-fields';
import type { ProjectFieldController } from '@/commands/use-project-field';
import type { JsonValue } from '@/project/json-value';
import { GameplayArchetypeControls } from '@/components/GameplayArchetypeControls';
import { GameplayInventoriesField } from '@/components/inventories/GameplayInventoriesField';
import { MaterialApplicationEditor } from '@/components/materials/MaterialApplicationEditor';
import { SpeechBlipEditor } from '@/components/speech-blip/SpeechBlipEditor';
import {
  OwnerLocalPropertiesEditor,
  type OwnerPropertyTraitState,
} from '@/components/properties/OwnerLocalPropertiesEditor';
import { RecordPropertyArrayDrafts } from '@/components/properties/RecordPropertyArrayDrafts';
import { ExpressionWeightField } from '@/components/ExpressionWeightField';
import { Badge } from '@/components/ui/badge';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
import { DerivedPreviewPane } from '@/preview/DerivedPreviewPane';
import { createCharacterProfile, switchCharacterProfileKind } from '@/project/character-operations';
import {
  BlinkTimingFields,
  ModelCharacterProfileFields,
  ModelExpressionFields,
  ModelAppearanceFields,
  ModelGestureFields,
  ModelIdleFields,
} from './ModelCharacterFields';
import { useModelAssetCatalog } from '../assets/useVrmaClips';
import { useEntityUsagesStore } from '@/project/entity-usages-store';
import {
  ownerLocalPropertyReferences,
  renameOwnerLocalPropertyReferencePatches,
} from '@/project/owner-local-property-references';
import { useProjectStore } from '@/project/project-store';
import { buildJsonPointer } from '@/project/json-pointer';
import { toJsonValue } from '@/project/json-value';
import { recordSaveUnitId } from '@/project/save-unit-registry';
import { useBottomPanelStore } from '@/workbench/bottom-panel-store';
import type { WorkbenchEditorProps } from '@/workbench/editor-registry';
import {
  captureScrollViewState,
  restoreScrollViewState,
  useWorkbenchEditorTabState,
  type ScrollViewState,
  type WorkbenchTabStatePayload,
} from '@/workbench/workbench-tab-state';
import { useMemo, useRef, useState } from 'react';
import type { Visual } from '../../../shared/project-schema/authoring-animations';
import {
  resolveArchetypeConfiguration,
  resolveGameplayInstanceRecord,
} from '../../../shared/project-schema/authoring-archetypes';
import { parseAssetData } from '../../../shared/project-schema/authoring-assets';
import {
  characterAssetRef,
  characterIdleKindValues,
  defaultCharacterData,
  parseCharacterData,
  presentationClockValues,
  type CharacterData,
  type CharacterData as AnyCharacterData,
  type Model3dProfileData,
  type CharacterPresentationProfileData as AnyProfile,
  type CharacterIdleData,
  type CharacterLayerCompositionData,
  type CharacterLayerOverrideData,
  type CharacterPoseData,
  type Layered2dProfileData as CharacterPresentationProfileData,
} from '../../../shared/project-schema/authoring-characters';
import { isAuthoringProjectView } from '../../../shared/project-schema/authoring-project-view';
import type { OwnerLocalProperty } from '../../../shared/project-schema/authoring-properties';
import {
  buildCharacterPreviewDocumentData,
  characterPreviewRevision,
  resolveCharacterPresentationLayers,
} from '../../../shared/project-schema/character-project';

const CHARACTER_EDITOR_TAB_STATE_SCHEMA = 'noveltea.editor.tab-state.character';

interface CharacterEditorTabStatePayload {
  scroll?: ScrollViewState;
}

type CharacterEditorTabState = WorkbenchTabStatePayload & {
  schema: typeof CHARACTER_EDITOR_TAB_STATE_SCHEMA;
  payload?: CharacterEditorTabStatePayload;
};

function isScrollViewState(value: unknown): value is ScrollViewState {
  return (
    typeof value === 'object' &&
    value !== null &&
    !Array.isArray(value) &&
    typeof (value as ScrollViewState).scrollTop === 'number' &&
    typeof (value as ScrollViewState).scrollLeft === 'number'
  );
}

function parseCharacterEditorTabState(
  value: WorkbenchTabStatePayload,
): CharacterEditorTabStatePayload | null {
  if (
    value.schema !== CHARACTER_EDITOR_TAB_STATE_SCHEMA ||
    typeof value.payload !== 'object' ||
    value.payload === null ||
    Array.isArray(value.payload)
  )
    return null;
  const payload = value.payload as Record<string, unknown>;
  return {
    scroll: isScrollViewState(payload.scroll) ? payload.scroll : undefined,
  };
}

function CharacterInitialLocationField({
  characterId,
  tabId,
  value,
  rooms,
}: {
  characterId: string;
  tabId: string;
  value: CharacterData['initialWorldState']['location'];
  rooms: readonly { roomId: string; roomLabel: string }[];
}) {
  const draft = useGameplayRecordField({
    record: { collection: 'characters', id: characterId },
    tabId,
    field: '/initialWorldState/location',
    value: toJsonValue(value),
    label: 'Update character initial location',
  });
  const location = draft.value as CharacterData['initialWorldState']['location'];
  return (
    <>
      <Select
        value={location.kind === 'unplaced' ? '__unplaced__' : location.room.$ref.id}
        onValueChange={(selected) => {
          draft.change(
            toJsonValue(
              selected === '__unplaced__'
                ? { kind: 'unplaced' }
                : { kind: 'room', room: { $ref: { collection: 'rooms', id: String(selected) } } },
            ),
          );
          draft.endSession();
        }}
      >
        <SelectItem value="__unplaced__">Unplaced</SelectItem>
        {rooms.map((room) => (
          <SelectItem key={room.roomId} value={room.roomId}>
            {room.roomLabel} ({room.roomId})
          </SelectItem>
        ))}
      </Select>
      <ProjectFieldError field={draft} />
    </>
  );
}

function nextUniqueId(existing: Iterable<string>, base: string) {
  const used = new Set(existing);
  if (!used.has(base)) return base;
  for (let index = 2; index < 1000; index += 1) {
    const candidate = `${base}-${index}`;
    if (!used.has(candidate)) return candidate;
  }
  return `${base}-${Date.now()}`;
}

function toNumber(value: string, fallback: number) {
  const next = Number.parseFloat(value);
  return Number.isFinite(next) ? next : fallback;
}

function refValue(ref: { $ref: { id: string } } | null | undefined) {
  return ref?.$ref.id ?? '__none__';
}

function visualValue(visual: Visual | null | undefined) {
  if (!visual) return '__none__';
  return visual.kind === 'image'
    ? `image:${visual.image.$ref.id}`
    : `animation:${visual.animation.$ref.id}:${visual.motionId ?? ''}`;
}

function selectedVisual(value: string): Visual {
  const [kind, id, motion] = value.split(':');
  return kind === 'image'
    ? { kind: 'image', image: characterAssetRef(id!) }
    : {
        kind: 'animation',
        animation: { $ref: { collection: 'animations', id: id! } },
        motionId: motion || null,
        playback: null,
      };
}

/** Stable-ID array replacement against the latest presentation revision,
 * shared by the nested Character profile/pose/expression/idle editors. */
function stageCharacterItem<T extends { id: string }>(
  draft: ProjectFieldController<JsonValue>,
  items: readonly T[],
  id: string,
  patch: Partial<T>,
) {
  mutateCharacterItem(draft, items, id, (entry) => ({ ...entry, ...patch }));
}

function mutateCharacterItem<T extends { id: string }>(
  draft: ProjectFieldController<JsonValue>,
  items: readonly T[],
  id: string,
  mutate: (entry: T) => T,
) {
  const staged = useNativeFieldDraftStore.getState().entries[draft.fieldKey]?.value;
  const latest = Array.isArray(staged) ? (staged as T[]) : items;
  if (!latest.some((entry) => entry.id === id)) return;
  // Optional authoring fields are removed, not represented by JSON null.
  // Explicit nullable fields retain null; nested sparse edits must also omit
  // undefined before entering the native field-draft JSON boundary.
  draft.change(
    JSON.parse(
      JSON.stringify(latest.map((entry) => (entry.id === id ? mutate(entry) : entry))),
    ) as JsonValue,
  );
}

type CharacterAppearanceData = CharacterData['appearances'][number];
type CharacterExpressionData = CharacterData['expressions'][number];
type CharacterGestureData = CharacterData['gestures'][number];

function profileForPreview(data: CharacterData) {
  return (
    data.profiles.find((profile) => profile.id === data.defaults.profileId) ??
    data.profiles[0] ??
    null
  );
}

function poseForPreview(profile: AnyProfile | null, poseId?: string) {
  if (!profile) return null;
  return (
    profile.poses.find((pose) => pose.id === (poseId ?? profile.defaultPoseId)) ??
    profile.poses.find((pose) => pose.id === profile.defaultPoseId) ??
    profile.poses[0] ??
    null
  );
}

function expressionForPreview(data: CharacterData) {
  return (
    data.expressions.find((expression) => expression.id === data.defaults.expressionId) ??
    data.expressions[0] ??
    null
  );
}

export function CharacterEditor({ tab }: WorkbenchEditorProps) {
  const scrollRef = useRef<HTMLDivElement | null>(null);
  const projectDocument = useProjectStore((state) => state.document);
  const setUsages = useEntityUsagesStore((state) => state.setUsages);
  const setActiveBottomPanel = useBottomPanelStore((state) => state.setActivePanelId);
  const characterId = tab.resource?.entityId;
  const project = isAuthoringProjectView(projectDocument) ? projectDocument : null;
  const record = characterId && project ? project.characters[characterId] : null;
  const effectiveRecord =
    project && record ? resolveGameplayInstanceRecord(project, 'character', record) : record;
  const inheritedPropertyConfiguration =
    project && record?.archetype
      ? resolveArchetypeConfiguration(project, record.archetype.$ref.id)
      : null;
  const parsedData = parseCharacterData(effectiveRecord?.data);
  const acknowledgedData =
    parsedData ?? defaultCharacterData(record?.label ?? characterId ?? 'Character');
  const profilesDraft = useGameplayRecordField({
    record: { collection: 'characters', id: characterId ?? '__missing__' },
    tabId: tab.id,
    field: '/profiles',
    value: toJsonValue(acknowledgedData.profiles),
    label: 'Update character presentation profiles',
  });
  const expressionsDraft = useGameplayRecordField({
    record: { collection: 'characters', id: characterId ?? '__missing__' },
    tabId: tab.id,
    field: '/expressions',
    value: toJsonValue(acknowledgedData.expressions),
    label: 'Update character expressions',
  });
  const appearancesDraft = useGameplayRecordField({
    record: { collection: 'characters', id: characterId ?? '__missing__' },
    tabId: tab.id,
    field: '/appearances',
    value: toJsonValue(acknowledgedData.appearances),
    label: 'Update character appearances',
  });
  const idlesDraft = useGameplayRecordField({
    record: { collection: 'characters', id: characterId ?? '__missing__' },
    tabId: tab.id,
    field: '/idles',
    value: toJsonValue(acknowledgedData.idles),
    label: 'Update character idle behavior',
  });
  const gesturesDraft = useGameplayRecordField({
    record: { collection: 'characters', id: characterId ?? '__missing__' },
    tabId: tab.id,
    field: '/gestures',
    value: toJsonValue(acknowledgedData.gestures),
    label: 'Update character gestures',
  });
  const draftData: AnyCharacterData = {
    ...acknowledgedData,
    profiles: profilesDraft.value as typeof acknowledgedData.profiles,
    expressions: expressionsDraft.value as typeof acknowledgedData.expressions,
    appearances: appearancesDraft.value as typeof acknowledgedData.appearances,
    idles: idlesDraft.value as CharacterData['idles'],
    gestures: gesturesDraft.value as typeof acknowledgedData.gestures,
  };
  const [newModelAsset, setNewModelAsset] = useState('');
  const [newProfileKind, setNewProfileKind] = useState<'layered-2d' | 'model-3d'>('layered-2d');
  const [modelCatalogRequested, setModelCatalogRequested] = useState(false);
  const { inspections, renderableAssetIds, vrmaClips } = useModelAssetCatalog(
    modelCatalogRequested ||
      newProfileKind === 'model-3d' ||
      draftData.profiles.some((profile) => profile.kind === 'model-3d'),
    draftData.profiles.flatMap((profile) =>
      profile.kind === 'model-3d' ? [profile.asset.$ref.id] : [],
    ),
  );
  const [previewSelection, setPreviewSelection] = useState<{
    characterId?: string;
    profileId?: string;
    poseId?: string;
    expressionId?: string;
    weight?: number;
    appearanceId?: string;
    idleId?: string;
    gestureId?: string;
    speechPreviewLevel?: number;
  }>({});
  const modelAssets = Object.entries(project?.assets ?? {})
    .filter(([id, asset]) => asset.data.kind === 'model' && renderableAssetIds.includes(id))
    .map(([id, asset]) => ({ id, label: asset.label }));
  const modelAssetId = modelAssets.some((asset) => asset.id === newModelAsset)
    ? newModelAsset
    : modelAssets[0]?.id;
  const imageAssets = project
    ? Object.entries(project.assets)
        .filter(([, asset]) => parseAssetData(asset.data)?.kind === 'image')
        .map(([id, asset]) => ({ id, label: asset.label }))
    : [];
  const visualOptions = [
    ...imageAssets.map((asset) => ({ id: `image:${asset.id}`, label: asset.label })),
    ...Object.entries(project?.animations ?? {}).flatMap(([id, animation]) => [
      { id: `animation:${id}:`, label: `${animation.label} (default motion)` },
      ...animation.data.motions.map((motion) => ({
        id: `animation:${id}:${motion.id}`,
        label: `${animation.label} · ${motion.id}`,
      })),
    ]),
  ];
  const audioAssets = project
    ? Object.entries(project.assets)
        .filter(([, asset]) => parseAssetData(asset.data)?.kind === 'audio')
        .map(([id, asset]) => ({ id, label: asset.label }))
    : [];
  const rooms = project
    ? Object.entries(project.rooms).map(([roomId, room]) => ({ roomId, roomLabel: room.label }))
    : [];

  useWorkbenchEditorTabState<CharacterEditorTabState>(
    tab.id,
    useMemo(
      () => ({
        schema: CHARACTER_EDITOR_TAB_STATE_SCHEMA,
        captureTabState: () => ({
          schema: CHARACTER_EDITOR_TAB_STATE_SCHEMA,
          payload: {
            scroll: captureScrollViewState(scrollRef.current),
          },
        }),
        restoreTabState: (state: CharacterEditorTabState) => {
          const parsed = parseCharacterEditorTabState(state);
          if (!parsed) return;
          window.requestAnimationFrame(() =>
            restoreScrollViewState(scrollRef.current, parsed.scroll),
          );
        },
      }),
      [],
    ),
  );

  if (!characterId || !record || !project)
    return <div className="p-4 text-sm text-muted-foreground">Character record not found.</div>;
  const data = draftData;
  const layeredProfiles = data.profiles.filter((profile) => profile.kind !== 'model-3d');
  const modelProfiles = data.profiles.filter((profile) => profile.kind === 'model-3d');
  const layeredProfile = (id: string) => layeredProfiles.find((profile) => profile.id === id);

  const activeCharacterId = characterId;
  const activeRecord = record;
  const activeProject = project;
  const materialPropertyOptionsById = new Map<
    string,
    { id: string; contract: { type: string; label?: string | null } }
  >();
  for (const property of inheritedPropertyConfiguration?.defaultProperties ?? [])
    materialPropertyOptionsById.set(property.id, {
      id: property.id,
      contract: { type: property.type, label: property.label ?? property.id },
    });
  for (const traitId of effectiveRecord?.traits ?? activeRecord.traits ?? [])
    for (const property of activeProject.traits[traitId]?.properties ?? [])
      materialPropertyOptionsById.set(property.id, {
        id: property.id,
        contract: { type: property.type, label: property.label ?? property.id },
      });
  for (const property of activeRecord.localProperties ?? [])
    materialPropertyOptionsById.set(property.id, {
      id: property.id,
      contract: { type: property.type, label: property.label ?? property.id },
    });
  const characterMaterialProperties = [...materialPropertyOptionsById.values()].sort(
    (left, right) => left.id.localeCompare(right.id),
  );
  const revision = characterPreviewRevision(activeProject, activeCharacterId);
  const previewDocument = {
    kind: 'character-preview' as const,
    recordId: activeCharacterId,
    revision,
    data: buildCharacterPreviewDocumentData(activeProject, activeCharacterId),
  };
  // Preview selection is disposable; only acknowledged profiles/semantic IDs
  // may be sent to the native focused graph.
  const selection = previewSelection.characterId === activeCharacterId ? previewSelection : {};
  const previewProfile =
    acknowledgedData.profiles.find(
      (profile) => profile.id === selection.profileId && profile.kind === 'model-3d',
    ) ?? profileForPreview(acknowledgedData);
  const previewPose = poseForPreview(previewProfile, selection.poseId);
  const previewExpression =
    acknowledgedData.expressions.find((expression) => expression.id === selection.expressionId) ??
    expressionForPreview(acknowledgedData);
  const previewAppearance = acknowledgedData.appearances.find(
    (appearance) =>
      appearance.id === (selection.appearanceId ?? acknowledgedData.defaults.appearanceId),
  );
  const previewIdle = acknowledgedData.idles.find(
    (idle) => idle.id === (selection.idleId ?? acknowledgedData.defaults.idleId),
  );
  const previewGesture = acknowledgedData.gestures.find(
    (gesture) =>
      gesture.id === selection.gestureId &&
      gesture.profiles.some(
        (mapping) => mapping.profileId === previewProfile?.id && 'clip' in mapping,
      ),
  );
  const setPreview = (patch: Partial<typeof previewSelection>) =>
    setPreviewSelection({ ...selection, characterId: activeCharacterId, ...patch });
  const previewLayers = resolveCharacterPresentationLayers(data);

  function commit(next: CharacterData, label = 'Update character') {
    const request = projectEdits.recordData({
      record: { collection: 'characters', id: activeCharacterId },
      before: data,
      after: next,
      label,
    });
    if (request) void projectEdits.execute(request);
  }

  const characterField = (relativePath: string, next: string | null, label: string) =>
    projectEdits.recordField({
      record: { collection: 'characters', id: activeCharacterId },
      field: relativePath,
      value: next,
      label,
    });

  function commitLocalProperties(
    localProperties: OwnerLocalProperty[],
    change?: { kind: 'rename'; fromId: string; toId: string },
  ) {
    void projectEdits.execute({
      type: 'project.applyPatch',
      label: `Update ${activeCharacterId} Properties`,
      payload: [
        {
          op: Object.prototype.hasOwnProperty.call(activeRecord, 'localProperties')
            ? 'replace'
            : 'add',
          path: `/characters/${activeCharacterId}/localProperties`,
          value: localProperties,
        },
        ...(change
          ? renameOwnerLocalPropertyReferencePatches(
              activeProject,
              { kind: 'character', id: activeCharacterId },
              change.fromId,
              change.toId,
            )
          : []),
      ],
      originSaveUnitId: recordSaveUnitId('characters', activeCharacterId),
      persistencePolicy: 'manual-save',
    });
  }

  function commitPropertyTraitState(state: OwnerPropertyTraitState) {
    void projectEdits.execute({
      type: 'project.applyPatch',
      label: `Update ${activeCharacterId} Trait Properties`,
      payload: [
        {
          op: Object.prototype.hasOwnProperty.call(activeRecord, 'traits') ? 'replace' : 'add',
          path: `/characters/${activeCharacterId}/traits`,
          value: state.traits,
        },
        {
          op: Object.prototype.hasOwnProperty.call(activeRecord, 'localProperties')
            ? 'replace'
            : 'add',
          path: `/characters/${activeCharacterId}/localProperties`,
          value: state.localProperties,
        },
      ],
      originSaveUnitId: recordSaveUnitId('characters', activeCharacterId),
      persistencePolicy: 'manual-save',
    });
  }

  function patchDefaults(patch: Partial<CharacterData['defaults']>) {
    commit({ ...data, defaults: { ...data.defaults, ...patch } }, 'Update character defaults');
  }

  function replaceProfile(
    profileId: string,
    patch: Partial<CharacterPresentationProfileData> | Partial<Model3dProfileData>,
  ) {
    mutateCharacterItem(
      profilesDraft,
      data.profiles,
      profileId,
      (profile) => ({ ...profile, ...patch }) as AnyProfile,
    );
  }

  function replacePose(profileId: string, poseId: string, patch: Partial<CharacterPoseData>) {
    mutateCharacterItem(profilesDraft, data.profiles, profileId, (profile) =>
      profile.kind === 'model-3d'
        ? profile
        : {
            ...profile,
            poses: profile.poses.map((pose) => (pose.id === poseId ? { ...pose, ...patch } : pose)),
          },
    );
  }

  function mutatePoseLayer(
    profileId: string,
    poseId: string,
    layerId: string,
    mutate: (layer: CharacterLayerCompositionData) => CharacterLayerCompositionData,
  ) {
    mutateCharacterItem(profilesDraft, data.profiles, profileId, (profile) =>
      profile.kind === 'model-3d'
        ? profile
        : {
            ...profile,
            poses: profile.poses.map((pose) =>
              pose.id === poseId
                ? {
                    ...pose,
                    layers: pose.layers.map((layer) =>
                      layer.layerId === layerId ? mutate(layer) : layer,
                    ),
                  }
                : pose,
            ),
          },
    );
  }

  function replacePoseLayer(
    profileId: string,
    poseId: string,
    layerId: string,
    patch: Partial<CharacterLayerCompositionData>,
  ) {
    mutatePoseLayer(profileId, poseId, layerId, (layer) => ({ ...layer, ...patch }));
  }

  function replaceAnimationClip(
    profileId: string,
    clipId: string,
    patch: Partial<CharacterPresentationProfileData['animationClips'][number]>,
  ) {
    mutateCharacterItem(profilesDraft, data.profiles, profileId, (profile) =>
      profile.kind === 'model-3d'
        ? profile
        : {
            ...profile,
            animationClips: profile.animationClips.map((clip) =>
              clip.id === clipId ? { ...clip, ...patch } : clip,
            ),
          },
    );
  }

  function replaceExpression(expressionId: string, patch: Partial<CharacterExpressionData>) {
    stageCharacterItem(expressionsDraft, data.expressions, expressionId, patch);
  }

  function replaceAppearance(appearanceId: string, patch: Partial<CharacterAppearanceData>) {
    stageCharacterItem(appearancesDraft, data.appearances, appearanceId, patch);
  }

  function replaceSemanticOverride(
    kind: 'expression' | 'appearance',
    entryId: string,
    profileId: string,
    layerId: string,
    patch: Partial<CharacterLayerOverrideData>,
  ) {
    const entries = kind === 'expression' ? data.expressions : data.appearances;
    const entry = entries.find((candidate) => candidate.id === entryId);
    if (!entry) return;
    const currentProfile = entry.profiles.find(
      (candidate) => candidate.profileId === profileId && 'layers' in candidate,
    );
    if (currentProfile && !('layers' in currentProfile)) return;
    const currentLayer = currentProfile?.layers.find((candidate) => candidate.layerId === layerId);
    const nextLayer = { layerId, ...currentLayer, ...patch };
    const layers = currentProfile
      ? currentProfile.layers.some((candidate) => candidate.layerId === layerId)
        ? currentProfile.layers.map((candidate) =>
            candidate.layerId === layerId ? nextLayer : candidate,
          )
        : [...currentProfile.layers, nextLayer]
      : [nextLayer];
    const profiles = currentProfile
      ? entry.profiles.map((candidate) =>
          candidate.profileId === profileId ? { ...candidate, layers } : candidate,
        )
      : [...entry.profiles, { profileId, layers }];
    if (kind === 'expression') replaceExpression(entryId, { profiles });
    else replaceAppearance(entryId, { profiles });
  }

  function replaceIdle(idleId: string, patch: Partial<CharacterIdleData>) {
    stageCharacterItem(idlesDraft, data.idles, idleId, patch);
  }

  function replaceGesture(gestureId: string, patch: Partial<CharacterGestureData>) {
    stageCharacterItem(gesturesDraft, data.gestures, gestureId, patch);
  }

  function addAnimationClip(profileId: string) {
    const profile = layeredProfile(profileId);
    if (!profile) return;
    const id = nextUniqueId(
      profile.animationClips.map((clip) => clip.id),
      'animation',
    );
    replaceProfile(profileId, {
      animationClips: [
        ...profile.animationClips,
        {
          id,
          label: 'Animation',
          clock: 'gameplay',
          frames: [{ durationMs: 120, layers: [] }],
        },
      ],
    });
  }

  function deleteAnimationClip(profileId: string, clipId: string) {
    const profile = layeredProfile(profileId);
    if (!profile) return;
    const nextProfile = {
      ...profile,
      animationClips: profile.animationClips.filter((clip) => clip.id !== clipId),
      automaticAnimations: {
        blink:
          profile.automaticAnimations.blink?.clipId === clipId
            ? null
            : profile.automaticAnimations.blink,
        speaking:
          profile.automaticAnimations.speaking?.clipId === clipId
            ? null
            : profile.automaticAnimations.speaking,
      },
    };
    commit(
      {
        ...data,
        profiles: data.profiles.map((candidate) =>
          candidate.id === profileId ? nextProfile : candidate,
        ),
        gestures: data.gestures.map((gesture) => ({
          ...gesture,
          profiles: gesture.profiles.filter(
            (candidate) =>
              !(
                candidate.profileId === profileId &&
                'clipId' in candidate &&
                candidate.clipId === clipId
              ),
          ),
        })),
      },
      'Delete character animation clip',
    );
  }

  function replaceAnimationFrame(
    profileId: string,
    clipId: string,
    frameIndex: number,
    patch: Partial<CharacterPresentationProfileData['animationClips'][number]['frames'][number]>,
  ) {
    const profile = layeredProfile(profileId);
    const clip = profile?.animationClips.find((item) => item.id === clipId);
    if (!clip) return;
    replaceAnimationClip(profileId, clipId, {
      frames: clip.frames.map((frame, index) =>
        index === frameIndex ? { ...frame, ...patch } : frame,
      ),
    });
  }

  function setAnimationFrameLayer(
    profileId: string,
    clipId: string,
    frameIndex: number,
    layerId: string,
    enabled: boolean,
  ) {
    const profile = layeredProfile(profileId);
    const clip = profile?.animationClips.find((item) => item.id === clipId);
    const frame = clip?.frames[frameIndex];
    if (!frame) return;
    replaceAnimationFrame(profileId, clipId, frameIndex, {
      layers: enabled
        ? frame.layers.some((layer) => layer.layerId === layerId)
          ? frame.layers
          : [...frame.layers, { layerId }]
        : frame.layers.filter((layer) => layer.layerId !== layerId),
    });
  }

  function replaceAnimationFrameLayer(
    profileId: string,
    clipId: string,
    frameIndex: number,
    layerId: string,
    patch: Partial<
      CharacterPresentationProfileData['animationClips'][number]['frames'][number]['layers'][number]
    >,
  ) {
    const profile = layeredProfile(profileId);
    const clip = profile?.animationClips.find((item) => item.id === clipId);
    const frame = clip?.frames[frameIndex];
    if (!frame) return;
    replaceAnimationFrame(profileId, clipId, frameIndex, {
      layers: frame.layers.map((layer) =>
        layer.layerId === layerId ? { ...layer, ...patch } : layer,
      ),
    });
  }

  function addGesture() {
    const id = nextUniqueId(
      data.gestures.map((gesture) => gesture.id),
      'gesture',
    );
    commit(
      { ...data, gestures: [...data.gestures, { id, label: 'Gesture', profiles: [] }] },
      'Add character gesture',
    );
  }

  function deleteGesture(gestureId: string) {
    commit(
      { ...data, gestures: data.gestures.filter((gesture) => gesture.id !== gestureId) },
      'Delete character gesture',
    );
  }

  function setGestureProfile(gestureId: string, profileId: string, clipId: string | null) {
    const gesture = data.gestures.find((item) => item.id === gestureId);
    if (!gesture) return;
    const existing = gesture.profiles.find((item) => item.profileId === profileId);
    replaceGesture(gestureId, {
      profiles:
        clipId === null
          ? gesture.profiles.filter((item) => item.profileId !== profileId)
          : existing
            ? gesture.profiles.map((item) =>
                item.profileId === profileId ? { ...item, clipId } : item,
              )
            : [...gesture.profiles, { profileId, clipId, cues: [] }],
    });
  }

  function addGestureCue(
    gestureId: string,
    profileId: string,
    kind: CharacterGestureData['profiles'][number]['cues'][number]['kind'],
  ) {
    const gesture = data.gestures.find((item) => item.id === gestureId);
    const profile = gesture?.profiles.find((item) => item.profileId === profileId);
    if (!gesture || !profile) return;
    const id = nextUniqueId(
      profile.cues.map((cue) => cue.id),
      'cue',
    );
    const cue =
      kind === 'presentation'
        ? ({ kind, id, atMs: 0, event: 'accent' } as const)
        : ({
            kind,
            id,
            atMs: 0,
            asset: characterAssetRef(audioAssets[0]?.id ?? 'missing-audio'),
            gain: 1,
            pan: 0,
          } as const);
    replaceGesture(gestureId, {
      profiles: gesture.profiles.map((item) =>
        item.profileId === profileId ? { ...item, cues: [...item.cues, cue] } : item,
      ),
    });
  }

  function replaceGestureCue(gestureId: string, profileId: string, cueId: string, patch: object) {
    const gesture = data.gestures.find((item) => item.id === gestureId);
    if (!gesture) return;
    replaceGesture(gestureId, {
      profiles: gesture.profiles.map((item) =>
        item.profileId === profileId
          ? {
              ...item,
              cues: item.cues.map((cue) =>
                cue.id === cueId ? ({ ...cue, ...patch } as typeof cue) : cue,
              ),
            }
          : item,
      ),
    });
  }

  function deleteGestureCue(gestureId: string, profileId: string, cueId: string) {
    const gesture = data.gestures.find((item) => item.id === gestureId);
    if (!gesture) return;
    replaceGesture(gestureId, {
      profiles: gesture.profiles.map((item) =>
        item.profileId === profileId
          ? { ...item, cues: item.cues.filter((cue) => cue.id !== cueId) }
          : item,
      ),
    });
  }

  function addProfile() {
    const id = nextUniqueId(
      data.profiles.map((profile) => profile.id),
      'profile',
    );
    profilesDraft.change(
      toJsonValue([
        ...data.profiles,
        createCharacterProfile(id, 'Profile', newProfileKind, modelAssetId),
      ]),
    );
  }

  function changeProfileKind(profile: AnyProfile, kind: 'layered-2d' | 'model-3d') {
    if ((profile.kind ?? 'layered-2d') === kind || (kind === 'model-3d' && !modelAssetId)) return;
    if (
      !window.confirm(
        'Change profile type? Poses, automatic animations, and profile-specific expression, appearance, gesture and idle mappings will be reset.',
      )
    )
      return;
    commit(
      switchCharacterProfileKind(data, profile.id, kind, modelAssetId),
      'Change character profile type',
    );
  }

  function deleteProfile(profileId: string) {
    const remaining = data.profiles.filter((profile) => profile.id !== profileId);
    if (remaining.length === 0) return;
    const fallback = remaining[0]!.id;
    const removeProfileOverrides = <T extends { profiles: Array<{ profileId: string }> }>(
      entry: T,
    ) => ({
      ...entry,
      profiles: entry.profiles.filter((profile) => profile.profileId !== profileId),
    });
    commit(
      {
        ...data,
        profiles: remaining,
        defaults: {
          ...data.defaults,
          profileId: data.defaults.profileId === profileId ? fallback : data.defaults.profileId,
        },
        expressions: data.expressions.map(removeProfileOverrides),
        appearances: data.appearances.map(removeProfileOverrides),
        gestures: data.gestures.map(removeProfileOverrides),
        idles: data.idles.map((idle) =>
          idle.profiles
            ? {
                ...idle,
                profiles: idle.profiles.filter((mapping) => mapping.profileId !== profileId),
              }
            : idle,
        ),
      },
      'Delete character presentation profile',
    );
  }

  function addLayer(profileId: string) {
    const profile = layeredProfile(profileId);
    if (!profile) return;
    const id = nextUniqueId(
      profile.layers.map((layer) => layer.id),
      'layer',
    );
    replaceProfile(profileId, {
      layers: [...profile.layers, { id, label: 'Layer', role: null }],
      poses: profile.poses.map((pose) => ({
        ...pose,
        layers: [
          ...pose.layers,
          {
            layerId: id,
            visual: null,
            materialApplication: null,
            offset: { x: 0, y: 0 },
            scale: 1,
            anchor: { x: 0.5, y: 1 },
            visible: true,
          },
        ],
      })),
    });
  }

  function deleteLayer(profileId: string, layerId: string) {
    const profile = layeredProfile(profileId);
    if (!profile || profile.layers.length <= 1) return;
    const stripOverrides = <
      T extends { profiles: Array<{ profileId: string; layers?: CharacterLayerOverrideData[] }> },
    >(
      entry: T,
    ) => ({
      ...entry,
      profiles: entry.profiles.map((candidate) =>
        candidate.profileId === profileId && candidate.layers
          ? { ...candidate, layers: candidate.layers.filter((layer) => layer.layerId !== layerId) }
          : candidate,
      ),
    });
    commit(
      {
        ...data,
        profiles: data.profiles.map((candidate) =>
          candidate.id === profileId && candidate.kind !== 'model-3d'
            ? {
                ...candidate,
                layers: candidate.layers.filter((layer) => layer.id !== layerId),
                poses: candidate.poses.map((pose) => ({
                  ...pose,
                  layers: pose.layers.filter((layer) => layer.layerId !== layerId),
                })),
                animationClips: candidate.animationClips.map((clip) => ({
                  ...clip,
                  frames: clip.frames.map((frame) => ({
                    ...frame,
                    layers: frame.layers.filter((layer) => layer.layerId !== layerId),
                  })),
                })),
                automaticAnimations: {
                  blink:
                    candidate.automaticAnimations.blink &&
                    candidate.layers.find((layer) => layer.id === layerId)?.role ===
                      candidate.automaticAnimations.blink.role
                      ? null
                      : candidate.automaticAnimations.blink,
                  speaking:
                    candidate.automaticAnimations.speaking &&
                    candidate.layers.find((layer) => layer.id === layerId)?.role ===
                      candidate.automaticAnimations.speaking.role
                      ? null
                      : candidate.automaticAnimations.speaking,
                },
              }
            : candidate,
        ),
        expressions: data.expressions.map(stripOverrides),
        appearances: data.appearances.map(stripOverrides),
      },
      'Delete character presentation layer',
    );
  }

  function addPose(profileId: string) {
    const profile = layeredProfile(profileId);
    if (!profile) return;
    const id = nextUniqueId(
      profile.poses.map((pose) => pose.id),
      'pose',
    );
    replaceProfile(profileId, {
      poses: [
        ...profile.poses,
        {
          id,
          label: 'Pose',
          layers: profile.layers.map((layer) => ({
            layerId: layer.id,
            visual: null,
            materialApplication: null,
            offset: { x: 0, y: 0 },
            scale: 1,
            anchor: { x: 0.5, y: 1 },
            visible: true,
          })),
        },
      ],
    });
  }

  function deletePose(profileId: string, poseId: string) {
    const profile = layeredProfile(profileId);
    if (!profile) return;
    const remaining = profile.poses.filter((pose) => pose.id !== poseId);
    if (remaining.length === 0) return;
    const fallback = remaining[0]!.id;
    replaceProfile(profileId, {
      poses: remaining,
      defaultPoseId: profile.defaultPoseId === poseId ? fallback : profile.defaultPoseId,
    });
  }

  function addExpression() {
    const id = nextUniqueId(
      data.expressions.map((expression) => expression.id),
      'expression',
    );
    commit(
      {
        ...data,
        expressions: [...data.expressions, { id, label: 'Expression', profiles: [] }],
      },
      'Add character expression',
    );
  }

  function addAppearance() {
    const id = nextUniqueId(
      data.appearances.map((appearance) => appearance.id),
      'appearance',
    );
    commit(
      { ...data, appearances: [...data.appearances, { id, label: 'Appearance', profiles: [] }] },
      'Add character appearance',
    );
  }

  function deleteAppearance(appearanceId: string) {
    commit(
      {
        ...data,
        appearances: data.appearances.filter((appearance) => appearance.id !== appearanceId),
        defaults: {
          ...data.defaults,
          appearanceId:
            data.defaults.appearanceId === appearanceId ? null : data.defaults.appearanceId,
        },
      },
      'Delete character appearance',
    );
  }

  function deleteExpression(expressionId: string) {
    const remaining = data.expressions.filter((expression) => expression.id !== expressionId);
    if (remaining.length === 0) return;
    const fallback = remaining[0]!.id;
    commit(
      {
        ...data,
        expressions: remaining,
        defaults: {
          ...data.defaults,
          expressionId:
            data.defaults.expressionId === expressionId ? fallback : data.defaults.expressionId,
        },
      },
      'Delete character expression',
    );
  }

  function addIdle() {
    const id = nextUniqueId(
      data.idles.map((idle) => idle.id),
      'idle',
    );
    commit(
      {
        ...data,
        idles: [
          ...data.idles,
          {
            id,
            label: 'Idle',
            kind: 'bob',
            amplitude: 0.01,
            periodMs: 2000,
            clock: 'gameplay',
          },
        ],
      },
      'Add character idle',
    );
  }

  function deleteIdle(idleId: string) {
    commit(
      {
        ...data,
        idles: data.idles.filter((idle) => idle.id !== idleId),
        defaults: {
          ...data.defaults,
          idleId: data.defaults.idleId === idleId ? null : data.defaults.idleId,
        },
      },
      'Delete character idle',
    );
  }

  return (
    <div ref={scrollRef} className="flex h-full min-h-0 flex-col overflow-auto bg-background p-4">
      <div className="flex items-start gap-3">
        <div className="min-w-0 flex-1">
          <div className="flex items-center gap-2">
            <h2 className="truncate text-lg font-semibold">{activeRecord.label}</h2>
            <Badge variant="outline">{activeCharacterId}</Badge>
          </div>
          <p className="mt-1 text-xs text-muted-foreground">
            Character dialogue style, poses, expressions, sprites, material overrides, and live
            preview.
          </p>
        </div>
      </div>

      {!parsedData ? (
        <div className="mt-3 rounded border border-destructive/40 bg-destructive/10 p-2 text-xs text-destructive">
          Character data was invalid; showing editable defaults until you apply a change.
        </div>
      ) : null}

      <div className="mt-4">
        <GameplayArchetypeControls
          project={project}
          collection="characters"
          entityId={characterId}
          record={record}
          kind="character"
        />
      </div>

      <div className="mt-4">
        <RecordPropertyArrayDrafts
          collection="characters"
          recordId={activeCharacterId}
          tabId={tab.id}
          fieldName="localProperties"
          properties={activeRecord.localProperties ?? []}
        >
          {(properties, changeProperties) => (
            <OwnerLocalPropertiesEditor
              ownerLabel={`Character '${activeRecord.label}'`}
              properties={properties}
              onChange={(next, change) =>
                change ? commitLocalProperties(next, change) : changeProperties(next)
              }
              traits={activeProject.traits}
              ownerKind="character"
              attachedTraits={effectiveRecord?.traits ?? activeRecord.traits ?? []}
              inheritedTraits={inheritedPropertyConfiguration?.traits ?? []}
              inheritedProperties={(inheritedPropertyConfiguration?.defaultProperties ?? []).map(
                (property) => ({
                  property,
                  sourceLabel: activeRecord.archetype
                    ? (activeProject.archetypes[activeRecord.archetype.$ref.id]?.label ??
                      'Archetype')
                    : 'Archetype',
                }),
              )}
              traitColorFor={(traitId) =>
                activeProject.editor.recordMetadata.traits?.[traitId]?.color ?? null
              }
              onTraitStateChange={commitPropertyTraitState}
              usageCountFor={(propertyId) =>
                ownerLocalPropertyReferences(
                  activeProject,
                  { kind: 'character', id: activeCharacterId },
                  propertyId,
                ).length
              }
              onShowUsages={(propertyId) => {
                const usages = ownerLocalPropertyReferences(
                  activeProject,
                  { kind: 'character', id: activeCharacterId },
                  propertyId,
                );
                setUsages(
                  { collection: 'characters', id: activeCharacterId },
                  usages,
                  `character/${activeCharacterId} · ${propertyId}`,
                );
                setActiveBottomPanel('references');
              }}
            />
          )}
        </RecordPropertyArrayDrafts>
      </div>

      <div className="mt-4 grid gap-4 @7xl:grid-cols-[1fr_320px]">
        <div className="space-y-4">
          <section
            className="grid gap-3 rounded border p-3 @3xl:grid-cols-2"
            data-workbench-anchor="character.summary"
          >
            <div className="space-y-1">
              <Label>Display name</Label>
              <ProjectFieldInput
                value={data.displayName}
                tabId={tab.id}
                saveUnitId={recordSaveUnitId('characters', activeCharacterId)}
                path={buildJsonPointer(['characters', activeCharacterId, 'data', 'displayName'])}
                label="Update character display name"
                buildCommand={(next) =>
                  characterField('/displayName', next, 'Update character display name')
                }
              />
            </div>
            <div className="space-y-1">
              <Label>Dialogue name</Label>
              <ProjectFieldInput
                value={data.dialogue.name}
                tabId={tab.id}
                saveUnitId={recordSaveUnitId('characters', activeCharacterId)}
                path={buildJsonPointer([
                  'characters',
                  activeCharacterId,
                  'data',
                  'dialogue',
                  'name',
                ])}
                label="Update character dialogue name"
                buildCommand={(next) =>
                  characterField('/dialogue/name', next, 'Update character dialogue name')
                }
              />
            </div>
            <div className="space-y-1">
              <Label>Name color</Label>
              <ProjectFieldInput
                value={data.dialogue.nameColor ?? ''}
                tabId={tab.id}
                saveUnitId={recordSaveUnitId('characters', activeCharacterId)}
                path={buildJsonPointer([
                  'characters',
                  activeCharacterId,
                  'data',
                  'dialogue',
                  'nameColor',
                ])}
                label="Update character name color"
                buildCommand={(next) =>
                  characterField(
                    '/dialogue/nameColor',
                    next.trim() || null,
                    'Update character name color',
                  )
                }
                placeholder="#f8fafc or empty"
              />
            </div>
            <div className="space-y-1">
              <Label>Text color</Label>
              <ProjectFieldInput
                value={data.dialogue.textColor ?? ''}
                tabId={tab.id}
                saveUnitId={recordSaveUnitId('characters', activeCharacterId)}
                path={buildJsonPointer([
                  'characters',
                  activeCharacterId,
                  'data',
                  'dialogue',
                  'textColor',
                ])}
                label="Update character text color"
                buildCommand={(next) =>
                  characterField(
                    '/dialogue/textColor',
                    next.trim() || null,
                    'Update character text color',
                  )
                }
                placeholder="#f8fafc or empty"
              />
            </div>
            <div className="space-y-1 @3xl:col-span-2">
              <Label>Style class</Label>
              <ProjectFieldInput
                value={data.dialogue.styleClass}
                tabId={tab.id}
                saveUnitId={recordSaveUnitId('characters', activeCharacterId)}
                path={buildJsonPointer([
                  'characters',
                  activeCharacterId,
                  'data',
                  'dialogue',
                  'styleClass',
                ])}
                label="Update character style class"
                buildCommand={(next) =>
                  characterField('/dialogue/styleClass', next, 'Update character style class')
                }
                placeholder="dialogue-speaker"
              />
            </div>
            <div className="space-y-1 @3xl:col-span-2">
              <Label>Speech blip</Label>
              <SpeechBlipEditor
                value={data.dialogue.speechBlip}
                audioAssetIds={audioAssets.map((asset) => asset.id)}
                allowDisable
                onChange={(next) => {
                  const nextDialogue = { ...data.dialogue };
                  if (next === undefined) delete nextDialogue.speechBlip;
                  else nextDialogue.speechBlip = next;
                  void projectEdits.execute(
                    projectEdits.recordField({
                      record: { collection: 'characters', id: activeCharacterId },
                      field: '/dialogue',
                      value: toJsonValue(nextDialogue),
                      label: 'Update character speech blip',
                    }),
                  );
                }}
              />
            </div>
          </section>

          <section
            className="grid gap-3 rounded border p-3 @3xl:grid-cols-2"
            data-workbench-anchor="character.defaults"
          >
            <div className="space-y-1">
              <Label>Default profile</Label>
              <ProjectFieldSelect
                tabId={tab.id}
                saveUnitId={recordSaveUnitId('characters', activeCharacterId)}
                path={buildJsonPointer([
                  'characters',
                  activeCharacterId,
                  'data',
                  'defaults',
                  'profileId',
                ])}
                label="Update default character profile"
                value={data.defaults.profileId}
                buildCommand={(next) =>
                  characterField('/defaults/profileId', next, 'Update default character profile')
                }
              >
                {data.profiles.map((profile) => (
                  <SelectItem key={profile.id} value={profile.id}>
                    {profile.label} ({profile.id})
                  </SelectItem>
                ))}
              </ProjectFieldSelect>
            </div>
            <div className="space-y-1">
              <Label>Default expression</Label>
              <ProjectFieldSelect
                tabId={tab.id}
                saveUnitId={recordSaveUnitId('characters', activeCharacterId)}
                path={buildJsonPointer([
                  'characters',
                  activeCharacterId,
                  'data',
                  'defaults',
                  'expressionId',
                ])}
                label="Update default character expression"
                value={data.defaults.expressionId}
                buildCommand={(next) =>
                  characterField(
                    '/defaults/expressionId',
                    next,
                    'Update default character expression',
                  )
                }
              >
                {data.expressions.map((expression) => (
                  <SelectItem key={expression.id} value={expression.id}>
                    {expression.label} ({expression.id})
                  </SelectItem>
                ))}
              </ProjectFieldSelect>
            </div>
            <div className="space-y-1">
              <Label>Default appearance</Label>
              <Select
                value={data.defaults.appearanceId ?? '__none__'}
                onValueChange={(value) =>
                  patchDefaults({ appearanceId: value === '__none__' ? null : String(value) })
                }
              >
                <SelectItem value="__none__">No appearance</SelectItem>
                {data.appearances.map((appearance) => (
                  <SelectItem key={appearance.id} value={appearance.id}>
                    {appearance.label} ({appearance.id})
                  </SelectItem>
                ))}
              </Select>
            </div>
            <div className="space-y-1">
              <Label>Default idle</Label>
              <Select
                value={data.defaults.idleId ?? '__none__'}
                onValueChange={(value) =>
                  patchDefaults({ idleId: value === '__none__' ? null : String(value) })
                }
              >
                <SelectItem value="__none__">No idle</SelectItem>
                {data.idles.map((idle) => (
                  <SelectItem key={idle.id} value={idle.id}>
                    {idle.label} ({idle.id})
                  </SelectItem>
                ))}
              </Select>
            </div>
          </section>

          <section
            className="grid gap-3 rounded border p-3 @3xl:grid-cols-2"
            data-workbench-anchor="character.initialWorldState"
          >
            <h3 className="text-sm font-medium @3xl:col-span-2">Initial world state</h3>
            <div className="space-y-1 @3xl:col-span-2">
              <Label>Location</Label>
              <CharacterInitialLocationField
                characterId={activeCharacterId}
                tabId={tab.id}
                value={data.initialWorldState.location}
                rooms={rooms}
              />
            </div>
            <label className="flex items-center gap-2">
              <GameplayFieldCheckbox
                tabId={tab.id}
                record={{ collection: 'characters', id: activeCharacterId }}
                field="/initialWorldState/enabled"
                label="Update character initial enabled state"
                value={data.initialWorldState.enabled}
              />
              Enabled
            </label>
            <label className="flex items-center gap-2">
              <GameplayFieldCheckbox
                tabId={tab.id}
                record={{ collection: 'characters', id: activeCharacterId }}
                field="/initialWorldState/visible"
                label="Update character initial visibility"
                value={data.initialWorldState.visible}
              />
              Visible
            </label>
          </section>

          <GameplayInventoriesField
            collection="characters"
            recordId={activeCharacterId}
            tabId={tab.id}
            inventories={data.inventories}
            title="Character Inventories"
          />

          <section
            className="space-y-3 rounded border p-3"
            data-workbench-anchor="character.profiles"
          >
            <div className="flex items-center justify-between gap-2">
              <div>
                <h3 className="text-sm font-medium">Presentation profiles</h3>
                <p className="text-xs text-muted-foreground">
                  Each occurrence chooses one profile. Profiles own their ordered layers and poses.
                </p>
              </div>
              <div className="space-y-1">
                <select
                  aria-label="New profile type"
                  className="rounded border bg-background p-1 text-xs"
                  value={newProfileKind}
                  onChange={(event) =>
                    setNewProfileKind(event.currentTarget.value as typeof newProfileKind)
                  }
                >
                  <option value="layered-2d">Layered 2D</option>
                  <option value="model-3d">Model 3D</option>
                </select>
                <Button
                  size="sm"
                  variant="outline"
                  onClick={addProfile}
                  disabled={newProfileKind === 'model-3d' && !modelAssetId}
                >
                  Add Profile
                </Button>
              </div>
            </div>
            {modelAssets.length > 0 && (
              <label className="block text-xs">
                Model Asset for new or converted profile
                <select
                  className="block w-full rounded border bg-background p-1"
                  value={modelAssetId}
                  onChange={(event) => setNewModelAsset(event.currentTarget.value)}
                >
                  {modelAssets.map((asset) => (
                    <option key={asset.id} value={asset.id}>
                      {asset.label}
                    </option>
                  ))}
                </select>
              </label>
            )}
            {modelProfiles.map((profile) => (
              <div
                key={profile.id}
                className="space-y-3 rounded border p-3"
                data-workbench-anchor={`character.profile.${profile.id}`}
              >
                <div className="grid gap-2 @3xl:grid-cols-2">
                  <label className="block text-xs">
                    ID
                    <Input value={profile.id} readOnly />
                  </label>
                  <label className="block text-xs">
                    Label
                    <Input
                      value={profile.label}
                      onChange={(event) =>
                        replaceProfile(profile.id, { label: event.currentTarget.value })
                      }
                    />
                  </label>
                  <label className="block text-xs">
                    Profile type
                    <select
                      className="block w-full rounded border bg-background p-1"
                      value="model-3d"
                      onChange={() => changeProfileKind(profile, 'layered-2d')}
                    >
                      <option value="model-3d">Model 3D</option>
                      <option value="layered-2d">Layered 2D</option>
                    </select>
                  </label>
                  <label className="block text-xs">
                    Default pose
                    <select
                      className="block w-full rounded border bg-background p-1"
                      value={profile.defaultPoseId}
                      onChange={(event) =>
                        replaceProfile(profile.id, { defaultPoseId: event.currentTarget.value })
                      }
                    >
                      {profile.poses.map((pose) => (
                        <option key={pose.id} value={pose.id}>
                          {pose.label}
                        </option>
                      ))}
                    </select>
                  </label>
                </div>
                <Button
                  size="sm"
                  variant="outline"
                  disabled={data.profiles.length <= 1}
                  onClick={() => deleteProfile(profile.id)}
                >
                  Delete Profile
                </Button>
                <ModelCharacterProfileFields
                  project={activeProject}
                  profile={profile}
                  inspection={inspections[profile.asset.$ref.id]}
                  externalClips={vrmaClips}
                  renderableAssetIds={renderableAssetIds}
                  onChange={(patch) => replaceProfile(profile.id, patch)}
                />
              </div>
            ))}
            {layeredProfiles.map((profile, profileIndex) => (
              <div
                key={profile.id}
                className="space-y-3 rounded border p-3"
                data-workbench-anchor={`character.profile.${profile.id || profileIndex}`}
              >
                <label className="block text-xs">
                  Profile type
                  <select
                    className="block w-full rounded border bg-background p-1"
                    value="layered-2d"
                    onFocus={() => setModelCatalogRequested(true)}
                    onChange={() => changeProfileKind(profile, 'model-3d')}
                  >
                    <option value="layered-2d">Layered 2D</option>
                    <option value="model-3d" disabled={!modelAssetId}>
                      Model 3D
                    </option>
                  </select>
                </label>
                <div className="grid gap-2 @3xl:grid-cols-[1fr_1fr_1fr_auto]">
                  <div className="space-y-1">
                    <Label>ID</Label>
                    <Input value={profile.id} readOnly />
                  </div>
                  <div className="space-y-1">
                    <Label>Label</Label>
                    <Input
                      value={profile.label}
                      onChange={(event) =>
                        replaceProfile(profile.id, { label: event.currentTarget.value })
                      }
                    />
                  </div>
                  <div className="space-y-1">
                    <Label>Default pose</Label>
                    <Select
                      value={profile.defaultPoseId}
                      onValueChange={(value) =>
                        replaceProfile(profile.id, { defaultPoseId: String(value) })
                      }
                    >
                      {profile.poses.map((pose) => (
                        <SelectItem key={pose.id} value={pose.id}>
                          {pose.label} ({pose.id})
                        </SelectItem>
                      ))}
                    </Select>
                  </div>
                  <div className="flex items-end">
                    <Button
                      size="sm"
                      variant="outline"
                      disabled={data.profiles.length <= 1}
                      onClick={() => deleteProfile(profile.id)}
                    >
                      Delete Profile
                    </Button>
                  </div>
                </div>

                <div className="space-y-2">
                  <div className="flex items-center justify-between">
                    <h4 className="text-xs font-medium">Layers</h4>
                    <Button size="sm" variant="ghost" onClick={() => addLayer(profile.id)}>
                      Add Layer
                    </Button>
                  </div>
                  {profile.layers.map((layer) => (
                    <div
                      key={layer.id}
                      className="grid gap-2 rounded bg-muted/30 p-2 @3xl:grid-cols-[1fr_1fr_1fr_auto]"
                    >
                      <div className="space-y-1">
                        <Label>Layer ID</Label>
                        <Input value={layer.id} readOnly />
                      </div>
                      <div className="space-y-1">
                        <Label>Label</Label>
                        <Input
                          value={layer.label}
                          onChange={(event) =>
                            replaceProfile(profile.id, {
                              layers: profile.layers.map((candidate) =>
                                candidate.id === layer.id
                                  ? { ...candidate, label: event.currentTarget.value }
                                  : candidate,
                              ),
                            })
                          }
                        />
                      </div>
                      <div className="space-y-1">
                        <Label>Semantic role</Label>
                        <Input
                          value={layer.role ?? ''}
                          placeholder="body, face, outfit…"
                          onChange={(event) =>
                            replaceProfile(profile.id, {
                              layers: profile.layers.map((candidate) =>
                                candidate.id === layer.id
                                  ? {
                                      ...candidate,
                                      role: event.currentTarget.value.trim() || null,
                                    }
                                  : candidate,
                              ),
                            })
                          }
                        />
                      </div>
                      <div className="flex items-end">
                        <Button
                          size="sm"
                          variant="ghost"
                          disabled={profile.layers.length <= 1}
                          onClick={() => deleteLayer(profile.id, layer.id)}
                        >
                          Delete
                        </Button>
                      </div>
                    </div>
                  ))}
                </div>

                <div className="space-y-2">
                  <div className="flex items-center justify-between">
                    <h4 className="text-xs font-medium">Poses</h4>
                    <Button size="sm" variant="ghost" onClick={() => addPose(profile.id)}>
                      Add Pose
                    </Button>
                  </div>
                  {profile.poses.map((pose, poseIndex) => (
                    <div
                      key={pose.id}
                      className="space-y-2 rounded border p-2"
                      data-workbench-anchor={`character.profile.${profile.id}.pose.${pose.id || poseIndex}`}
                    >
                      <div className="grid gap-2 @3xl:grid-cols-[1fr_1fr_auto]">
                        <div className="space-y-1">
                          <Label>ID</Label>
                          <Input value={pose.id} readOnly />
                        </div>
                        <div className="space-y-1">
                          <Label>Label</Label>
                          <Input
                            value={pose.label}
                            onChange={(event) =>
                              replacePose(profile.id, pose.id, { label: event.currentTarget.value })
                            }
                          />
                        </div>
                        <div className="flex items-end">
                          <Button
                            size="sm"
                            variant="ghost"
                            onClick={() => deletePose(profile.id, pose.id)}
                            disabled={profile.poses.length <= 1}
                          >
                            Delete
                          </Button>
                        </div>
                      </div>
                      {pose.layers.map((layer) => (
                        <div
                          key={layer.layerId}
                          className="grid gap-2 rounded bg-muted/20 p-2 @3xl:grid-cols-2 @7xl:grid-cols-5"
                        >
                          <div className="space-y-1">
                            <Label>Layer</Label>
                            <Input value={layer.layerId} readOnly />
                          </div>
                          <div className="space-y-1">
                            <Label>Visual</Label>
                            <Select
                              items={[
                                { value: '__none__', label: 'No visual' },
                                ...visualOptions.map((option) => ({
                                  value: option.id,
                                  label: `${option.label} (${option.id})`,
                                })),
                              ]}
                              value={visualValue(layer.visual)}
                              onValueChange={(value) =>
                                replacePoseLayer(profile.id, pose.id, layer.layerId, {
                                  visual:
                                    value === '__none__' ? null : selectedVisual(String(value)),
                                })
                              }
                            >
                              <SelectTrigger
                                aria-label={`Character pose ${pose.id} layer ${layer.layerId} Visual`}
                              >
                                <SelectValue />
                              </SelectTrigger>
                              <SelectContent>
                                <SelectItem value="__none__">No visual</SelectItem>
                                {visualOptions.map((asset) => (
                                  <SelectItem key={asset.id} value={asset.id}>
                                    {asset.label} ({asset.id})
                                  </SelectItem>
                                ))}
                              </SelectContent>
                            </Select>
                          </div>
                          <div className="space-y-1 @3xl:col-span-2 @7xl:col-span-3">
                            <Label>Material</Label>
                            <MaterialApplicationEditor
                              project={activeProject}
                              value={layer.materialApplication}
                              expectedRole="engine-2d"
                              properties={characterMaterialProperties}
                              ariaLabel={`Character pose ${pose.id} layer ${layer.layerId} Material`}
                              overrideLabel="Layer override"
                              onChange={(materialApplication) =>
                                replacePoseLayer(profile.id, pose.id, layer.layerId, {
                                  materialApplication,
                                })
                              }
                            />
                          </div>
                          <div className="space-y-1">
                            <Label>Scale</Label>
                            <Input
                              value={String(layer.scale)}
                              onChange={(event) =>
                                replacePoseLayer(profile.id, pose.id, layer.layerId, {
                                  scale: Math.max(
                                    0.01,
                                    toNumber(event.currentTarget.value, layer.scale),
                                  ),
                                })
                              }
                            />
                          </div>
                          <label className="flex items-end gap-2 pb-2 text-xs">
                            <input
                              type="checkbox"
                              checked={layer.visible}
                              onChange={(event) =>
                                replacePoseLayer(profile.id, pose.id, layer.layerId, {
                                  visible: event.currentTarget.checked,
                                })
                              }
                            />
                            Visible
                          </label>
                        </div>
                      ))}
                    </div>
                  ))}
                </div>

                <div className="space-y-2">
                  <div className="flex items-center justify-between gap-2">
                    <div>
                      <h4 className="text-xs font-medium">Animation clips</h4>
                      <p className="text-xs text-muted-foreground">
                        Named finite frame sequences can override any subset of this profile's
                        layers. Unmentioned layers keep the underlying pose and expression.
                      </p>
                    </div>
                    <Button size="sm" variant="ghost" onClick={() => addAnimationClip(profile.id)}>
                      Add Clip
                    </Button>
                  </div>
                  {profile.animationClips.map((clip) => (
                    <div key={clip.id} className="space-y-2 rounded border p-2">
                      <div className="grid gap-2 @3xl:grid-cols-[1fr_1fr_1fr_auto]">
                        <div className="space-y-1">
                          <Label>ID</Label>
                          <Input value={clip.id} readOnly />
                        </div>
                        <div className="space-y-1">
                          <Label>Label</Label>
                          <Input
                            value={clip.label}
                            onChange={(event) =>
                              replaceAnimationClip(profile.id, clip.id, {
                                label: event.currentTarget.value,
                              })
                            }
                          />
                        </div>
                        <div className="space-y-1">
                          <Label>Clock</Label>
                          <Select
                            value={clip.clock}
                            onValueChange={(value) =>
                              replaceAnimationClip(profile.id, clip.id, {
                                clock:
                                  value as CharacterPresentationProfileData['animationClips'][number]['clock'],
                              })
                            }
                          >
                            {presentationClockValues.map((clock) => (
                              <SelectItem key={clock} value={clock}>
                                {clock}
                              </SelectItem>
                            ))}
                          </Select>
                        </div>
                        <div className="flex items-end">
                          <Button
                            size="sm"
                            variant="ghost"
                            onClick={() => deleteAnimationClip(profile.id, clip.id)}
                          >
                            Delete
                          </Button>
                        </div>
                      </div>
                      {clip.frames.map((frame, frameIndex) => (
                        <div key={frameIndex} className="space-y-2 rounded bg-muted/20 p-2">
                          <div className="flex items-end justify-between gap-2">
                            <div className="space-y-1">
                              <Label>Frame {frameIndex + 1} duration (ms)</Label>
                              <Input
                                value={String(frame.durationMs)}
                                onChange={(event) =>
                                  replaceAnimationFrame(profile.id, clip.id, frameIndex, {
                                    durationMs: Math.max(
                                      1,
                                      Math.round(
                                        toNumber(event.currentTarget.value, frame.durationMs),
                                      ),
                                    ),
                                  })
                                }
                              />
                            </div>
                            <div className="flex gap-2">
                              <Button
                                size="sm"
                                variant="ghost"
                                onClick={() =>
                                  replaceAnimationClip(profile.id, clip.id, {
                                    frames: [
                                      ...clip.frames.slice(0, frameIndex + 1),
                                      { durationMs: frame.durationMs, layers: [] },
                                      ...clip.frames.slice(frameIndex + 1),
                                    ],
                                  })
                                }
                              >
                                Add Frame
                              </Button>
                              <Button
                                size="sm"
                                variant="ghost"
                                disabled={clip.frames.length <= 1}
                                onClick={() =>
                                  replaceAnimationClip(profile.id, clip.id, {
                                    frames: clip.frames.filter((_, index) => index !== frameIndex),
                                  })
                                }
                              >
                                Delete Frame
                              </Button>
                            </div>
                          </div>
                          <div className="space-y-1">
                            {profile.layers.map((layerDefinition) => {
                              const override = frame.layers.find(
                                (layer) => layer.layerId === layerDefinition.id,
                              );
                              return (
                                <div
                                  key={layerDefinition.id}
                                  className="grid gap-2 rounded border/50 border p-2 @3xl:grid-cols-[auto_1fr_1fr_auto]"
                                >
                                  <label className="flex items-center gap-2 text-xs">
                                    <input
                                      type="checkbox"
                                      checked={Boolean(override)}
                                      onChange={(event) =>
                                        setAnimationFrameLayer(
                                          profile.id,
                                          clip.id,
                                          frameIndex,
                                          layerDefinition.id,
                                          event.currentTarget.checked,
                                        )
                                      }
                                    />
                                    {layerDefinition.label}
                                  </label>
                                  <div className="space-y-1">
                                    <Label>Visual override</Label>
                                    <Select
                                      disabled={!override}
                                      value={
                                        override?.visual === undefined
                                          ? '__inherit__'
                                          : visualValue(override.visual)
                                      }
                                      onValueChange={(value) =>
                                        replaceAnimationFrameLayer(
                                          profile.id,
                                          clip.id,
                                          frameIndex,
                                          layerDefinition.id,
                                          {
                                            visual:
                                              value === '__inherit__'
                                                ? undefined
                                                : value === '__none__'
                                                  ? null
                                                  : selectedVisual(String(value)),
                                          },
                                        )
                                      }
                                    >
                                      <SelectItem value="__inherit__">Inherit Visual</SelectItem>
                                      <SelectItem value="__none__">No Visual</SelectItem>
                                      {visualOptions.map((asset) => (
                                        <SelectItem key={asset.id} value={asset.id}>
                                          {asset.label} ({asset.id})
                                        </SelectItem>
                                      ))}
                                    </Select>
                                  </div>
                                  <div className="space-y-1 @3xl:col-span-2">
                                    <div className="flex items-center justify-between gap-2">
                                      <Label>Material override</Label>
                                      {override?.materialApplication !== undefined ? (
                                        <Button
                                          type="button"
                                          size="sm"
                                          variant="ghost"
                                          disabled={!override}
                                          onClick={() =>
                                            replaceAnimationFrameLayer(
                                              profile.id,
                                              clip.id,
                                              frameIndex,
                                              layerDefinition.id,
                                              { materialApplication: undefined },
                                            )
                                          }
                                        >
                                          Reset
                                        </Button>
                                      ) : null}
                                    </div>
                                    {override ? (
                                      <MaterialApplicationEditor
                                        project={activeProject}
                                        value={override.materialApplication ?? null}
                                        expectedRole="engine-2d"
                                        properties={characterMaterialProperties}
                                        ariaLabel={`Character animation ${clip.id} layer ${layerDefinition.id} Material`}
                                        overrideLabel="Animation override"
                                        onChange={(materialApplication) =>
                                          replaceAnimationFrameLayer(
                                            profile.id,
                                            clip.id,
                                            frameIndex,
                                            layerDefinition.id,
                                            { materialApplication },
                                          )
                                        }
                                      />
                                    ) : (
                                      <p className="text-xs text-muted-foreground">
                                        Enable this layer override to specialize its Material.
                                      </p>
                                    )}
                                  </div>
                                  <label className="flex items-end gap-2 pb-2 text-xs">
                                    <input
                                      type="checkbox"
                                      disabled={!override}
                                      checked={override?.visible ?? true}
                                      onChange={(event) =>
                                        replaceAnimationFrameLayer(
                                          profile.id,
                                          clip.id,
                                          frameIndex,
                                          layerDefinition.id,
                                          { visible: event.currentTarget.checked },
                                        )
                                      }
                                    />
                                    Visible
                                  </label>
                                </div>
                              );
                            })}
                          </div>
                        </div>
                      ))}
                    </div>
                  ))}
                </div>

                <div className="space-y-2 rounded bg-muted/20 p-2">
                  <div>
                    <h4 className="text-xs font-medium">Automatic animation behavior</h4>
                    <p className="text-xs text-muted-foreground">
                      Blink and speaking are disposable presentation phase. Semantic roles identify
                      the intended layer contract; the selected clip may animate multiple layers.
                    </p>
                  </div>
                  <div className="grid gap-2 @5xl:grid-cols-3">
                    <div className="space-y-1">
                      <Label>Blink clip</Label>
                      <Select
                        value={profile.automaticAnimations.blink?.clipId ?? '__none__'}
                        onValueChange={(value) => {
                          const role =
                            profile.automaticAnimations.blink?.role ??
                            profile.layers.find((layer) => layer.role)?.role ??
                            '';
                          replaceProfile(profile.id, {
                            automaticAnimations: {
                              ...profile.automaticAnimations,
                              blink:
                                value === '__none__'
                                  ? null
                                  : {
                                      ...(profile.automaticAnimations.blink ?? {
                                        intervalMs: 3000,
                                      }),
                                      clipId: String(value),
                                      role,
                                    },
                            },
                          });
                        }}
                      >
                        <SelectItem value="__none__">Disabled</SelectItem>
                        {profile.animationClips.map((clip) => (
                          <SelectItem key={clip.id} value={clip.id}>
                            {clip.label} ({clip.id})
                          </SelectItem>
                        ))}
                      </Select>
                    </div>
                    <div className="space-y-1">
                      <Label>Blink semantic role</Label>
                      <Input
                        disabled={!profile.automaticAnimations.blink}
                        value={profile.automaticAnimations.blink?.role ?? ''}
                        placeholder="face"
                        onChange={(event) => {
                          const blink = profile.automaticAnimations.blink;
                          if (!blink) return;
                          replaceProfile(profile.id, {
                            automaticAnimations: {
                              ...profile.automaticAnimations,
                              blink: { ...blink, role: event.currentTarget.value },
                            },
                          });
                        }}
                      />
                    </div>
                    {profile.automaticAnimations.blink && (
                      <BlinkTimingFields
                        blink={profile.automaticAnimations.blink}
                        onChange={(blink) =>
                          replaceProfile(profile.id, {
                            automaticAnimations: { ...profile.automaticAnimations, blink },
                          })
                        }
                      />
                    )}
                  </div>
                  <div className="grid gap-2 @3xl:grid-cols-2">
                    <div className="space-y-1">
                      <Label>Speaking clip</Label>
                      <Select
                        value={profile.automaticAnimations.speaking?.clipId ?? '__none__'}
                        onValueChange={(value) => {
                          const role =
                            profile.automaticAnimations.speaking?.role ??
                            profile.layers.find((layer) => layer.role)?.role ??
                            '';
                          replaceProfile(profile.id, {
                            automaticAnimations: {
                              ...profile.automaticAnimations,
                              speaking:
                                value === '__none__'
                                  ? null
                                  : {
                                      ...profile.automaticAnimations.speaking,
                                      clipId: String(value),
                                      role,
                                    },
                            },
                          });
                        }}
                      >
                        <SelectItem value="__none__">Disabled</SelectItem>
                        {profile.animationClips.map((clip) => (
                          <SelectItem key={clip.id} value={clip.id}>
                            {clip.label} ({clip.id})
                          </SelectItem>
                        ))}
                      </Select>
                    </div>
                    <div className="space-y-1">
                      <Label>Speaking semantic role</Label>
                      <Input
                        disabled={!profile.automaticAnimations.speaking}
                        value={profile.automaticAnimations.speaking?.role ?? ''}
                        placeholder="mouth"
                        onChange={(event) => {
                          const speaking = profile.automaticAnimations.speaking;
                          if (!speaking) return;
                          replaceProfile(profile.id, {
                            automaticAnimations: {
                              ...profile.automaticAnimations,
                              speaking: { ...speaking, role: event.currentTarget.value },
                            },
                          });
                        }}
                      />
                    </div>
                    <div className="space-y-1">
                      <Label>Speaking synchronization</Label>
                      <Select
                        disabled={!profile.automaticAnimations.speaking}
                        value={profile.automaticAnimations.speaking?.syncMode ?? 'auto'}
                        onValueChange={(value) => {
                          const speaking = profile.automaticAnimations.speaking;
                          if (!speaking || !value) return;
                          replaceProfile(profile.id, {
                            automaticAnimations: {
                              ...profile.automaticAnimations,
                              speaking: {
                                ...speaking,
                                syncMode: value as NonNullable<typeof speaking.syncMode>,
                              },
                            },
                          });
                        }}
                      >
                        <SelectItem value="auto">Auto (voice, then text)</SelectItem>
                        <SelectItem value="voice">Voice only</SelectItem>
                        <SelectItem value="text">Text only</SelectItem>
                        <SelectItem value="always">Semantic speaking flag</SelectItem>
                      </Select>
                    </div>
                    <div className="space-y-1">
                      <Label>Voice RMS threshold</Label>
                      <Input
                        type="number"
                        min="0.005"
                        max="0.5"
                        step="0.005"
                        disabled={
                          !profile.automaticAnimations.speaking ||
                          profile.automaticAnimations.speaking.syncMode === 'text' ||
                          profile.automaticAnimations.speaking.syncMode === 'always'
                        }
                        value={String(profile.automaticAnimations.speaking?.voiceThreshold ?? 0.04)}
                        onChange={(event) => {
                          const speaking = profile.automaticAnimations.speaking;
                          const value = event.currentTarget.valueAsNumber;
                          if (!speaking || !Number.isFinite(value) || value < 0.005 || value > 0.5)
                            return;
                          replaceProfile(profile.id, {
                            automaticAnimations: {
                              ...profile.automaticAnimations,
                              speaking: { ...speaking, voiceThreshold: value },
                            },
                          });
                        }}
                      />
                    </div>
                  </div>
                </div>
              </div>
            ))}
          </section>

          <section
            className="space-y-3 rounded border p-3"
            data-workbench-anchor="character.expressions"
          >
            <div className="flex items-center justify-between gap-2">
              <h3 className="text-sm font-medium">Expressions</h3>
              <Button size="sm" variant="outline" onClick={addExpression}>
                Add Expression
              </Button>
            </div>
            {data.expressions.map((expression, index) => (
              <div
                key={expression.id}
                className="grid gap-2 rounded border p-2 @3xl:grid-cols-2"
                data-workbench-anchor={`character.expression.${expression.id || index}`}
              >
                <div className="space-y-1">
                  <Label>ID</Label>
                  <Input
                    value={expression.id}
                    onChange={(event) =>
                      replaceExpression(expression.id, { id: event.currentTarget.value })
                    }
                  />
                </div>
                <div className="space-y-1">
                  <Label>Label</Label>
                  <Input
                    value={expression.label}
                    onChange={(event) =>
                      replaceExpression(expression.id, { label: event.currentTarget.value })
                    }
                  />
                </div>
                <div className="space-y-2 @3xl:col-span-2">
                  <div className="text-xs text-muted-foreground">
                    Profile overrides are optional. Missing overrides deliberately fall back to this
                    Character&apos;s default Expression for the selected profile.
                  </div>
                  {modelProfiles.map((profile) => (
                    <ModelExpressionFields
                      key={profile.id}
                      project={activeProject}
                      profile={profile}
                      inspection={inspections[profile.asset.$ref.id]}
                      externalClips={vrmaClips}
                      value={expression.profiles
                        .filter((mapping) => !('layers' in mapping))
                        .find((mapping) => mapping.profileId === profile.id)}
                      onChange={(mapping) =>
                        replaceExpression(expression.id, {
                          profiles: [
                            ...expression.profiles.filter((item) => item.profileId !== profile.id),
                            ...(Object.entries(mapping).some(
                              ([key, value]) => key !== 'profileId' && value !== undefined,
                            )
                              ? [mapping]
                              : []),
                          ],
                        })
                      }
                    />
                  ))}
                  {layeredProfiles.map((profile) => (
                    <div key={profile.id} className="space-y-2 rounded bg-muted/20 p-2">
                      <div className="text-xs font-medium">{profile.label}</div>
                      {profile.layers.map((layer) => {
                        const override = expression.profiles
                          .filter((candidate) => 'layers' in candidate)
                          .find((candidate) => candidate.profileId === profile.id)
                          ?.layers.find((candidate) => candidate.layerId === layer.id);
                        return (
                          <div
                            key={layer.id}
                            className="grid gap-2 @3xl:grid-cols-[1fr_1fr_1fr_1fr]"
                          >
                            <div className="self-end pb-2 text-xs">{layer.label}</div>
                            <div className="space-y-1">
                              <Label>Visual</Label>
                              <Select
                                value={
                                  override?.visual === undefined
                                    ? '__inherit__'
                                    : visualValue(override.visual)
                                }
                                onValueChange={(value) =>
                                  replaceSemanticOverride(
                                    'expression',
                                    expression.id,
                                    profile.id,
                                    layer.id,
                                    {
                                      visual:
                                        value === '__inherit__'
                                          ? undefined
                                          : value === '__none__'
                                            ? null
                                            : selectedVisual(String(value)),
                                    },
                                  )
                                }
                              >
                                <SelectItem value="__inherit__">Inherit</SelectItem>
                                <SelectItem value="__none__">Hide visual</SelectItem>
                                {visualOptions.map((asset) => (
                                  <SelectItem key={asset.id} value={asset.id}>
                                    {asset.label} ({asset.id})
                                  </SelectItem>
                                ))}
                              </Select>
                            </div>
                            <div className="space-y-1 @3xl:col-span-2">
                              <div className="flex items-center justify-between gap-2">
                                <Label>Material</Label>
                                {override?.materialApplication !== undefined ? (
                                  <Button
                                    type="button"
                                    size="sm"
                                    variant="ghost"
                                    onClick={() =>
                                      replaceSemanticOverride(
                                        'expression',
                                        expression.id,
                                        profile.id,
                                        layer.id,
                                        { materialApplication: undefined },
                                      )
                                    }
                                  >
                                    Reset
                                  </Button>
                                ) : null}
                              </div>
                              <MaterialApplicationEditor
                                project={activeProject}
                                value={override?.materialApplication ?? null}
                                expectedRole="engine-2d"
                                properties={characterMaterialProperties}
                                ariaLabel={`Character expression ${expression.id} layer ${layer.id} Material`}
                                overrideLabel="Expression override"
                                onChange={(materialApplication) =>
                                  replaceSemanticOverride(
                                    'expression',
                                    expression.id,
                                    profile.id,
                                    layer.id,
                                    { materialApplication },
                                  )
                                }
                              />
                            </div>
                            <div className="space-y-1">
                              <Label>Visibility</Label>
                              <Select
                                value={
                                  override?.visible === undefined
                                    ? '__inherit__'
                                    : override.visible
                                      ? 'visible'
                                      : 'hidden'
                                }
                                onValueChange={(value) =>
                                  replaceSemanticOverride(
                                    'expression',
                                    expression.id,
                                    profile.id,
                                    layer.id,
                                    {
                                      visible:
                                        value === '__inherit__' ? undefined : value === 'visible',
                                    },
                                  )
                                }
                              >
                                <SelectItem value="__inherit__">Inherit</SelectItem>
                                <SelectItem value="visible">Visible</SelectItem>
                                <SelectItem value="hidden">Hidden</SelectItem>
                              </Select>
                            </div>
                          </div>
                        );
                      })}
                    </div>
                  ))}
                </div>
                <div className="flex items-end @3xl:col-span-2">
                  <Button
                    size="sm"
                    variant="outline"
                    onClick={() => deleteExpression(expression.id)}
                    disabled={data.expressions.length <= 1}
                  >
                    Delete
                  </Button>
                </div>
              </div>
            ))}
          </section>

          <section
            className="space-y-3 rounded border p-3"
            data-workbench-anchor="character.appearances"
          >
            <div className="flex items-center justify-between gap-2">
              <div>
                <h3 className="text-sm font-medium">Appearances</h3>
                <p className="text-xs text-muted-foreground">
                  Optional independent visual axis for outfits, damage states, and similar variants.
                </p>
              </div>
              <Button size="sm" variant="outline" onClick={addAppearance}>
                Add Appearance
              </Button>
            </div>
            {data.appearances.map((appearance, index) => (
              <div
                key={appearance.id}
                className="grid gap-2 rounded border p-2 @3xl:grid-cols-2"
                data-workbench-anchor={`character.appearance.${appearance.id || index}`}
              >
                <div className="space-y-1">
                  <Label>ID</Label>
                  <Input value={appearance.id} readOnly />
                </div>
                <div className="space-y-1">
                  <Label>Label</Label>
                  <Input
                    value={appearance.label}
                    onChange={(event) =>
                      replaceAppearance(appearance.id, { label: event.currentTarget.value })
                    }
                  />
                </div>
                <div className="space-y-2 @3xl:col-span-2">
                  {modelProfiles.map((profile) => (
                    <ModelAppearanceFields
                      key={profile.id}
                      project={activeProject}
                      profile={profile}
                      inspection={inspections[profile.asset.$ref.id]}
                      value={appearance.profiles
                        .filter((mapping) => !('layers' in mapping))
                        .find((mapping) => mapping.profileId === profile.id)}
                      onChange={(mapping) =>
                        replaceAppearance(appearance.id, {
                          profiles: [
                            ...appearance.profiles.filter((item) => item.profileId !== profile.id),
                            ...(Object.entries(mapping).some(
                              ([key, value]) => key !== 'profileId' && value !== undefined,
                            )
                              ? [mapping]
                              : []),
                          ],
                        })
                      }
                    />
                  ))}
                  {layeredProfiles.map((profile) => (
                    <div key={profile.id} className="space-y-2 rounded bg-muted/20 p-2">
                      <div className="text-xs font-medium">{profile.label}</div>
                      {profile.layers.map((layer) => {
                        const override = appearance.profiles
                          .filter((candidate) => 'layers' in candidate)
                          .find((candidate) => candidate.profileId === profile.id)
                          ?.layers.find((candidate) => candidate.layerId === layer.id);
                        return (
                          <div
                            key={layer.id}
                            className="grid gap-2 @3xl:grid-cols-[1fr_1fr_1fr_1fr]"
                          >
                            <div className="self-end pb-2 text-xs">{layer.label}</div>
                            <Select
                              value={
                                override?.visual === undefined
                                  ? '__inherit__'
                                  : visualValue(override.visual)
                              }
                              onValueChange={(value) =>
                                replaceSemanticOverride(
                                  'appearance',
                                  appearance.id,
                                  profile.id,
                                  layer.id,
                                  {
                                    visual:
                                      value === '__inherit__'
                                        ? undefined
                                        : value === '__none__'
                                          ? null
                                          : selectedVisual(String(value)),
                                  },
                                )
                              }
                            >
                              <SelectItem value="__inherit__">Inherit visual</SelectItem>
                              <SelectItem value="__none__">No visual</SelectItem>
                              {visualOptions.map((asset) => (
                                <SelectItem key={asset.id} value={asset.id}>
                                  {asset.label} ({asset.id})
                                </SelectItem>
                              ))}
                            </Select>
                            <div className="space-y-1 @3xl:col-span-2">
                              <div className="flex items-center justify-between gap-2">
                                <Label>Material</Label>
                                {override?.materialApplication !== undefined ? (
                                  <Button
                                    type="button"
                                    size="sm"
                                    variant="ghost"
                                    onClick={() =>
                                      replaceSemanticOverride(
                                        'appearance',
                                        appearance.id,
                                        profile.id,
                                        layer.id,
                                        { materialApplication: undefined },
                                      )
                                    }
                                  >
                                    Reset
                                  </Button>
                                ) : null}
                              </div>
                              <MaterialApplicationEditor
                                project={activeProject}
                                value={override?.materialApplication ?? null}
                                expectedRole="engine-2d"
                                properties={characterMaterialProperties}
                                ariaLabel={`Character appearance ${appearance.id} layer ${layer.id} Material`}
                                overrideLabel="Appearance override"
                                onChange={(materialApplication) =>
                                  replaceSemanticOverride(
                                    'appearance',
                                    appearance.id,
                                    profile.id,
                                    layer.id,
                                    { materialApplication },
                                  )
                                }
                              />
                            </div>
                            <Select
                              value={
                                override?.visible === undefined
                                  ? '__inherit__'
                                  : override.visible
                                    ? 'visible'
                                    : 'hidden'
                              }
                              onValueChange={(value) =>
                                replaceSemanticOverride(
                                  'appearance',
                                  appearance.id,
                                  profile.id,
                                  layer.id,
                                  {
                                    visible:
                                      value === '__inherit__' ? undefined : value === 'visible',
                                  },
                                )
                              }
                            >
                              <SelectItem value="__inherit__">Inherit visibility</SelectItem>
                              <SelectItem value="visible">Visible</SelectItem>
                              <SelectItem value="hidden">Hidden</SelectItem>
                            </Select>
                          </div>
                        );
                      })}
                    </div>
                  ))}
                </div>
                <div className="@3xl:col-span-2">
                  <Button
                    size="sm"
                    variant="outline"
                    onClick={() => deleteAppearance(appearance.id)}
                  >
                    Delete
                  </Button>
                </div>
              </div>
            ))}
          </section>

          <section
            className="space-y-3 rounded border p-3"
            data-workbench-anchor="character.gestures"
          >
            <div className="flex items-center justify-between gap-2">
              <div>
                <h3 className="text-sm font-medium">Gestures</h3>
                <p className="text-xs text-muted-foreground">
                  Semantic finite actions map to one animation clip per profile, then return to the
                  underlying pose and expression. Cues are restricted to presentation events and
                  semantic sound effects.
                </p>
              </div>
              <Button size="sm" variant="outline" onClick={addGesture}>
                Add Gesture
              </Button>
            </div>
            {data.gestures.map((gesture, gestureIndex) => (
              <div
                key={gesture.id}
                className="space-y-3 rounded border p-3"
                data-workbench-anchor={`character.gesture.${gesture.id || gestureIndex}`}
              >
                <div className="grid gap-2 @3xl:grid-cols-[1fr_1fr_auto]">
                  <div className="space-y-1">
                    <Label>ID</Label>
                    <Input value={gesture.id} readOnly />
                  </div>
                  <div className="space-y-1">
                    <Label>Label</Label>
                    <Input
                      value={gesture.label}
                      onChange={(event) =>
                        replaceGesture(gesture.id, { label: event.currentTarget.value })
                      }
                    />
                  </div>
                  <div className="flex items-end">
                    <Button size="sm" variant="outline" onClick={() => deleteGesture(gesture.id)}>
                      Delete Gesture
                    </Button>
                  </div>
                </div>
                {data.profiles.map((profile) => {
                  const mapping = gesture.profiles.find(
                    (candidate) => candidate.profileId === profile.id,
                  );
                  return (
                    <div key={profile.id} className="space-y-2 rounded bg-muted/20 p-2">
                      <div className="grid gap-2 @3xl:grid-cols-2">
                        <div className="space-y-1">
                          <Label>Profile</Label>
                          <Input value={`${profile.label} (${profile.id})`} readOnly />
                        </div>
                        <div className="space-y-1">
                          <Label>Animation clip</Label>
                          {profile.kind === 'model-3d' ? (
                            <ModelGestureFields
                              project={activeProject}
                              profile={profile}
                              inspection={inspections[profile.asset.$ref.id]}
                              externalClips={vrmaClips}
                              value={mapping && 'clip' in mapping ? mapping : undefined}
                              onChange={(next) =>
                                replaceGesture(gesture.id, {
                                  profiles: [
                                    ...gesture.profiles.filter(
                                      (item) => item.profileId !== profile.id,
                                    ),
                                    ...(next ? [next] : []),
                                  ],
                                })
                              }
                            />
                          ) : (
                            <Select
                              value={mapping && 'clipId' in mapping ? mapping.clipId : '__none__'}
                              onValueChange={(value) =>
                                setGestureProfile(
                                  gesture.id,
                                  profile.id,
                                  value === '__none__' ? null : String(value),
                                )
                              }
                            >
                              <SelectItem value="__none__">
                                Not available for this profile
                              </SelectItem>
                              {profile.animationClips.map((clip) => (
                                <SelectItem key={clip.id} value={clip.id}>
                                  {clip.label} ({clip.id})
                                </SelectItem>
                              ))}
                            </Select>
                          )}
                        </div>
                      </div>
                      {mapping ? (
                        <div className="space-y-2">
                          <div className="flex items-center justify-between gap-2">
                            <h4 className="text-xs font-medium">Synchronized cue events</h4>
                            <div className="flex gap-2">
                              <Button
                                size="sm"
                                variant="ghost"
                                onClick={() =>
                                  addGestureCue(gesture.id, profile.id, 'presentation')
                                }
                              >
                                Add Presentation Cue
                              </Button>
                              <Button
                                size="sm"
                                variant="ghost"
                                disabled={audioAssets.length === 0}
                                onClick={() => addGestureCue(gesture.id, profile.id, 'audio')}
                              >
                                Add Audio Cue
                              </Button>
                            </div>
                          </div>
                          {mapping.cues.map((cue) => (
                            <div
                              key={cue.id}
                              className="grid gap-2 rounded border p-2 @3xl:grid-cols-[1fr_1fr_2fr_auto]"
                            >
                              <div className="space-y-1">
                                <Label>Cue</Label>
                                <Input value={`${cue.kind} (${cue.id})`} readOnly />
                              </div>
                              <div className="space-y-1">
                                <Label>At (ms)</Label>
                                <Input
                                  value={String(cue.atMs)}
                                  onChange={(event) =>
                                    replaceGestureCue(gesture.id, profile.id, cue.id, {
                                      atMs: Math.max(
                                        0,
                                        Math.round(toNumber(event.currentTarget.value, cue.atMs)),
                                      ),
                                    })
                                  }
                                />
                              </div>
                              {cue.kind === 'presentation' ? (
                                <div className="space-y-1">
                                  <Label>Presentation event</Label>
                                  <Input
                                    value={cue.event}
                                    onChange={(event) =>
                                      replaceGestureCue(gesture.id, profile.id, cue.id, {
                                        event: event.currentTarget.value,
                                      })
                                    }
                                  />
                                </div>
                              ) : (
                                <div className="grid gap-2 @xl:grid-cols-3">
                                  <div className="space-y-1">
                                    <Label>Audio asset</Label>
                                    <Select
                                      items={audioAssets.map((asset) => ({
                                        value: asset.id,
                                        label: `${asset.label} (${asset.id})`,
                                      }))}
                                      value={refValue(cue.asset)}
                                      onValueChange={(value) =>
                                        replaceGestureCue(gesture.id, profile.id, cue.id, {
                                          asset: characterAssetRef(String(value)),
                                        })
                                      }
                                    >
                                      <SelectTrigger
                                        aria-label={`Character Gesture ${gesture.id} cue ${cue.id} audio Asset`}
                                      >
                                        <SelectValue />
                                      </SelectTrigger>
                                      <SelectContent>
                                        {audioAssets.map((asset) => (
                                          <SelectItem key={asset.id} value={asset.id}>
                                            {asset.label} ({asset.id})
                                          </SelectItem>
                                        ))}
                                      </SelectContent>
                                    </Select>
                                  </div>
                                  <div className="space-y-1">
                                    <Label>Gain</Label>
                                    <Input
                                      value={String(cue.gain)}
                                      onChange={(event) =>
                                        replaceGestureCue(gesture.id, profile.id, cue.id, {
                                          gain: Math.min(
                                            1,
                                            Math.max(
                                              0,
                                              toNumber(event.currentTarget.value, cue.gain),
                                            ),
                                          ),
                                        })
                                      }
                                    />
                                  </div>
                                  <div className="space-y-1">
                                    <Label>Pan</Label>
                                    <Input
                                      value={String(cue.pan)}
                                      onChange={(event) =>
                                        replaceGestureCue(gesture.id, profile.id, cue.id, {
                                          pan: Math.min(
                                            1,
                                            Math.max(
                                              -1,
                                              toNumber(event.currentTarget.value, cue.pan),
                                            ),
                                          ),
                                        })
                                      }
                                    />
                                  </div>
                                </div>
                              )}
                              <div className="flex items-end">
                                <Button
                                  size="sm"
                                  variant="ghost"
                                  onClick={() => deleteGestureCue(gesture.id, profile.id, cue.id)}
                                >
                                  Delete
                                </Button>
                              </div>
                            </div>
                          ))}
                        </div>
                      ) : null}
                    </div>
                  );
                })}
              </div>
            ))}
          </section>

          <section className="space-y-3 rounded border p-3" data-workbench-anchor="character.idles">
            <div className="flex items-center justify-between gap-2">
              <div>
                <h3 className="text-sm font-medium">Idle loops</h3>
                <p className="text-xs text-muted-foreground">
                  Backend-local looping motion reconstructed from the selected definition.
                </p>
              </div>
              <Button size="sm" variant="outline" onClick={addIdle}>
                Add Idle
              </Button>
            </div>
            {data.idles.map((idle, index) => (
              <div
                key={idle.id}
                className="grid gap-2 rounded border p-2 @3xl:grid-cols-2 @7xl:grid-cols-6"
                data-workbench-anchor={`character.idle.${idle.id || index}`}
              >
                <div className="space-y-1">
                  <Label>ID</Label>
                  <Input
                    value={idle.id}
                    onChange={(event) => replaceIdle(idle.id, { id: event.currentTarget.value })}
                  />
                </div>
                <div className="space-y-1">
                  <Label>Label</Label>
                  <Input
                    value={idle.label}
                    onChange={(event) => replaceIdle(idle.id, { label: event.currentTarget.value })}
                  />
                </div>
                <div className="space-y-1">
                  <Label>Kind</Label>
                  <Select
                    value={idle.kind}
                    onValueChange={(value) =>
                      replaceIdle(idle.id, { kind: value as CharacterIdleData['kind'] })
                    }
                  >
                    {characterIdleKindValues.map((kind) => (
                      <SelectItem key={kind} value={kind}>
                        {kind}
                      </SelectItem>
                    ))}
                  </Select>
                </div>
                <div className="space-y-1">
                  <Label>Amplitude</Label>
                  <Input
                    value={String(idle.amplitude)}
                    onChange={(event) =>
                      replaceIdle(idle.id, {
                        amplitude: Math.max(0, toNumber(event.currentTarget.value, idle.amplitude)),
                      })
                    }
                  />
                </div>
                <div className="space-y-1">
                  <Label>Period (ms)</Label>
                  <Input
                    value={String(idle.periodMs)}
                    onChange={(event) =>
                      replaceIdle(idle.id, {
                        periodMs: Math.max(
                          1,
                          Math.round(toNumber(event.currentTarget.value, idle.periodMs)),
                        ),
                      })
                    }
                  />
                </div>
                <div className="space-y-1">
                  <Label>Clock</Label>
                  <Select
                    value={idle.clock}
                    onValueChange={(value) =>
                      replaceIdle(idle.id, { clock: value as CharacterIdleData['clock'] })
                    }
                  >
                    {presentationClockValues.map((clock) => (
                      <SelectItem key={clock} value={clock}>
                        {clock}
                      </SelectItem>
                    ))}
                  </Select>
                </div>
                <div className="flex items-end @7xl:col-span-6">
                  <Button size="sm" variant="outline" onClick={() => deleteIdle(idle.id)}>
                    Delete
                  </Button>
                </div>
                {modelProfiles.map((profile) => (
                  <div key={profile.id} className="@3xl:col-span-2 @7xl:col-span-6">
                    <ModelIdleFields
                      project={activeProject}
                      profile={profile}
                      inspection={inspections[profile.asset.$ref.id]}
                      externalClips={vrmaClips}
                      value={idle.profiles?.find((mapping) => mapping.profileId === profile.id)}
                      onChange={(mapping) =>
                        replaceIdle(idle.id, {
                          profiles: [
                            ...(idle.profiles ?? []).filter(
                              (item) => item.profileId !== profile.id,
                            ),
                            ...(mapping ? [mapping] : []),
                          ],
                        })
                      }
                    />
                  </div>
                ))}
              </div>
            ))}
          </section>
        </div>

        <aside className="rounded border bg-muted/20 p-4" data-workbench-anchor="character.preview">
          {acknowledgedData.profiles.some((profile) => profile.kind === 'model-3d') && (
            <label className="mb-2 block text-xs">
              Preview profile
              <select
                className="block w-full rounded border bg-background p-1"
                value={selection.profileId ?? ''}
                onChange={(event) =>
                  setPreviewSelection({
                    characterId: activeCharacterId,
                    profileId: event.currentTarget.value || undefined,
                  })
                }
              >
                <option value="">Character default</option>
                {acknowledgedData.profiles
                  .filter((profile) => profile.kind === 'model-3d')
                  .map((profile) => (
                    <option key={profile.id} value={profile.id}>
                      {profile.label}
                    </option>
                  ))}
              </select>
            </label>
          )}
          <div className="h-72 overflow-hidden rounded border bg-background">
            {previewProfile?.kind === 'model-3d' && previewPose && previewExpression ? (
              <DerivedPreviewPane
                ownerTabId={tab.id}
                previewMode="character"
                shortcutFrameMode="passive-preview"
                root={{ kind: 'character-preview', recordId: activeCharacterId }}
                inputs={{
                  characterId: activeCharacterId,
                  profileId: previewProfile.id,
                  poseId: previewPose.id,
                  expressionId: previewExpression.id,
                  weight: selection.weight,
                  appearanceId: previewAppearance?.id,
                  idleId: previewIdle?.id,
                  gestureId: previewGesture?.id,
                  speechPreviewLevel: selection.speechPreviewLevel,
                  sampleTimeMs: null,
                }}
              />
            ) : (
              <DerivedPreviewPane
                ownerTabId={tab.id}
                previewMode="character"
                shortcutFrameMode="passive-preview"
                previewDocument={previewDocument}
              />
            )}
          </div>
          {previewProfile?.kind === 'model-3d' && (
            <div className="mt-2 space-y-2">
              {(
                [
                  ['Preview pose', 'poseId', previewPose?.id, previewProfile.poses],
                  [
                    'Preview expression',
                    'expressionId',
                    previewExpression?.id,
                    acknowledgedData.expressions,
                  ],
                  [
                    'Preview appearance',
                    'appearanceId',
                    previewAppearance?.id,
                    acknowledgedData.appearances,
                  ],
                  ['Preview idle', 'idleId', previewIdle?.id, acknowledgedData.idles],
                  [
                    'Preview gesture',
                    'gestureId',
                    previewGesture?.id,
                    acknowledgedData.gestures.filter((gesture) =>
                      gesture.profiles.some(
                        (mapping) => mapping.profileId === previewProfile.id && 'clip' in mapping,
                      ),
                    ),
                  ],
                ] as const
              ).map(([label, field, value, options]) => (
                <label key={field} className="block text-xs">
                  {label}
                  <select
                    className="block w-full rounded border bg-background p-1"
                    value={value ?? ''}
                    onChange={(event) =>
                      setPreview({ [field]: event.currentTarget.value || undefined })
                    }
                  >
                    <option value="">{field === 'gestureId' ? '—' : 'Character default'}</option>
                    {options.map((item) => (
                      <option key={item.id} value={item.id}>
                        {item.label}
                      </option>
                    ))}
                  </select>
                </label>
              ))}
              <ExpressionWeightField
                value={selection.weight}
                onChange={(weight) => setPreview({ weight })}
              />
              <label className="block text-xs">
                Speech preview level
                <input
                  className="block w-full"
                  type="range"
                  min={0}
                  max={1}
                  step={0.01}
                  value={selection.speechPreviewLevel ?? 0}
                  onChange={(event) =>
                    setPreview({ speechPreviewLevel: event.currentTarget.valueAsNumber })
                  }
                />
              </label>
              <Button size="sm" variant="outline" onClick={() => setPreviewSelection({})}>
                Reset preview
              </Button>
            </div>
          )}
          <div className="mt-3 space-y-2 text-xs text-muted-foreground">
            <div>
              <span className="font-medium text-foreground">Profile:</span>{' '}
              {previewProfile?.label ?? 'None'}
            </div>
            <div>
              <span className="font-medium text-foreground">Pose:</span>{' '}
              {previewPose?.label ?? 'None'}
            </div>
            <div>
              <span className="font-medium text-foreground">Expression:</span>{' '}
              {previewExpression?.label ?? 'None'}
            </div>
            <div>
              <span className="font-medium text-foreground">Appearance:</span>{' '}
              {previewProfile?.kind === 'model-3d'
                ? (previewAppearance?.label ?? 'None')
                : (data.defaults.appearanceId ?? 'None')}
            </div>
            {previewProfile?.kind !== 'model-3d' &&
              previewLayers.map((layer) => (
                <div key={layer.id}>
                  <span className="font-medium text-foreground">{layer.id}:</span>{' '}
                  {layer.visible
                    ? layer.visual
                      ? visualValue(layer.visual)
                      : 'No visual'
                    : 'Hidden'}
                </div>
              ))}
          </div>
          <div className="mt-3 overflow-hidden font-mono text-[10px] text-muted-foreground">
            revision {revision.slice(0, 80)}
          </div>
        </aside>
      </div>
    </div>
  );
}
