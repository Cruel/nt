import { registerWorkbenchTargetHandler } from '@/workbench/workbench-navigation';
import { initialStageImpulse, StageImpulseFields } from './StageImpulseFields';
import { SceneInputEasingFields } from './SceneInputEasingFields';
import { StageMotionFields } from './StageMotionFields';
import { StageCameraFields } from './StageCameraFields';
import { CameraLensFields } from './StageLensFields';
import { initialStageChange } from './stage-change-initial';
import { stageCameraPreview } from './stage-camera-preview';
import { stageLensPreview } from './stage-lens-preview';
import { StageTransformFields } from './StageTransformFields';
import { stageTransformPreview } from './stage-transform-preview';
import { particleEmitterTargets, StageParticleFields } from './StageParticleFields';
import {
  StagePlaybackFields,
  VideoPlaybackFields,
  cinematicPlaybackTargets,
  playbackTargets,
} from './StagePlaybackFields';
import { audioSourceTargets, StageAudioFields } from './StageAudioFields';
import { AudioLoopRangeFields } from '../AudioLoopRangeFields';
import {
  SemanticIdInput,
  SemanticNumberInput,
  useSceneEditorFields,
} from '../scene-dialogue-fields';
import { AudioSpatialBindingFields } from '../AudioSpatialBindingFields';
import { SeenTrackingFields } from '../SeenTrackingFields';
import { AudioFilterFields } from '../AudioFilterFields';
import { ModelPlaybackFields, replaceModelPlayback } from '../ModelPlaybackFields';
import {
  SceneActivityFields,
  SceneStageMountFields,
  configureActivityStep,
} from './SceneStageFields';
import { activityStages } from '../stages/stage-activity-contract';
import { RecursiveConditionEditor } from '@/components/conditions/ConditionEditor';
import {
  GameplayCommandListEditor,
  type GameplayCommandKind,
} from '@/components/gameplay-commands/GameplayCommandEditor';
import { ExpressionWeightField, withExpressionWeight } from '@/components/ExpressionWeightField';
import { MaterialApplicationEditor } from '@/components/materials/MaterialApplicationEditor';
import { Badge } from '@/components/ui/badge';
import { Button } from '@/components/ui/button';
import {
  DropdownMenu,
  DropdownMenuContent,
  DropdownMenuItem,
  DropdownMenuTrigger,
} from '@/components/ui/dropdown-menu';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { Switch } from '@/components/ui/switch';
import { useTranslation } from 'react-i18next';
import { useOptionalMaterialPreviewProjectResources } from '@/material-preview/material-preview-provider';
import { DerivedPreviewPane } from '@/preview/DerivedPreviewPane';
import { useProjectStore } from '@/project/project-store';
import { projectEdits } from '@/commands/project-editing';
import { nativeFieldJsonPatches } from '@/commands/native-field-json-patches';
import { buildJsonPointer } from '@/project/json-pointer';
import { jsonValuesEqual, toJsonValue } from '@/project/json-value';
import { recordSaveUnitId } from '@/project/save-unit-registry';
import type { WorkbenchEditorProps } from '@/workbench/editor-registry';
import { useEffect, useState } from 'react';
import { emptyMaterialApplication } from '../../../shared/project-schema/authoring-material-applications';
import { parseAssetData } from '../../../shared/project-schema/authoring-assets';
import { resolveMaterialData } from '../../../shared/project-schema/authoring-materials';
import { isAuthoringProjectView } from '../../../shared/project-schema/authoring-project-view';
import { isValidEntityId } from '../../../shared/project-schema/authoring-common';
import {
  defaultSceneData,
  defaultSceneStep,
  parseSceneData,
  sceneAssetRef,
  sceneCharacterRef,
  sceneDialogueRef,
  sceneLayoutRef,
  sceneMaterialRef,
  sceneRoomRef,
  sceneSceneRef,
  sceneStepTypeValues,
  sceneVariableRef,
  type SceneConditionData,
  type SceneInputBinding,
  type SceneInputDefinition,
  type SceneStepData,
  type SceneStepType,
  type SceneTerminal,
  type SceneTransitionGroupChildData,
} from '../../../shared/project-schema/authoring-scenes';
import {
  isMaterialLutType,
  plainShaderUniformValueSchema,
  type ShaderUniformData,
  type PlainShaderUniformValue,
} from '../../../shared/project-schema/authoring-shaders';
import {
  buildScenePreviewDocumentData,
  scenePreviewRevision,
} from '../../../shared/project-schema/scene-project';
import type { MaterialDerivedInterface } from '../../../shared/project-schema/shader-material-project';

function title(value: string) {
  return value
    .split('-')
    .map((part) => `${part[0]?.toUpperCase() ?? ''}${part.slice(1)}`)
    .join(' ');
}

const sceneGameplayCommandKinds: readonly GameplayCommandKind[] = [
  'unlock-profile-entry',
  'set-profile-property',
  'clear-profile-property',
  'set-global-property',
  'unset-global-property',
  'set-property',
  'unset-property',
  'add-trait',
  'remove-trait',
  'set-enabled',
  'set-visible',
  'move-instance',
  'create-room',
  'create-character',
  'create-interactable',
  'destroy-instance',
  'split-quantity',
  'merge-quantity',
  'transfer-quantity',
  'add-quantity',
  'consume-quantity',
  'if',
];

const sceneChoiceGameplayCommandKinds: readonly GameplayCommandKind[] = [
  'unlock-profile-entry',
  'set-profile-property',
  'clear-profile-property',
  'set-global-property',
  'unset-global-property',
  'set-property',
  'unset-property',
  'add-trait',
  'remove-trait',
  'set-enabled',
  'set-visible',
  'move-instance',
  'destroy-instance',
  'merge-quantity',
  'add-quantity',
  'consume-quantity',
  'if',
  'run-lua',
];

function JsonOperationsEditor({
  value,
  onCommit,
}: {
  value: unknown;
  onCommit: (value: unknown) => void;
}) {
  const serialized = JSON.stringify(value, null, 2);
  const [draft, setDraft] = useState(serialized);
  const [error, setError] = useState<string | null>(null);
  useEffect(() => {
    setDraft(serialized);
    setError(null);
  }, [serialized]);
  return (
    <div className="space-y-1.5">
      <textarea
        className="min-h-48 w-full rounded-md border bg-background px-3 py-2 font-mono text-xs"
        value={draft}
        onChange={(event) => setDraft(event.target.value)}
        onBlur={() => {
          try {
            onCommit(JSON.parse(draft));
            setError(null);
          } catch (caught) {
            setError(caught instanceof Error ? caught.message : 'Invalid JSON.');
          }
        }}
        spellCheck={false}
      />
      {error ? <p className="text-xs text-destructive">{error}</p> : null}
    </div>
  );
}

function isPresentationOwnedStep(step: SceneStepData): step is Extract<
  SceneStepData,
  {
    type:
      | 'set-background'
      | 'actor-cue'
      | 'audio-cue'
      | 'audio-filter'
      | 'set-layout'
      | 'material-parameter'
      | 'postprocess-effect'
      | 'stage-playback'
      | 'stage-motion'
      | 'set-composition-inputs'
      | 'set-stage-transform'
      | 'set-camera-lens'
      | 'set-stage-camera'
      | 'set-stage-light'
      | 'set-stage-parameters'
      | 'set-stage-audio-playing'
      | 'set-stage-audio-loop-range'
      | 'trigger-stage-audio'
      | 'set-particle-emitting'
      | 'trigger-particle-burst'
      | 'model-playback'
      | 'play-video'
      | 'transition-group';
  }
> {
  return (
    step.type === 'set-background' ||
    step.type === 'actor-cue' ||
    step.type === 'audio-cue' ||
    step.type === 'audio-filter' ||
    step.type === 'set-layout' ||
    step.type === 'material-parameter' ||
    step.type === 'postprocess-effect' ||
    step.type === 'stage-playback' ||
    step.type === 'stage-motion' ||
    step.type === 'set-composition-inputs' ||
    step.type === 'set-stage-transform' ||
    step.type === 'set-camera-lens' ||
    step.type === 'set-stage-camera' ||
    step.type === 'set-stage-light' ||
    step.type === 'set-stage-parameters' ||
    step.type === 'set-stage-audio-playing' ||
    step.type === 'set-stage-audio-loop-range' ||
    step.type === 'trigger-stage-audio' ||
    step.type === 'set-particle-emitting' ||
    step.type === 'trigger-particle-burst' ||
    step.type === 'model-playback' ||
    step.type === 'play-video' ||
    step.type === 'transition-group'
  );
}
function uniqueId(steps: SceneStepData[], base: string) {
  const used = new Set(steps.map((step) => step.id));
  if (!used.has(base)) return base;
  for (let index = 2; index < 1000; index += 1)
    if (!used.has(`${base}-${index}`)) return `${base}-${index}`;
  return `${base}-${Date.now()}`;
}

function sceneInputText(value: SceneInputBinding['value'] | undefined): string {
  if (value === undefined) return '';
  if (value === null) return 'null';
  return String(value);
}

function parseSceneInputValue(
  input: SceneInputDefinition,
  text: string,
): SceneInputBinding['value'] | undefined {
  if (input.nullable && text === 'null') return null;
  if (input.type === 'string') return text;
  if (input.type === 'boolean') {
    if (text === 'true') return true;
    if (text === 'false') return false;
    return undefined;
  }
  const value = Number(text);
  if (!Number.isFinite(value)) return undefined;
  if (input.type === 'integer' && !Number.isInteger(value)) return undefined;
  return value;
}
function uniqueNestedId(ids: readonly string[], base: string) {
  const used = new Set(ids);
  if (!used.has(base)) return base;
  for (let index = 2; index < 1000; index += 1)
    if (!used.has(`${base}-${index}`)) return `${base}-${index}`;
  return `${base}-${Date.now()}`;
}
function refId(ref: { $ref: { id: string } } | null) {
  return ref?.$ref.id ?? '__none__';
}
function scalar(value: string): string | number | boolean | null {
  if (value === 'null') return null;
  if (value === 'true') return true;
  if (value === 'false') return false;
  const number = Number(value);
  return value.trim() !== '' && Number.isFinite(number) ? number : value;
}

function materialUniforms(
  project: NonNullable<ReturnType<typeof useProjectStore.getState>['document']>,
  materialId: string,
  derivedInterface: MaterialDerivedInterface | null | undefined,
): ShaderUniformData[] {
  if (!isAuthoringProjectView(project)) return [];
  const material = resolveMaterialData(project, materialId).data;
  if (!material) return [];
  const uniforms = derivedInterface?.uniforms ?? material.preset.uniforms;
  return Object.entries(uniforms)
    .filter(([, uniform]) => !uniform.binding && !isMaterialLutType(uniform.type))
    .map(([name, uniform]) => ({
      name,
      type: uniform.type,
      ...(uniform.default !== undefined ? { default: uniform.default } : {}),
      ...(uniform.range ? { range: [uniform.range[0], uniform.range[1]] as [number, number] } : {}),
      ...('label' in uniform && uniform.label !== undefined
        ? { label: uniform.label }
        : 'editor' in uniform && uniform.editor?.label !== undefined
          ? { label: uniform.editor.label }
          : {}),
      ...(uniform.binding !== undefined ? { binding: uniform.binding } : {}),
    }));
}

function defaultUniformValue(
  uniform: ShaderUniformData | undefined,
): Exclude<PlainShaderUniformValue, null> {
  const plain = plainShaderUniformValueSchema.safeParse(uniform?.default);
  if (plain.success && plain.data !== null) return plain.data;
  switch (uniform?.type) {
    case 'bool':
      return false;
    case 'vec2':
      return [0, 0];
    case 'vec3':
      return [0, 0, 0];
    case 'vec4':
      return [0, 0, 0, 0];
    case 'color':
      return { r: 1, g: 1, b: 1, a: 1 };
    default:
      return 0;
  }
}

function uniformValueText(value: Exclude<PlainShaderUniformValue, null>): string {
  return typeof value === 'object' ? JSON.stringify(value) : String(value);
}

function parseUniformValue(
  text: string,
  uniform: ShaderUniformData | undefined,
): Exclude<PlainShaderUniformValue, null> | null {
  if (!uniform) return null;
  if (uniform.type === 'bool') return text === 'true';
  if (uniform.type === 'float' || uniform.type === 'int') {
    const value = Number(text);
    if (!Number.isFinite(value) || (uniform.type === 'int' && !Number.isInteger(value)))
      return null;
    return value;
  }
  try {
    const parsed: unknown = JSON.parse(text);
    if (uniform.type === 'vec2' && Array.isArray(parsed) && parsed.length === 2)
      return parsed as [number, number];
    if (uniform.type === 'vec3' && Array.isArray(parsed) && parsed.length === 3)
      return parsed as [number, number, number];
    if (uniform.type === 'vec4' && Array.isArray(parsed) && parsed.length === 4)
      return parsed as [number, number, number, number];
    if (
      uniform.type === 'color' &&
      typeof parsed === 'object' &&
      parsed !== null &&
      ['r', 'g', 'b', 'a'].every(
        (key) => typeof (parsed as Record<string, unknown>)[key] === 'number',
      )
    )
      return parsed as { r: number; g: number; b: number; a: number };
  } catch {
    return null;
  }
  return null;
}

export function SceneEditor({ tab }: WorkbenchEditorProps) {
  const { t } = useTranslation('workspace');
  const document = useProjectStore((state) => state.document);
  const project = isAuthoringProjectView(document) ? document : null;
  const materialPreviewResources = useOptionalMaterialPreviewProjectResources();
  const [materialInterfaces, setMaterialInterfaces] = useState<
    Readonly<Record<string, MaterialDerivedInterface | null>>
  >({});
  const sceneId = tab.resource?.entityId;
  const record = sceneId && project ? project.scenes[sceneId] : null;
  const acknowledged = parseSceneData(record?.data) ?? defaultSceneData(record?.label ?? 'Scene');
  const { data, commit, commitChecked, feedback } = useSceneEditorFields(
    sceneId,
    tab.id,
    acknowledged,
  );
  const [selectedId, setSelectedId] = useState<string | null>(data.events[0]?.id ?? null);
  useEffect(() => {
    const handlers = ['impulse', 'particles'].map((anchor) =>
      registerWorkbenchTargetHandler(tab.id, anchor, ({ payload }) => {
        if (
          payload &&
          typeof payload === 'object' &&
          'rowId' in payload &&
          typeof payload.rowId === 'string'
        )
          setSelectedId(payload.rowId);
        return false;
      }),
    );
    return () => handlers.forEach((unregister) => unregister());
  }, [tab.id]);
  const [stageEditError, setStageEditError] = useState<string | null>(null);
  const [scrubMs, setScrubMs] = useState(0);
  const [timelinePlaying, setTimelinePlaying] = useState(false);
  const selected = data.events.find((step) => step.id === selectedId) ?? data.events[0] ?? null;
  useEffect(() => {
    let active = true;
    if (!project || !materialPreviewResources) {
      setMaterialInterfaces({});
      return () => {
        active = false;
      };
    }
    const materialIds = Object.keys(project.materials);
    void Promise.all(
      materialIds.map(
        async (materialId) =>
          [
            materialId,
            (await materialPreviewResources.getMaterial(materialId))?.derivedInterface ?? null,
          ] as const,
      ),
    ).then((entries) => {
      if (active) setMaterialInterfaces(Object.fromEntries(entries));
    });
    return () => {
      active = false;
    };
  }, [materialPreviewResources, project]);

  const blankStage = data.stage.kind === 'blank' ? data.stage : null;
  const timelineEndMs = Math.max(
    1000,
    ...data.events.map((event) => event.timeline.startMs + Math.max(event.timeline.durationMs, 1)),
  );
  const timelineTracks = [...new Set(data.events.map((event) => event.timeline.trackId))];
  useEffect(() => {
    if (!timelinePlaying) return;
    const timer = window.setInterval(() => {
      setScrubMs((current) => {
        const next = current + 50;
        return next > timelineEndMs ? 0 : next;
      });
    }, 50);
    return () => window.clearInterval(timer);
  }, [timelinePlaying, timelineEndMs]);
  useEffect(() => {
    if (!timelinePlaying) return;
    const active = [...data.events]
      .reverse()
      .find(
        (event) =>
          scrubMs >= event.timeline.startMs &&
          scrubMs <= event.timeline.startMs + Math.max(event.timeline.durationMs, 1),
      );
    if (active && active.id !== selectedId) setSelectedId(active.id);
  }, [data.events, scrubMs, selectedId, timelinePlaying]);
  if (!project || !record || !sceneId)
    return <div className="p-4 text-sm text-muted-foreground">Scene not found.</div>;
  const sceneActorSlots = [
    ...new Set(data.events.flatMap((step) => (step.type === 'actor-cue' ? [step.slotId] : []))),
  ];
  const replaceStep = (next: SceneStepData) =>
    commit(
      { ...data, events: data.events.map((step) => (step.id === next.id ? next : step)) },
      'Update scene step',
    );
  // A completed raw Stage field must capture its exact admission token
  // before the native queue awaits prior mutations. Do not buffer this edit
  // in a general Scene field session.
  const replaceStageStep = async (next: SceneStepData) => {
    const baseline = data.events.find((event) => event.id === next.id);
    const projectId = useProjectStore.getState().projectInstanceId;
    const owner = recordSaveUnitId('scenes', sceneId);
    try {
      const result = await projectEdits.execute(() => {
        const latest = useProjectStore.getState();
        const events = latest.admittedProject?.scenes[sceneId]?.data.events;
        const index = events?.findIndex((event) => event.id === next.id) ?? -1;
        if (
          latest.projectInstanceId !== projectId ||
          index < 0 ||
          !baseline ||
          !jsonValuesEqual(toJsonValue(events![index]), toJsonValue(baseline))
        )
          throw new Error('Scene Event changed before the Stage edit was applied.');
        return {
          type: 'project.applyPatch',
          label: 'Update Scene Stage Event',
          payload: nativeFieldJsonPatches(
            toJsonValue(baseline),
            toJsonValue(JSON.parse(JSON.stringify(next))),
            buildJsonPointer(['scenes', sceneId, 'data', 'events', String(index)]),
          ),
          originSaveUnitId: owner,
          persistencePolicy: 'manual-save' as const,
        };
      });
      setStageEditError(
        result.ok ? null : (result.diagnostics[0]?.message ?? 'Stage edit rejected.'),
      );
      return result.ok;
    } catch (error) {
      setStageEditError(error instanceof Error ? error.message : String(error));
      return false;
    }
  };
  const stepTitle = (type: SceneStepType) =>
    type === 'inject-stage-impulse'
      ? t('stageImpulse.title')
      : type === 'set-particle-emitting' || type === 'trigger-particle-burst'
        ? t(`stageParticles.title.${type}`)
        : type === 'set-stage-transform'
          ? t('stageTransform.title')
          : type === 'set-camera-lens'
            ? t('cameraLens.title')
            : type === 'set-stage-camera'
              ? t('stageCamera.title')
              : title(type);
  const stepForProject = (
    type: SceneStepType,
    label?: string,
    id?: string,
  ): SceneStepData | null => {
    const step = defaultSceneStep(type, label) as SceneStepData;
    if (id) step.id = id;
    if (step.type === 'inject-stage-impulse') return initialStageImpulse(project, data, step);
    if (step.type === 'stage-playback') {
      for (const owner of ['active-room', 'invocation', 'runtime-session'] as const) {
        const target = playbackTargets(project, data, owner).values().next().value;
        if (target) return { ...step, owner, target };
      }
      return step;
    }
    if (
      step.type === 'set-stage-audio-playing' ||
      step.type === 'set-stage-audio-loop-range' ||
      step.type === 'trigger-stage-audio'
    ) {
      for (const owner of ['active-room', 'invocation', 'runtime-session'] as const) {
        const target = audioSourceTargets(project, data, owner, step.type).values().next().value;
        if (target) return { ...step, owner, target };
      }
      return step;
    }
    if (step.type === 'set-particle-emitting' || step.type === 'trigger-particle-burst') {
      for (const owner of ['active-room', 'invocation', 'runtime-session'] as const) {
        const target = particleEmitterTargets(project, data, owner).values().next().value;
        if (target) return { ...step, owner, target };
      }
      return step;
    }
    if (
      step.type === 'set-stage-camera' ||
      step.type === 'set-camera-lens' ||
      step.type === 'set-stage-transform'
    )
      return initialStageChange(project, data, step);
    if (step.type === 'video-playback') {
      const target = cinematicPlaybackTargets(data).at(-1);
      return target ? { ...step, eventId: target.id } : step;
    }
    if (step.type === 'mount-stage') {
      const id = Object.keys(project.stages)[0];
      return id ? { ...step, stage: { $ref: { collection: 'stages', id } } } : null;
    }
    if (step.type === 'run-stage-activity') {
      const id = Object.keys(activityStages(project))[0];
      return id ? configureActivityStep(step, id, project, data) : null;
    }
    if (step.type === 'actor-cue') {
      const id = Object.keys(project.characters)[0];
      return id ? { ...step, character: sceneCharacterRef(id) } : null;
    }
    if (step.type === 'call-dialogue') {
      const id = Object.keys(project.dialogues)[0];
      return id ? { ...step, dialogue: sceneDialogueRef(id) } : null;
    }
    if (step.type === 'call-scene' || step.type === 'start-detached-scene') {
      const id = Object.keys(project.scenes).find((candidate) => candidate !== sceneId);
      return id ? { ...step, scene: sceneSceneRef(id) } : null;
    }
    if (step.type === 'set-variable') {
      const id = Object.keys(project.variables)[0];
      const value = project.variables[id!]?.data.value;
      return id &&
        (value === null ||
          typeof value === 'boolean' ||
          typeof value === 'number' ||
          typeof value === 'string')
        ? { ...step, variable: sceneVariableRef(id), value }
        : null;
    }
    if (step.type === 'gameplay-effect-batch') {
      const id = Object.keys(project.variables)[0];
      const value = project.variables[id!]?.data.value;
      return id &&
        (value === null ||
          typeof value === 'boolean' ||
          typeof value === 'number' ||
          typeof value === 'string')
        ? {
            ...step,
            operations: [
              {
                id: 'set-global-property',
                kind: 'set-global-property',
                variable: sceneVariableRef(id),
                value,
              },
            ],
          }
        : step;
    }
    if (step.type === 'directed-room-change' || step.type === 'navigation-attempt') {
      const id = Object.keys(project.rooms)[0];
      return id ? { ...step, room: sceneRoomRef(id) } : null;
    }
    if (step.type === 'call-interaction') {
      const id = Object.keys(project.verbs)[0];
      return id ? { ...step, verb: { $ref: { collection: 'verbs', id } } } : null;
    }
    if (step.type === 'material-parameter') {
      const materialId = Object.keys(project.materials).find(
        (id) => resolveMaterialData(project, id).data?.role === 'engine-2d',
      );
      if (!materialId) return null;
      const uniform = materialUniforms(project, materialId, materialInterfaces[materialId])[0];
      if (!uniform) return null;
      return {
        ...step,
        material: sceneMaterialRef(materialId),
        parameter: uniform.name,
        value: defaultUniformValue(uniform),
      };
    }
    if (step.type === 'postprocess-effect') {
      const materialId = Object.keys(project.materials).find(
        (id) => resolveMaterialData(project, id).data?.role === 'postprocess',
      );
      if (!materialId) return step;
      return {
        ...step,
        action: 'upsert',
        materialApplication: emptyMaterialApplication(materialId),
        scope: 'world',
      };
    }
    return step;
  };
  const changeType = (type: SceneStepType) => {
    if (!selected) return;
    const created = stepForProject(type, selected.label, selected.id);
    if (!created) return;
    const next = { ...created, id: selected.id } as SceneStepData;
    replaceStep(next);
  };
  const addStep = (type: SceneStepType) => {
    const created = stepForProject(type, stepTitle(type), uniqueId(data.events, type));
    if (!created) return;
    const step = { ...created, id: uniqueId(data.events, type) } as SceneStepData;
    commit({ ...data, events: [...data.events, step] }, 'Add scene event');
    setSelectedId(step.id);
  };
  const duplicate = () => {
    if (!selected) return;
    const id = uniqueId(data.events, selected.id);
    const step = structuredClone({
      ...selected,
      id,
      label: `${selected.label} Copy`,
    }) as SceneStepData;
    const index = data.events.findIndex((item) => item.id === selected.id);
    const steps = [...data.events];
    steps.splice(index + 1, 0, step);
    commit({ ...data, events: steps }, 'Duplicate scene event');
    setSelectedId(id);
  };
  const remove = () => {
    if (!selected || data.events.length === 1) return;
    const index = data.events.findIndex((item) => item.id === selected.id);
    const steps = data.events.filter((item) => item.id !== selected.id);
    commit({ ...data, events: steps }, 'Delete scene event');
    setSelectedId(steps[Math.min(index, steps.length - 1)]?.id ?? null);
  };
  const move = (delta: number) => {
    if (!selected) return;
    const index = data.events.findIndex((item) => item.id === selected.id);
    const target = index + delta;
    if (target < 0 || target >= data.events.length) return;
    const steps = [...data.events];
    [steps[index], steps[target]] = [steps[target]!, steps[index]!];
    commit({ ...data, events: steps }, 'Reorder scene events');
  };
  const renameStep = async (nextId: string): Promise<boolean> => {
    if (!selected || !isValidEntityId(nextId) || data.events.some((step) => step.id === nextId))
      return false;
    const previousId = selected.id;
    const steps = data.events.map((step): SceneStepData => {
      const renamed = step.id === previousId ? ({ ...step, id: nextId } as SceneStepData) : step;
      if (renamed.type === 'conditional-branch')
        return {
          ...renamed,
          fallbackStepId: renamed.fallbackStepId === previousId ? nextId : renamed.fallbackStepId,
          branches: renamed.branches.map((branch) => ({
            ...branch,
            targetStepId: branch.targetStepId === previousId ? nextId : branch.targetStepId,
          })),
        };
      if (renamed.type === 'run-stage-activity')
        return {
          ...renamed,
          outcomes: Object.fromEntries(
            Object.entries(renamed.outcomes).map(([name, branch]) => [
              name,
              {
                ...branch,
                targetStepId: branch.targetStepId === previousId ? nextId : branch.targetStepId,
              },
            ]),
          ),
          ...(renamed.onCancel === previousId ? { onCancel: nextId } : {}),
          ...(renamed.onFault === previousId ? { onFault: nextId } : {}),
        };
      if (renamed.type === 'choice')
        return {
          ...renamed,
          options: renamed.options.map((option) => ({
            ...option,
            targetStepId: option.targetStepId === previousId ? nextId : option.targetStepId,
          })),
        };
      return renamed;
    });
    const accepted = await commitChecked({ ...data, events: steps }, 'Rename scene event', [
      {
        fromPrefix: `/scenes/${sceneId}/data/events/@${previousId}`,
        toPrefix: `/scenes/${sceneId}/data/events/@${nextId}`,
      },
    ]);
    if (accepted) setSelectedId(nextId);
    return accepted;
  };

  const terminalOptions = [
    ...Object.keys(project.scenes).map((id) => ({
      value: `continue-scene:${id}`,
      label: `Continue/Replace Scene: ${project.scenes[id]!.label}`,
    })),
    ...Object.keys(project.dialogues).map((id) => ({
      value: `continue-dialogue:${id}`,
      label: `Continue/Replace Dialogue: ${project.dialogues[id]!.label}`,
    })),
    { value: 'return', label: 'Return' },
    { value: 'release-to-exploration', label: 'Release to Exploration' },
    { value: 'complete-game', label: 'Complete Game' },
  ];
  const terminalValue =
    data.terminal.kind === 'continue-scene'
      ? `continue-scene:${data.terminal.scene.$ref.id}`
      : data.terminal.kind === 'continue-dialogue'
        ? `continue-dialogue:${data.terminal.dialogue.$ref.id}`
        : data.terminal.kind;
  const conditionEditor = (
    condition: SceneConditionData | undefined,
    onChange: (condition: SceneConditionData | undefined) => void,
  ) => {
    return (
      <div className="space-y-2 rounded border p-2">
        <Label>Condition</Label>
        {condition ? (
          <>
            <RecursiveConditionEditor value={condition} project={project} onChange={onChange} />
            <Button type="button" size="sm" variant="ghost" onClick={() => onChange(undefined)}>
              Remove condition
            </Button>
          </>
        ) : (
          <Button
            type="button"
            size="sm"
            variant="outline"
            onClick={() => onChange({ kind: 'always' })}
          >
            Add condition
          </Button>
        )}
      </div>
    );
  };
  const selectedField = {
    collection: 'scenes' as const,
    recordId: sceneId,
    path: ['events', '@' + (selected?.id ?? '')],
  };
  const revision = scenePreviewRevision(project, sceneId);
  const previewDocument = {
    kind: 'scene-preview' as const,
    recordId: sceneId,
    revision,
    data: {
      ...buildScenePreviewDocumentData(project, sceneId, selected?.id),
      ...(selected?.type === 'set-stage-transform'
        ? { stageTransform: stageTransformPreview(project, data, selected) }
        : {}),
      ...(selected?.type === 'set-camera-lens' || selected?.type === 'set-stage-transform'
        ? { cameraLens: stageLensPreview(project, data, selected) }
        : {}),
      ...(selected?.type === 'set-stage-camera'
        ? { stageCamera: stageCameraPreview(project, data, selected) }
        : {}),
    },
  };

  return (
    <div className="grid h-full min-h-0 grid-cols-[minmax(240px,0.7fr)_minmax(360px,1.3fr)_minmax(320px,1fr)]">
      <section className="min-h-0 overflow-auto border-r p-3">
        {feedback}
        <div className="mb-3 flex gap-2">
          <DropdownMenu>
            <DropdownMenuTrigger render={<Button size="sm" variant="outline" />}>
              Add step
            </DropdownMenuTrigger>
            <DropdownMenuContent align="start">
              {sceneStepTypeValues.map((type) => (
                <DropdownMenuItem
                  key={type}
                  disabled={
                    type === 'run-stage-activity'
                      ? !Object.keys(activityStages(project)).length
                      : type === 'mount-stage' && !Object.keys(project.stages).length
                  }
                  onClick={() => addStep(type as SceneStepType)}
                >
                  {type === 'inject-stage-impulse'
                    ? t('stageImpulse.add')
                    : type === 'set-particle-emitting' || type === 'trigger-particle-burst'
                      ? t(`stageParticles.add.${type}`)
                      : type === 'set-stage-transform'
                        ? t('stageTransform.add')
                        : type === 'set-camera-lens'
                          ? t('cameraLens.add')
                          : type === 'set-stage-camera'
                            ? t('stageCamera.add')
                            : 'Add ' + stepTitle(type)}
                </DropdownMenuItem>
              ))}
            </DropdownMenuContent>
          </DropdownMenu>
        </div>
        <div className="mb-4 rounded border bg-muted/20 p-2">
          <div className="mb-2 flex items-center gap-2">
            <Button
              size="sm"
              variant="outline"
              onClick={() => setTimelinePlaying((playing) => !playing)}
            >
              {timelinePlaying ? 'Pause' : 'Play'}
            </Button>
            <Button
              size="sm"
              variant="ghost"
              onClick={() => {
                setTimelinePlaying(false);
                setScrubMs(0);
              }}
            >
              Reset
            </Button>
            <span className="ml-auto text-xs tabular-nums text-muted-foreground">
              {(scrubMs / 1000).toFixed(2)}s / {(timelineEndMs / 1000).toFixed(2)}s
            </span>
          </div>
          <input
            className="mb-2 w-full"
            type="range"
            min={0}
            max={timelineEndMs}
            step={10}
            value={Math.min(scrubMs, timelineEndMs)}
            onChange={(event) => {
              setTimelinePlaying(false);
              const next = Number(event.target.value);
              setScrubMs(next);
              const active = [...data.events]
                .reverse()
                .find(
                  (item) =>
                    next >= item.timeline.startMs &&
                    next <= item.timeline.startMs + Math.max(item.timeline.durationMs, 1),
                );
              if (active) setSelectedId(active.id);
            }}
          />
          <div className="space-y-1">
            {timelineTracks.map((trackId) => (
              <div key={trackId} className="grid grid-cols-[72px_1fr] items-center gap-2">
                <span className="truncate text-xs text-muted-foreground" title={trackId}>
                  {trackId}
                </span>
                <div className="relative h-8 overflow-hidden rounded bg-background">
                  <div
                    className="pointer-events-none absolute inset-y-0 w-px bg-foreground/60"
                    style={{ left: `${(Math.min(scrubMs, timelineEndMs) / timelineEndMs) * 100}%` }}
                  />
                  {data.events
                    .filter((event) => event.timeline.trackId === trackId)
                    .map((event) => {
                      const left = (event.timeline.startMs / timelineEndMs) * 100;
                      const width = Math.max(
                        1.5,
                        (Math.max(event.timeline.durationMs, 1) / timelineEndMs) * 100,
                      );
                      return (
                        <button
                          key={event.id}
                          type="button"
                          title={`${event.label} · ${event.timeline.startMs}–${event.timeline.startMs + event.timeline.durationMs} ms`}
                          className={`absolute top-1 h-6 overflow-hidden rounded border px-1 text-left text-[10px] ${event.id === selected?.id ? 'bg-accent' : 'bg-muted hover:bg-accent/60'}`}
                          style={{ left: `${left}%`, width: `${Math.min(width, 100 - left)}%` }}
                          onClick={() => {
                            setSelectedId(event.id);
                            setScrubMs(event.timeline.startMs);
                          }}
                        >
                          <span className="block truncate">{event.label}</span>
                        </button>
                      );
                    })}
                </div>
              </div>
            ))}
          </div>
        </div>
        <div className="space-y-1">
          {data.events.map((step, index) => (
            <button
              key={step.id}
              className={`flex w-full items-center gap-2 rounded px-2 py-2 text-left text-sm ${step.id === selected?.id ? 'bg-accent' : 'hover:bg-muted'}`}
              onClick={() => setSelectedId(step.id)}
            >
              <span className="w-6 text-muted-foreground">{index + 1}</span>
              <span className="min-w-0 flex-1 truncate">{step.label}</span>
              <Badge variant="outline">{stepTitle(step.type)}</Badge>
            </button>
          ))}
        </div>
      </section>

      <section className="min-h-0 overflow-auto border-r p-4">
        <div className="mb-4 grid gap-3">
          <Label>
            Display name
            <Input
              value={data.displayName}
              onChange={(event) => commit({ ...data, displayName: event.target.value })}
            />
          </Label>
          <Label>
            Terminal action
            <Select
              value={terminalValue}
              onValueChange={(value) => {
                if (!value) return;
                const [kind, id] = value.split(':');
                const terminal: SceneTerminal =
                  kind === 'continue-scene' && id
                    ? { kind, scene: sceneSceneRef(id), inputs: [] }
                    : kind === 'continue-dialogue' && id
                      ? { kind, dialogue: sceneDialogueRef(id) }
                      : kind === 'return'
                        ? { kind, outcome: null }
                        : kind === 'release-to-exploration'
                          ? { kind }
                          : { kind: 'complete-game' };
                commit({
                  ...data,
                  terminal,
                });
              }}
            >
              {terminalOptions.map((option) => (
                <SelectItem key={option.value} value={option.value}>
                  {option.label}
                </SelectItem>
              ))}
            </Select>
          </Label>
          {data.terminal.kind === 'return' && data.outcomes.length > 0 ? (
            <Label>
              Return outcome
              <Select
                value={data.terminal.outcome ?? '__none__'}
                onValueChange={(outcome) =>
                  commit({
                    ...data,
                    terminal: {
                      kind: 'return',
                      outcome: outcome === '__none__' ? null : outcome,
                    },
                  })
                }
              >
                <SelectItem value="__none__">No outcome</SelectItem>
                {data.outcomes.map((outcome) => (
                  <SelectItem key={outcome.id} value={outcome.id}>
                    {outcome.label}
                  </SelectItem>
                ))}
              </Select>
            </Label>
          ) : null}
          {data.terminal.kind === 'continue-scene' ? (
            <div className="space-y-2 rounded border p-2">
              <span className="text-xs font-medium">Continue Scene inputs</span>
              {(
                parseSceneData(project.scenes[data.terminal.scene.$ref.id]?.data)?.inputs ?? []
              ).map((input) => {
                const binding =
                  data.terminal.kind === 'continue-scene'
                    ? data.terminal.inputs.find((candidate) => candidate.inputId === input.id)
                    : undefined;
                return (
                  <Label key={input.id}>
                    {input.label} ({input.type})
                    <Input
                      value={sceneInputText(binding?.value)}
                      placeholder={input.nullable ? 'null' : input.id}
                      onChange={(event) => {
                        if (data.terminal.kind !== 'continue-scene') return;
                        const value = parseSceneInputValue(input, event.target.value);
                        const inputs = data.terminal.inputs.filter(
                          (candidate) => candidate.inputId !== input.id,
                        );
                        if (value !== undefined) inputs.push({ inputId: input.id, value });
                        commit({ ...data, terminal: { ...data.terminal, inputs } });
                      }}
                    />
                  </Label>
                );
              })}
            </div>
          ) : null}
          <div className="space-y-2 rounded border p-2">
            <div className="flex items-center justify-between">
              <span className="text-xs font-medium">Inputs</span>
              <Button
                type="button"
                size="sm"
                variant="outline"
                onClick={() => {
                  const used = new Set(data.inputs.map((input) => input.id));
                  let suffix = 1;
                  while (used.has(`input-${suffix}`)) suffix += 1;
                  commit({
                    ...data,
                    inputs: [
                      ...data.inputs,
                      {
                        id: `input-${suffix}`,
                        label: `Input ${suffix}`,
                        type: 'string',
                        nullable: false,
                      },
                    ],
                  });
                }}
              >
                Add Input
              </Button>
            </div>
            {data.inputs.map((input, index) => (
              <div
                key={`${input.id}-${index}`}
                className="grid grid-cols-[1fr_1fr_110px_auto] gap-2"
              >
                <SemanticIdInput
                  collection="scenes"
                  recordId={sceneId}
                  pathParts={['inputs', '@' + input.id, 'id']}
                  value={input.id}
                  aria-label={`Input ${index + 1} ID`}
                  onCommit={(nextId) => {
                    if (data.inputs.some((entry) => entry.id === nextId)) return false;
                    const inputs = data.inputs.map((entry) =>
                      entry.id === input.id ? { ...entry, id: nextId } : entry,
                    );
                    return commitChecked({ ...data, inputs }, 'Rename Scene input', [
                      {
                        fromPrefix: `/scenes/${sceneId}/data/inputs/@${input.id}`,
                        toPrefix: `/scenes/${sceneId}/data/inputs/@${nextId}`,
                      },
                    ]);
                  }}
                />
                <Input
                  value={input.label}
                  aria-label={`Input ${index + 1} label`}
                  onChange={(event) => {
                    const inputs = [...data.inputs];
                    inputs[index] = { ...input, label: event.target.value };
                    commit({ ...data, inputs });
                  }}
                />
                <Select
                  value={input.type}
                  onValueChange={(type) => {
                    const inputs = [...data.inputs];
                    inputs[index] = {
                      ...input,
                      type: type as typeof input.type,
                      defaultValue: undefined,
                    };
                    commit({ ...data, inputs });
                  }}
                >
                  <SelectItem value="boolean">Boolean</SelectItem>
                  <SelectItem value="integer">Integer</SelectItem>
                  <SelectItem value="number">Number</SelectItem>
                  <SelectItem value="string">String</SelectItem>
                </Select>
                <Button
                  type="button"
                  size="sm"
                  variant="ghost"
                  onClick={() =>
                    commit({ ...data, inputs: data.inputs.filter((_, item) => item !== index) })
                  }
                >
                  Remove
                </Button>
              </div>
            ))}
          </div>
          <div className="space-y-2 rounded border p-2">
            <div className="flex items-center justify-between">
              <span className="text-xs font-medium">Outcomes</span>
              <Button
                type="button"
                size="sm"
                variant="outline"
                onClick={() => {
                  const used = new Set(data.outcomes.map((outcome) => outcome.id));
                  let suffix = 1;
                  while (used.has(`outcome-${suffix}`)) suffix += 1;
                  commit({
                    ...data,
                    outcomes: [
                      ...data.outcomes,
                      { id: `outcome-${suffix}`, label: `Outcome ${suffix}` },
                    ],
                  });
                }}
              >
                Add Outcome
              </Button>
            </div>
            {data.outcomes.map((outcome, index) => (
              <div key={`${outcome.id}-${index}`} className="grid grid-cols-[1fr_1fr_auto] gap-2">
                <SemanticIdInput
                  collection="scenes"
                  recordId={sceneId}
                  pathParts={['outcomes', '@' + outcome.id, 'id']}
                  value={outcome.id}
                  aria-label={`Outcome ${index + 1} ID`}
                  onCommit={(nextId) => {
                    if (data.outcomes.some((entry) => entry.id === nextId)) return false;
                    const outcomes = data.outcomes.map((entry) =>
                      entry.id === outcome.id ? { ...entry, id: nextId } : entry,
                    );
                    const terminal =
                      data.terminal.kind === 'return' && data.terminal.outcome === outcome.id
                        ? { ...data.terminal, outcome: nextId }
                        : data.terminal;
                    return commitChecked({ ...data, outcomes, terminal }, 'Rename Scene outcome', [
                      {
                        fromPrefix: `/scenes/${sceneId}/data/outcomes/@${outcome.id}`,
                        toPrefix: `/scenes/${sceneId}/data/outcomes/@${nextId}`,
                      },
                    ]);
                  }}
                />
                <Input
                  value={outcome.label}
                  aria-label={`Outcome ${index + 1} label`}
                  onChange={(event) => {
                    const outcomes = [...data.outcomes];
                    outcomes[index] = { ...outcome, label: event.target.value };
                    commit({ ...data, outcomes });
                  }}
                />
                <Button
                  type="button"
                  size="sm"
                  variant="ghost"
                  onClick={() =>
                    commit({ ...data, outcomes: data.outcomes.filter((_, item) => item !== index) })
                  }
                >
                  Remove
                </Button>
              </div>
            ))}
          </div>
          <Label>
            Stage
            <Select
              value={data.stage.kind}
              onValueChange={(kind) => {
                if (kind === 'inherited') commit({ ...data, stage: { kind: 'inherited' } });
                else if (kind === 'staged-room')
                  commit({
                    ...data,
                    stage: {
                      kind: 'staged-room',
                      room: sceneRoomRef(Object.keys(project.rooms)[0] ?? 'room'),
                    },
                  });
                else
                  commit({
                    ...data,
                    stage: {
                      kind: 'blank',
                      background: {
                        asset: null,
                        materialApplication: null,
                        color: '#0f172a',
                        fit: 'cover',
                      },
                      layout: null,
                    },
                  });
              }}
            >
              <SelectItem value="inherited">Inherited</SelectItem>
              <SelectItem value="staged-room">Staged Room</SelectItem>
              <SelectItem value="blank">Blank</SelectItem>
            </Select>
          </Label>
          {data.stage.kind === 'staged-room' ? (
            <Label>
              Staged Room
              <Select
                value={data.stage.room.$ref.id}
                onValueChange={(id) => {
                  if (id)
                    commit({ ...data, stage: { kind: 'staged-room', room: sceneRoomRef(id) } });
                }}
              >
                {Object.entries(project.rooms).map(([id, item]) => (
                  <SelectItem key={id} value={id}>
                    {item.label}
                  </SelectItem>
                ))}
              </Select>
            </Label>
          ) : null}
          {blankStage ? (
            <Label>
              Stage background asset
              <Select
                value={refId(blankStage.background.asset)}
                onValueChange={(id) => {
                  if (id)
                    commit({
                      ...data,
                      stage: {
                        ...blankStage,
                        background: {
                          ...blankStage.background,
                          asset: id === '__none__' ? null : sceneAssetRef(id),
                        },
                      },
                    });
                }}
              >
                <SelectItem value="__none__">None</SelectItem>
                {Object.entries(project.assets).map(([id, item]) => (
                  <SelectItem key={id} value={id}>
                    {item.label}
                  </SelectItem>
                ))}
              </Select>
            </Label>
          ) : null}
          {blankStage ? (
            <div className="space-y-1.5">
              <Label>Stage background Material</Label>
              <MaterialApplicationEditor
                project={project}
                value={blankStage.background.materialApplication}
                expectedRole="engine-2d"
                ariaLabel="Scene stage background Material"
                overrideLabel="Scene override"
                onChange={(materialApplication) =>
                  commit({
                    ...data,
                    stage: {
                      ...blankStage,
                      background: { ...blankStage.background, materialApplication },
                    },
                  })
                }
              />
            </div>
          ) : null}
          {blankStage ? (
            <Label>
              Stage background color
              <Input
                value={blankStage.background.color ?? ''}
                onChange={(event) =>
                  commit({
                    ...data,
                    stage: {
                      ...blankStage,
                      background: {
                        ...blankStage.background,
                        color: event.target.value || null,
                      },
                    },
                  })
                }
              />
            </Label>
          ) : null}
          {blankStage ? (
            <Label>
              Stage background fit
              <Select
                value={blankStage.background.fit}
                onValueChange={(fit) =>
                  commit({
                    ...data,
                    stage: {
                      ...blankStage,
                      background: {
                        ...blankStage.background,
                        fit: fit as typeof blankStage.background.fit,
                      },
                    },
                  })
                }
              >
                {['cover', 'contain', 'stretch', 'center'].map((value) => (
                  <SelectItem key={value} value={value}>
                    {title(value)}
                  </SelectItem>
                ))}
              </Select>
            </Label>
          ) : null}
          {blankStage ? (
            <Label>
              Stage layout
              <Select
                value={refId(blankStage.layout)}
                onValueChange={(id) => {
                  if (id)
                    commit({
                      ...data,
                      stage: {
                        ...blankStage,
                        layout: id === '__none__' ? null : sceneLayoutRef(id),
                      },
                    });
                }}
              >
                <SelectItem value="__none__">None</SelectItem>
                {Object.entries(project.layouts).map(([id, item]) => (
                  <SelectItem key={id} value={id}>
                    {item.label}
                  </SelectItem>
                ))}
              </Select>
            </Label>
          ) : null}
        </div>
        {!selected ? null : (
          <div className="space-y-4">
            <div className="flex gap-2">
              <Button size="sm" variant="outline" onClick={() => move(-1)}>
                Up
              </Button>
              <Button size="sm" variant="outline" onClick={() => move(1)}>
                Down
              </Button>
              <Button size="sm" variant="outline" onClick={duplicate}>
                Duplicate
              </Button>
              <Button
                size="sm"
                variant="destructive"
                disabled={data.events.length === 1}
                onClick={remove}
              >
                Delete
              </Button>
            </div>
            <Label>
              Type
              <Select
                value={selected.type}
                onValueChange={(value) => changeType(value as SceneStepType)}
              >
                {sceneStepTypeValues.map((type) => (
                  <SelectItem
                    key={type}
                    value={type}
                    disabled={
                      type === 'run-stage-activity'
                        ? !Object.keys(activityStages(project)).length
                        : type === 'mount-stage' && !Object.keys(project.stages).length
                    }
                  >
                    {stepTitle(type)}
                  </SelectItem>
                ))}
              </Select>
            </Label>
            <Label>
              Event ID
              <SemanticIdInput
                collection="scenes"
                recordId={sceneId}
                pathParts={['events', '@' + selected.id, 'id']}
                value={selected.id}
                onCommit={renameStep}
              />
            </Label>
            <Label>
              Label
              <Input
                value={selected.label}
                onChange={(event) =>
                  replaceStep({ ...selected, label: event.target.value } as SceneStepData)
                }
              />
            </Label>
            {selected.type !== 'comment' && (
              <label className="flex items-center gap-2">
                <Switch
                  checked={selected.blockRollback ?? false}
                  onCheckedChange={(checked) =>
                    replaceStep({ ...selected, blockRollback: checked })
                  }
                />
                Block rollback
              </label>
            )}
            {selected.type === 'show-text' && (
              <SeenTrackingFields
                value={selected}
                onChange={(patch) => replaceStep({ ...selected, ...patch })}
              />
            )}
            <div className="grid grid-cols-3 gap-3">
              <Label>
                Timeline track
                <Input
                  value={selected.timeline.trackId}
                  onChange={(event) =>
                    replaceStep({
                      ...selected,
                      timeline: { ...selected.timeline, trackId: event.target.value },
                    } as SceneStepData)
                  }
                />
              </Label>
              <Label>
                Start (ms)
                <SemanticNumberInput
                  collection="scenes"
                  recordId={sceneId}
                  pathParts={['events', '@' + selected.id, 'timeline', 'startMs']}
                  mode="integer"
                  min={0}
                  value={selected.timeline.startMs}
                  onChange={(event) =>
                    replaceStep({
                      ...selected,
                      timeline: {
                        ...selected.timeline,
                        startMs: Math.max(0, Number(event.target.value) || 0),
                      },
                    } as SceneStepData)
                  }
                />
              </Label>
              <Label>
                Duration (ms)
                <SemanticNumberInput
                  collection="scenes"
                  recordId={sceneId}
                  pathParts={['events', '@' + selected.id, 'timeline', 'durationMs']}
                  mode="integer"
                  min={0}
                  value={selected.timeline.durationMs}
                  onChange={(event) =>
                    replaceStep({
                      ...selected,
                      timeline: {
                        ...selected.timeline,
                        durationMs: Math.max(0, Number(event.target.value) || 0),
                      },
                    } as SceneStepData)
                  }
                />
              </Label>
            </div>
            {'completionDependencies' in selected && (
              <Label>
                Completion dependencies
                <Input
                  value={selected.completionDependencies.join(', ')}
                  placeholder="Earlier Event IDs, comma-separated"
                  onChange={(event) =>
                    replaceStep({
                      ...selected,
                      completionDependencies: event.target.value
                        .split(',')
                        .map((value) => value.trim())
                        .filter(Boolean),
                    } as SceneStepData)
                  }
                />
              </Label>
            )}
            {'enabled' in selected && (
              <Label className="flex items-center gap-2">
                Enabled
                <Switch
                  checked={selected.enabled}
                  onCheckedChange={(enabled) =>
                    replaceStep({ ...selected, enabled } as SceneStepData)
                  }
                />
              </Label>
            )}
            {'condition' in selected &&
              conditionEditor(selected.condition, (condition) =>
                replaceStep({ ...selected, condition } as SceneStepData),
              )}
            {'autosaveSafePoint' in selected && (
              <Label className="flex items-center gap-2">
                Autosave safe point
                <Switch
                  checked={selected.autosaveSafePoint}
                  onCheckedChange={(autosaveSafePoint) =>
                    replaceStep({ ...selected, autosaveSafePoint } as SceneStepData)
                  }
                />
              </Label>
            )}
            {isPresentationOwnedStep(selected) && selected.type !== 'model-playback' && (
              <Label>
                Presentation ownership
                <Select
                  value={selected.owner}
                  onValueChange={(owner) => {
                    if (selected.type === 'set-composition-inputs') {
                      if (owner === 'invocation' || owner === 'active-room')
                        replaceStep({ ...selected, owner });
                    } else {
                      replaceStep({ ...selected, owner: owner as typeof selected.owner });
                    }
                  }}
                >
                  <SelectItem value="invocation">Scene Invocation</SelectItem>
                  <SelectItem value="active-room">Active Room</SelectItem>
                  {selected.type !== 'set-composition-inputs' && (
                    <SelectItem value="runtime-session">Runtime Session</SelectItem>
                  )}
                </Select>
              </Label>
            )}
            {selected.type === 'set-composition-inputs' && (
              <SceneInputEasingFields field={selectedField} step={selected} replace={replaceStep} />
            )}
            {selected.type === 'set-stage-camera' && (
              <StageCameraFields
                key={selected.id}
                project={project}
                scene={data}
                field={selectedField}
                step={selected}
                replace={replaceStep}
              />
            )}
            {selected.type === 'set-camera-lens' && (
              <CameraLensFields
                key={selected.id}
                project={project}
                scene={data}
                field={selectedField}
                step={selected}
                replace={replaceStep}
              />
            )}
            {selected.type === 'set-stage-transform' && (
              <StageTransformFields
                key={selected.id}
                project={project}
                scene={data}
                field={selectedField}
                step={selected}
                replace={replaceStep}
              />
            )}
            {selected.type === 'inject-stage-impulse' && (
              <StageImpulseFields
                project={project}
                scene={data}
                scope={{
                  saveUnitId: recordSaveUnitId('scenes', sceneId),
                  pathParts: ['scenes', sceneId, 'data', 'events', '@' + selected.id],
                }}
                step={selected}
                replace={replaceStageStep}
              />
            )}
            {selected.type === 'stage-playback' && (
              <StagePlaybackFields
                project={project}
                scene={data}
                sceneId={sceneId}
                step={selected}
                replace={replaceStep}
              />
            )}
            {(selected.type === 'set-stage-audio-playing' ||
              selected.type === 'set-stage-audio-loop-range' ||
              selected.type === 'trigger-stage-audio') && (
              <StageAudioFields
                project={project}
                scene={data}
                sceneId={sceneId}
                step={selected}
                replace={replaceStep}
              />
            )}
            {selected.type === 'stage-motion' && selected.mode === 'ambient' && (
              <StageMotionFields
                project={project}
                scene={data}
                sceneId={sceneId}
                step={selected}
                replace={replaceStageStep}
              />
            )}
            {(selected.type === 'set-particle-emitting' ||
              selected.type === 'trigger-particle-burst') && (
              <StageParticleFields
                project={project}
                scene={data}
                sceneId={sceneId}
                step={selected}
                replace={replaceStep}
              />
            )}
            {selected.type === 'video-playback' && (
              <VideoPlaybackFields
                scene={data}
                sceneId={sceneId}
                step={selected}
                replace={replaceStep}
              />
            )}
            {selected.type === 'model-playback' && (
              <ModelPlaybackFields
                value={selected}
                onCommit={(fields) => replaceStep(replaceModelPlayback(selected, fields))}
              />
            )}
            {selected.type === 'run-stage-activity' && (
              <SceneActivityFields
                scope={{
                  saveUnitId: recordSaveUnitId('scenes', sceneId),
                  pathParts: ['scenes', sceneId, 'data', 'events', '@' + selected.id],
                }}
                step={selected}
                scene={data}
                project={project}
                onChange={replaceStageStep}
              />
            )}
            {(selected.type === 'mount-stage' || selected.type === 'unmount-stage') && (
              <SceneStageMountFields
                scope={{
                  saveUnitId: recordSaveUnitId('scenes', sceneId),
                  pathParts: ['scenes', sceneId, 'data', 'events', '@' + selected.id],
                }}
                step={selected}
                project={project}
                onChange={replaceStageStep}
              />
            )}
            {stageEditError &&
              ['run-stage-activity', 'mount-stage', 'unmount-stage'].includes(selected.type) && (
                <p role="alert" className="text-xs text-destructive">
                  {stageEditError}
                </p>
              )}
            {selected.type === 'play-video' && (
              <>
                <Label>
                  Video Asset
                  <Select
                    value={refId(selected.video)}
                    onValueChange={(id) => {
                      if (id)
                        replaceStep({
                          ...selected,
                          video: { $ref: { collection: 'assets', id } },
                        });
                    }}
                  >
                    {Object.entries(project.assets)
                      .filter(([, asset]) => parseAssetData(asset.data)?.kind === 'video')
                      .sort(([left], [right]) => left.localeCompare(right))
                      .map(([id, asset]) => (
                        <SelectItem key={id} value={id}>
                          {asset.label || id}
                        </SelectItem>
                      ))}
                  </Select>
                </Label>
                <Label>
                  Audio Source
                  <Select
                    value={selected.audioSource ?? 'embedded'}
                    onValueChange={(audioSource) => {
                      if (audioSource === 'embedded') {
                        replaceStep({ ...selected, audioSource: 'embedded', audioAsset: null });
                      } else if (audioSource === 'external') {
                        const firstAudio = Object.entries(project.assets)
                          .filter(([, asset]) => parseAssetData(asset.data)?.kind === 'audio')
                          .sort(([left], [right]) => left.localeCompare(right))[0]?.[0];
                        replaceStep({
                          ...selected,
                          audioSource: 'external',
                          audioAsset:
                            selected.audioAsset ??
                            (firstAudio
                              ? { $ref: { collection: 'assets', id: firstAudio } }
                              : null),
                        });
                      }
                    }}
                  >
                    <SelectItem value="embedded">Embedded</SelectItem>
                    <SelectItem value="external">External Audio Asset</SelectItem>
                  </Select>
                </Label>
                {(selected.audioSource ?? 'embedded') === 'external' && (
                  <Label>
                    Audio Asset
                    <Select
                      value={refId(selected.audioAsset ?? null)}
                      onValueChange={(id) => {
                        replaceStep({
                          ...selected,
                          audioAsset: id ? { $ref: { collection: 'assets', id } } : null,
                        });
                      }}
                    >
                      {Object.entries(project.assets)
                        .filter(([, asset]) => parseAssetData(asset.data)?.kind === 'audio')
                        .sort(([left], [right]) => left.localeCompare(right))
                        .map(([id, asset]) => (
                          <SelectItem key={id} value={id}>
                            {asset.label || id}
                          </SelectItem>
                        ))}
                    </Select>
                  </Label>
                )}
                <Label>
                  Volume
                  <SemanticNumberInput
                    collection="scenes"
                    recordId={sceneId}
                    pathParts={['events', '@' + selected.id, 'volume']}
                    mode="decimal"
                    min={0}
                    max={1}
                    step={0.05}
                    value={selected.volume ?? 1}
                    onChange={(event) => {
                      const next = Number(event.target.value);
                      if (Number.isFinite(next))
                        replaceStep({ ...selected, volume: Math.min(1, Math.max(0, next)) });
                    }}
                  />
                </Label>
                <Label className="flex items-center gap-2">
                  Muted
                  <Switch
                    checked={selected.muted ?? false}
                    onCheckedChange={(muted) => replaceStep({ ...selected, muted })}
                  />
                </Label>
                <Label>
                  Background Audio Mix
                  <Select
                    value={selected.backgroundAudioMix ?? 'pause'}
                    onValueChange={(backgroundAudioMix) => {
                      if (
                        backgroundAudioMix === 'pause' ||
                        backgroundAudioMix === 'duck' ||
                        backgroundAudioMix === 'continue'
                      )
                        replaceStep({ ...selected, backgroundAudioMix });
                    }}
                  >
                    <SelectItem value="pause">Pause</SelectItem>
                    <SelectItem value="duck">Duck</SelectItem>
                    <SelectItem value="continue">Continue</SelectItem>
                  </Select>
                </Label>
                <Label className="flex items-center gap-2">
                  Wait for completion
                  <Switch
                    checked={selected.waitForCompletion}
                    onCheckedChange={(waitForCompletion) =>
                      replaceStep({ ...selected, waitForCompletion })
                    }
                  />
                </Label>
                <Label>
                  Framing
                  <Select
                    value={selected.fit}
                    onValueChange={(fit) => {
                      if (fit === 'fit' || fit === 'fill' || fit === 'stretch')
                        replaceStep({ ...selected, fit });
                    }}
                  >
                    <SelectItem value="fit">Fit (letterbox)</SelectItem>
                    <SelectItem value="fill">Fill (crop)</SelectItem>
                    <SelectItem value="stretch">Stretch</SelectItem>
                  </Select>
                </Label>
                <Label className="flex items-center gap-2">
                  Custom rectangle
                  <Switch
                    checked={selected.targetRect !== null}
                    onCheckedChange={(enabled) =>
                      replaceStep({
                        ...selected,
                        targetRect: enabled ? { x: 0.1, y: 0.1, width: 0.8, height: 0.8 } : null,
                      })
                    }
                  />
                </Label>
                {selected.targetRect && (
                  <div className="grid grid-cols-2 gap-2">
                    {(['x', 'y', 'width', 'height'] as const).map((axis) => (
                      <Label key={axis}>
                        {axis.toUpperCase()}
                        <Input
                          type="number"
                          min={axis === 'width' || axis === 'height' ? 0.01 : 0}
                          max={1}
                          step={0.05}
                          value={selected.targetRect?.[axis] ?? 0}
                          onChange={(event) => {
                            const next = Number(event.target.value);
                            if (!Number.isFinite(next) || !selected.targetRect) return;
                            replaceStep({
                              ...selected,
                              targetRect: { ...selected.targetRect, [axis]: next },
                            });
                          }}
                        />
                      </Label>
                    ))}
                  </div>
                )}
                <Label className="flex items-center gap-2">
                  Transparent background
                  <Switch
                    checked={selected.background === null}
                    onCheckedChange={(transparent) =>
                      replaceStep({
                        ...selected,
                        background: transparent ? null : '#000000',
                      })
                    }
                  />
                </Label>
                {selected.background !== null && (
                  <Label>
                    Background color
                    <Input
                      type="text"
                      value={selected.background}
                      onChange={(event) =>
                        replaceStep({ ...selected, background: event.target.value })
                      }
                    />
                  </Label>
                )}
                <Label>
                  Skip policy
                  <Select
                    value={selected.skipPolicy}
                    onValueChange={(skipPolicy) => {
                      if (
                        skipPolicy === 'always' ||
                        skipPolicy === 'after-viewed' ||
                        skipPolicy === 'never'
                      )
                        replaceStep({ ...selected, skipPolicy });
                    }}
                  >
                    <SelectItem value="always">Always skippable</SelectItem>
                    <SelectItem value="after-viewed">Previously watched only</SelectItem>
                    <SelectItem value="never">Never skippable</SelectItem>
                  </Select>
                </Label>
                <Label className="flex items-center gap-2">
                  Allow player controls
                  <Switch
                    checked={selected.allowPlayerControls}
                    onCheckedChange={(allowPlayerControls) =>
                      replaceStep({ ...selected, allowPlayerControls })
                    }
                  />
                </Label>
                <Label>
                  Order
                  <SemanticNumberInput
                    collection="scenes"
                    recordId={sceneId}
                    pathParts={['events', '@' + selected.id, 'order']}
                    mode="integer"
                    value={selected.order}
                    onChange={(event) =>
                      replaceStep({ ...selected, order: Number(event.target.value) })
                    }
                  />
                </Label>
              </>
            )}
            {selected.type === 'set-background' && (
              <>
                <Label>
                  Asset
                  <Select
                    value={refId(selected.asset)}
                    onValueChange={(id) => {
                      if (id)
                        replaceStep({
                          ...selected,
                          asset: id === '__none__' ? null : sceneAssetRef(id),
                        });
                    }}
                  >
                    <SelectItem value="__none__">None</SelectItem>
                    {Object.entries(project.assets).map(([id, item]) => (
                      <SelectItem key={id} value={id}>
                        {item.label}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
                <div className="space-y-1.5">
                  <Label>Material</Label>
                  <MaterialApplicationEditor
                    project={project}
                    value={selected.materialApplication}
                    expectedRole="engine-2d"
                    ariaLabel={`Scene background ${selected.id} Material`}
                    overrideLabel="Scene override"
                    onChange={(materialApplication) =>
                      replaceStep({ ...selected, materialApplication })
                    }
                  />
                </div>
                <Label>
                  Color
                  <Input
                    value={selected.color ?? ''}
                    onChange={(event) =>
                      replaceStep({ ...selected, color: event.target.value || null })
                    }
                  />
                </Label>
                <Label>
                  Fit
                  <Select
                    value={selected.fit}
                    onValueChange={(fit) =>
                      replaceStep({ ...selected, fit: fit as typeof selected.fit })
                    }
                  >
                    {['cover', 'contain', 'stretch', 'center'].map((value) => (
                      <SelectItem key={value} value={value}>
                        {title(value)}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
                <Label>
                  Transition
                  <Select
                    value={selected.transition}
                    onValueChange={(value) => {
                      const transition = value as typeof selected.transition;
                      replaceStep({
                        ...selected,
                        transition,
                        durationMs: transition === 'fade' ? Math.max(selected.durationMs, 500) : 0,
                        waitForCompletion: transition === 'fade' && selected.waitForCompletion,
                      });
                    }}
                  >
                    {['none', 'fade', 'cut'].map((value) => (
                      <SelectItem key={value} value={value}>
                        {title(value)}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
                <Label>
                  Duration (ms)
                  <SemanticNumberInput
                    disabled={selected.transition !== 'fade'}
                    collection="scenes"
                    recordId={sceneId}
                    pathParts={['events', '@' + selected.id, 'durationMs']}
                    mode="integer"
                    min="0"
                    value={selected.durationMs}
                    onChange={(event) =>
                      replaceStep({ ...selected, durationMs: Number(event.target.value) })
                    }
                  />
                </Label>
                <Label className="flex items-center gap-2">
                  Wait for completion
                  <Switch
                    disabled={selected.transition !== 'fade'}
                    checked={selected.waitForCompletion}
                    onCheckedChange={(waitForCompletion) =>
                      replaceStep({ ...selected, waitForCompletion })
                    }
                  />
                </Label>
                <Label className="flex items-center gap-2">
                  Skippable
                  <Switch
                    disabled={selected.transition !== 'fade'}
                    checked={selected.skippable}
                    onCheckedChange={(skippable) => replaceStep({ ...selected, skippable })}
                  />
                </Label>
              </>
            )}
            {selected.type === 'actor-cue' && (
              <>
                <Label>
                  Actor slot
                  <Input
                    value={selected.slotId}
                    onChange={(event) => replaceStep({ ...selected, slotId: event.target.value })}
                  />
                </Label>
                <Label>
                  Character
                  <Select
                    value={selected.character.$ref.id}
                    onValueChange={(id) => {
                      if (id) replaceStep({ ...selected, character: sceneCharacterRef(id) });
                    }}
                  >
                    {Object.entries(project.characters).map(([id, item]) => (
                      <SelectItem key={id} value={id}>
                        {item.label}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
                <Label>
                  Action
                  <Select
                    value={selected.action}
                    onValueChange={(action) =>
                      replaceStep({ ...selected, action: action as typeof selected.action })
                    }
                  >
                    {['show', 'hide', 'move', 'profile', 'pose', 'expression', 'appearance'].map(
                      (value) => (
                        <SelectItem key={value} value={value}>
                          {title(value)}
                        </SelectItem>
                      ),
                    )}
                  </Select>
                </Label>
                <Label>
                  Profile ID
                  <Input
                    value={selected.profileId ?? ''}
                    onChange={(event) =>
                      replaceStep({ ...selected, profileId: event.target.value || null })
                    }
                  />
                </Label>
                <Label>
                  Pose ID
                  <Input
                    value={selected.poseId ?? ''}
                    onChange={(event) =>
                      replaceStep({ ...selected, poseId: event.target.value || null })
                    }
                  />
                </Label>
                <Label>
                  Appearance ID
                  <Input
                    value={selected.appearanceId ?? ''}
                    onChange={(event) =>
                      replaceStep({ ...selected, appearanceId: event.target.value || null })
                    }
                  />
                </Label>
                <Label>
                  Expression ID
                  <Input
                    value={selected.expressionId ?? ''}
                    onChange={(event) =>
                      replaceStep({ ...selected, expressionId: event.target.value || null })
                    }
                  />
                </Label>
                <ExpressionWeightField
                  value={selected.weight}
                  placeholder={selected.expressionId ? '1' : 'preserve'}
                  onChange={(weight) => replaceStep(withExpressionWeight(selected, weight))}
                />
                <Label>
                  Position
                  <Select
                    value={selected.position}
                    onValueChange={(position) =>
                      replaceStep({ ...selected, position: position as typeof selected.position })
                    }
                  >
                    {['left', 'center', 'right', 'custom'].map((value) => (
                      <SelectItem key={value} value={value}>
                        {title(value)}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
                <Label>
                  Offset X
                  <SemanticNumberInput
                    collection="scenes"
                    recordId={sceneId}
                    pathParts={['events', '@' + selected.id, 'offset', 'x']}
                    value={selected.offset.x}
                    onChange={(event) =>
                      replaceStep({
                        ...selected,
                        offset: { ...selected.offset, x: Number(event.target.value) },
                      })
                    }
                  />
                </Label>
                <Label>
                  Offset Y
                  <SemanticNumberInput
                    collection="scenes"
                    recordId={sceneId}
                    pathParts={['events', '@' + selected.id, 'offset', 'y']}
                    value={selected.offset.y}
                    onChange={(event) =>
                      replaceStep({
                        ...selected,
                        offset: { ...selected.offset, y: Number(event.target.value) },
                      })
                    }
                  />
                </Label>
                <Label>
                  Scale
                  <SemanticNumberInput
                    collection="scenes"
                    recordId={sceneId}
                    pathParts={['events', '@' + selected.id, 'scale']}
                    min="0.01"
                    step="0.05"
                    value={selected.scale}
                    onChange={(event) =>
                      replaceStep({ ...selected, scale: Number(event.target.value) })
                    }
                  />
                </Label>
                <Label>
                  Transition
                  <Select
                    value={selected.transition}
                    onValueChange={(value) => {
                      const transition = value as typeof selected.transition;
                      replaceStep({
                        ...selected,
                        transition,
                        durationMs: transition === 'none' ? 0 : Math.max(selected.durationMs, 300),
                        waitForCompletion: transition !== 'none' && selected.waitForCompletion,
                      });
                    }}
                  >
                    {['none', 'fade', 'slide'].map((value) => (
                      <SelectItem key={value} value={value}>
                        {title(value)}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
                <Label>
                  Duration (ms)
                  <SemanticNumberInput
                    disabled={selected.transition === 'none'}
                    collection="scenes"
                    recordId={sceneId}
                    pathParts={['events', '@' + selected.id, 'durationMs']}
                    mode="integer"
                    min="0"
                    value={selected.durationMs}
                    onChange={(event) =>
                      replaceStep({ ...selected, durationMs: Number(event.target.value) })
                    }
                  />
                </Label>
                <Label className="flex items-center gap-2">
                  Wait for completion
                  <Switch
                    disabled={selected.transition === 'none'}
                    checked={selected.waitForCompletion}
                    onCheckedChange={(waitForCompletion) =>
                      replaceStep({ ...selected, waitForCompletion })
                    }
                  />
                </Label>
                <Label className="flex items-center gap-2">
                  Skippable
                  <Switch
                    disabled={selected.transition === 'none'}
                    checked={selected.skippable}
                    onCheckedChange={(skippable) => replaceStep({ ...selected, skippable })}
                  />
                </Label>
              </>
            )}
            {selected.type === 'call-dialogue' && (
              <>
                <Label>
                  Dialogue
                  <Select
                    value={selected.dialogue.$ref.id}
                    onValueChange={(id) => {
                      if (id) replaceStep({ ...selected, dialogue: sceneDialogueRef(id) });
                    }}
                  >
                    {Object.entries(project.dialogues).map(([id, item]) => (
                      <SelectItem key={id} value={id}>
                        {item.label}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
                <Label>
                  Start block ID
                  <Input
                    value={selected.startBlockId ?? ''}
                    onChange={(event) =>
                      replaceStep({ ...selected, startBlockId: event.target.value || null })
                    }
                  />
                </Label>
              </>
            )}
            {(selected.type === 'call-scene' || selected.type === 'start-detached-scene') && (
              <>
                <Label>
                  Scene
                  <Select
                    value={selected.scene.$ref.id}
                    onValueChange={(id) => {
                      if (id) replaceStep({ ...selected, scene: sceneSceneRef(id), inputs: [] });
                    }}
                  >
                    {Object.entries(project.scenes)
                      .filter(([id]) => id !== sceneId)
                      .map(([id, item]) => (
                        <SelectItem key={id} value={id}>
                          {item.label}
                        </SelectItem>
                      ))}
                  </Select>
                </Label>
                {selected.type === 'start-detached-scene' ? (
                  <Label>
                    Ownership
                    <Select
                      value={selected.owner}
                      onValueChange={(owner) =>
                        replaceStep({
                          ...selected,
                          owner: owner as typeof selected.owner,
                        })
                      }
                    >
                      <SelectItem value="flow">Flow</SelectItem>
                      <SelectItem value="active-room">Active Room</SelectItem>
                      <SelectItem value="runtime-session">Runtime Session</SelectItem>
                    </Select>
                  </Label>
                ) : null}
                <div className="space-y-2 rounded border p-2">
                  <span className="text-xs font-medium">Input bindings</span>
                  {(parseSceneData(project.scenes[selected.scene.$ref.id]?.data)?.inputs ?? []).map(
                    (input) => {
                      const binding = selected.inputs.find(
                        (candidate) => candidate.inputId === input.id,
                      );
                      return (
                        <Label key={input.id}>
                          {input.label} ({input.type})
                          <Input
                            value={sceneInputText(binding?.value)}
                            placeholder={input.nullable ? 'null' : input.id}
                            onChange={(event) => {
                              const value = parseSceneInputValue(input, event.target.value);
                              const inputs = selected.inputs.filter(
                                (candidate) => candidate.inputId !== input.id,
                              );
                              if (value !== undefined) inputs.push({ inputId: input.id, value });
                              replaceStep({ ...selected, inputs });
                            }}
                          />
                        </Label>
                      );
                    },
                  )}
                </div>
              </>
            )}
            {selected.type === 'show-text' && (
              <>
                <Label>
                  Text source
                  <Select
                    value={selected.text.source.kind}
                    onValueChange={(kind) =>
                      replaceStep({
                        ...selected,
                        text: {
                          ...selected.text,
                          source:
                            kind === 'inline'
                              ? { kind, text: '' }
                              : kind === 'localized'
                                ? { kind, key: 'text.key' }
                                : { kind: 'lua-expression', source: 'return ""' },
                        },
                      })
                    }
                  >
                    <SelectItem value="inline">Inline</SelectItem>
                    <SelectItem value="localized">Localized</SelectItem>
                    <SelectItem value="lua-expression">Lua string</SelectItem>
                  </Select>
                </Label>
                <Label>
                  Text
                  <Input
                    value={
                      selected.text.source.kind === 'inline'
                        ? selected.text.source.text
                        : selected.text.source.kind === 'localized'
                          ? selected.text.source.key
                          : selected.text.source.source
                    }
                    onChange={(event) =>
                      replaceStep({
                        ...selected,
                        text: {
                          ...selected.text,
                          source:
                            selected.text.source.kind === 'inline'
                              ? { ...selected.text.source, text: event.target.value }
                              : selected.text.source.kind === 'localized'
                                ? { ...selected.text.source, key: event.target.value }
                                : { ...selected.text.source, source: event.target.value },
                        },
                      })
                    }
                  />
                </Label>
                <Label>
                  Markup
                  <Select
                    value={selected.text.markup}
                    onValueChange={(markup) =>
                      replaceStep({
                        ...selected,
                        text: { ...selected.text, markup: markup as typeof selected.text.markup },
                      })
                    }
                  >
                    <SelectItem value="plain">Plain</SelectItem>
                    <SelectItem value="active-text">Active text</SelectItem>
                  </Select>
                </Label>
                <Label>
                  Speaker
                  <Select
                    value={refId(selected.speaker)}
                    onValueChange={(id) => {
                      if (id)
                        replaceStep({
                          ...selected,
                          speaker: id === '__none__' ? null : sceneCharacterRef(id),
                        });
                    }}
                  >
                    <SelectItem value="__none__">None</SelectItem>
                    {Object.entries(project.characters).map(([id, item]) => (
                      <SelectItem key={id} value={id}>
                        {item.label}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
                <Label>
                  Wait
                  <Select
                    value={selected.wait}
                    onValueChange={(wait) =>
                      replaceStep({ ...selected, wait: wait as typeof selected.wait })
                    }
                  >
                    <SelectItem value="input">Input</SelectItem>
                    <SelectItem value="immediate">Immediate</SelectItem>
                  </Select>
                </Label>
              </>
            )}
            {selected.type === 'audio-filter' && (
              <>
                <Label>
                  {t('audioExpectations.declaringOwner')}
                  <Select
                    value={selected.owner}
                    onValueChange={(owner) => {
                      if (owner) replaceStep({ ...selected, owner });
                    }}
                  >
                    <SelectItem value="invocation">{t('audioExpectations.invocation')}</SelectItem>
                    <SelectItem value="active-room">
                      {t('audioExpectations.current-room')}
                    </SelectItem>
                    <SelectItem value="runtime-session">
                      {t('audioExpectations.session')}
                    </SelectItem>
                  </Select>
                </Label>
                <AudioFilterFields
                  value={selected}
                  collection="scenes"
                  recordId={sceneId}
                  pathParts={['events', '@' + selected.id]}
                  rooms={project.rooms}
                  onChange={(fields) => replaceStep({ ...selected, ...fields })}
                  onCommit={(fields) => replaceStageStep({ ...selected, ...fields })}
                />
              </>
            )}
            {selected.type === 'audio-cue' && (
              <>
                <Label>
                  Asset
                  <Select
                    value={refId(selected.asset)}
                    onValueChange={(id) => {
                      if (id)
                        replaceStep({
                          ...selected,
                          asset: id === '__none__' ? null : sceneAssetRef(id),
                        });
                    }}
                  >
                    <SelectItem value="__none__">None</SelectItem>
                    {Object.entries(project.assets).map(([id, item]) => (
                      <SelectItem key={id} value={id}>
                        {item.label}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
                <Label>
                  Purpose
                  <Select
                    value={selected.purpose}
                    onValueChange={(purpose) => {
                      const next = { ...selected, purpose: purpose as typeof selected.purpose };
                      if (purpose !== 'voice') {
                        delete next.duck;
                        delete next.speaker;
                        delete next.speechSync;
                      }
                      replaceStep(next);
                    }}
                  >
                    {['music', 'ambience', 'voice', 'sound-effect', 'ui-sound'].map((value) => (
                      <SelectItem key={value} value={value}>
                        {title(value)}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
                {selected.purpose === 'voice' && (
                  <Label className="flex items-center gap-2">
                    <Switch
                      checked={selected.duck !== false}
                      onCheckedChange={(duck) => {
                        const next = { ...selected, duck: duck ? undefined : false };
                        replaceStep(next);
                      }}
                    />
                    {t('projectSettings.voiceDucking.qualifies')}
                  </Label>
                )}
                <Label>
                  Lifetime
                  <Select
                    value={selected.lifetime}
                    onValueChange={(lifetime) => {
                      const next = { ...selected, lifetime: lifetime as typeof selected.lifetime };
                      if (lifetime !== 'desired-loop') delete next.loopRange;
                      else if (next.spatialBinding?.sampling) {
                        const { sampling: _sampling, ...target } = next.spatialBinding;
                        next.spatialBinding = target;
                      }
                      replaceStep(next);
                    }}
                  >
                    <SelectItem value="desired-loop">Desired loop</SelectItem>
                    <SelectItem value="one-shot">One shot</SelectItem>
                  </Select>
                </Label>
                <Label>
                  Action
                  <Select
                    value={selected.action}
                    onValueChange={(action) => {
                      const next = { ...selected, action: action as typeof selected.action };
                      if (action !== 'play' && action !== 'fade-in') {
                        delete next.startMs;
                        delete next.speaker;
                        delete next.speechSync;
                      }
                      replaceStep(next);
                    }}
                  >
                    {['play', 'stop', 'fade-in', 'fade-out'].map((value) => (
                      <SelectItem key={value} value={value}>
                        {title(value)}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
                {(selected.action === 'play' || selected.action === 'fade-in') && (
                  <Label>
                    {t('audioPlayback.startMs')}
                    <SemanticNumberInput
                      collection="scenes"
                      recordId={sceneId}
                      pathParts={['events', '@' + selected.id, 'startMs']}
                      mode="integer"
                      min="0"
                      max={Number.MAX_SAFE_INTEGER}
                      value={selected.startMs ?? 0}
                      onChange={(event) => {
                        const next = { ...selected, startMs: Number(event.currentTarget.value) };
                        if (next.startMs === 0) {
                          const { startMs: _, ...rest } = next;
                          replaceStep(rest);
                        } else replaceStep(next);
                      }}
                    />
                  </Label>
                )}
                {selected.lifetime === 'desired-loop' && (
                  <AudioLoopRangeFields
                    collection="scenes"
                    recordId={sceneId}
                    pathParts={['events', '@' + selected.id, 'loopRange']}
                    value={selected.loopRange ?? 'inherit'}
                    onChange={(loopRange) => {
                      const { loopRange: _removed, ...rest } = selected;
                      replaceStep(
                        loopRange === null || loopRange === 'inherit'
                          ? rest
                          : { ...rest, loopRange },
                      );
                    }}
                  />
                )}
                {selected.purpose === 'voice' &&
                  (selected.action === 'play' || selected.action === 'fade-in') && (
                    <>
                      <Label>
                        Voice speaker
                        <Select
                          value={refId(selected.speaker ?? null)}
                          onValueChange={(id) => {
                            if (id)
                              replaceStep({
                                ...selected,
                                speaker: id === '__none__' ? null : sceneCharacterRef(id),
                              });
                          }}
                        >
                          <SelectItem value="__none__">Unattributed</SelectItem>
                          {Object.entries(project.characters).map(([id, item]) => (
                            <SelectItem key={id} value={id}>
                              {item.label}
                            </SelectItem>
                          ))}
                        </Select>
                      </Label>
                      <Label className="flex items-center gap-2">
                        <Switch
                          checked={selected.speechSync ?? true}
                          onCheckedChange={(speechSync) =>
                            replaceStep({ ...selected, speechSync: Boolean(speechSync) })
                          }
                        />
                        Drive speech synchronization
                      </Label>
                    </>
                  )}
                <Label>
                  Pause policy
                  <Select
                    value={selected.pausePolicy}
                    onValueChange={(pausePolicy) =>
                      replaceStep({
                        ...selected,
                        pausePolicy: pausePolicy as typeof selected.pausePolicy,
                      })
                    }
                  >
                    <SelectItem value="gameplay">Follow gameplay pause</SelectItem>
                    <SelectItem value="owner">Follow owner policy</SelectItem>
                    <SelectItem value="unscaled">Continue while paused</SelectItem>
                  </Select>
                </Label>
                <Label>
                  Gain
                  <SemanticNumberInput
                    collection="scenes"
                    recordId={sceneId}
                    pathParts={['events', '@' + selected.id, 'gain']}
                    min="0"
                    max="1"
                    step="0.05"
                    value={selected.gain}
                    onChange={(event) =>
                      replaceStep({ ...selected, gain: Number(event.target.value) })
                    }
                  />
                </Label>
                <Label>
                  Stereo pan
                  <SemanticNumberInput
                    collection="scenes"
                    recordId={sceneId}
                    pathParts={['events', '@' + selected.id, 'pan']}
                    min="-1"
                    max="1"
                    step="0.05"
                    value={selected.pan}
                    onChange={(event) =>
                      replaceStep({ ...selected, pan: Number(event.target.value) })
                    }
                  />
                </Label>
                <AudioSpatialBindingFields
                  project={project}
                  collection="scenes"
                  recordId={sceneId}
                  pathParts={['events', '@' + selected.id, 'spatialBinding']}
                  binding={selected.spatialBinding}
                  purpose={selected.purpose}
                  desired={selected.lifetime === 'desired-loop'}
                  sceneActorSlots={sceneActorSlots}
                  onChange={(spatialBinding) => replaceStep({ ...selected, spatialBinding })}
                />
                <Label>
                  Fade (ms)
                  <SemanticNumberInput
                    collection="scenes"
                    recordId={sceneId}
                    pathParts={['events', '@' + selected.id, 'fadeMs']}
                    mode="integer"
                    min="0"
                    value={selected.fadeMs}
                    onChange={(event) =>
                      replaceStep({ ...selected, fadeMs: Number(event.target.value) })
                    }
                  />
                </Label>
                {selected.lifetime === 'desired-loop' ? (
                  <>
                    <Label>
                      Instance ID
                      <Input
                        value={selected.instanceId ?? ''}
                        placeholder="music-main"
                        onChange={(event) =>
                          replaceStep({ ...selected, instanceId: event.target.value || null })
                        }
                      />
                    </Label>
                    <Label>
                      Replacement group
                      <Input
                        value={selected.replacementGroup ?? ''}
                        placeholder="Optional"
                        onChange={(event) =>
                          replaceStep({
                            ...selected,
                            replacementGroup: event.target.value || null,
                          })
                        }
                      />
                    </Label>
                  </>
                ) : (
                  <>
                    <Label>
                      Causality
                      <Select
                        value={selected.causality}
                        onValueChange={(causality) =>
                          replaceStep({
                            ...selected,
                            causality: causality as typeof selected.causality,
                          })
                        }
                      >
                        <SelectItem value="causal">Causal</SelectItem>
                        <SelectItem value="disposable">Disposable</SelectItem>
                      </Select>
                    </Label>
                    <Label>
                      Skip behavior
                      <Select
                        value={selected.skipBehavior}
                        onValueChange={(skipBehavior) =>
                          replaceStep({
                            ...selected,
                            skipBehavior: skipBehavior as typeof selected.skipBehavior,
                          })
                        }
                      >
                        <SelectItem value="suppress">Suppress if not started</SelectItem>
                        <SelectItem value="stop">Stop if started</SelectItem>
                        <SelectItem value="play">Play on skip</SelectItem>
                      </Select>
                    </Label>
                    <Label className="flex items-center gap-2">
                      Synchronized cue
                      <Switch
                        checked={selected.synchronized}
                        onCheckedChange={(synchronized) =>
                          replaceStep({ ...selected, synchronized })
                        }
                      />
                    </Label>
                  </>
                )}
                <Label className="flex items-center gap-2">
                  Wait for completion
                  <Switch
                    checked={selected.waitForCompletion}
                    onCheckedChange={(waitForCompletion) =>
                      replaceStep({ ...selected, waitForCompletion })
                    }
                  />
                </Label>
              </>
            )}
            {selected.type === 'set-variable' && (
              <>
                <Label>
                  Variable
                  <Select
                    value={selected.variable.$ref.id}
                    onValueChange={(id) => {
                      if (id) replaceStep({ ...selected, variable: sceneVariableRef(id) });
                    }}
                  >
                    {Object.entries(project.variables).map(([id, item]) => (
                      <SelectItem key={id} value={id}>
                        {item.label}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
                <Label>
                  Value
                  <Input
                    value={String(selected.value)}
                    onChange={(event) =>
                      replaceStep({ ...selected, value: scalar(event.target.value) })
                    }
                  />
                </Label>
              </>
            )}
            {selected.type === 'gameplay-effect-batch' && (
              <div className="space-y-2">
                <Label>Atomic Gameplay Commands</Label>
                <GameplayCommandListEditor
                  value={selected.operations}
                  project={project}
                  policy={{
                    admittedKinds: sceneGameplayCommandKinds,
                    currentRoom: true,
                  }}
                  onChange={(operations) => replaceStep({ ...selected, operations })}
                />
              </div>
            )}
            {selected.type === 'runtime-world-transaction' && (
              <Label>
                Atomic runtime-world operations
                <JsonOperationsEditor
                  value={selected.operations}
                  onCommit={(operations) =>
                    replaceStep({
                      ...selected,
                      operations: operations as typeof selected.operations,
                    })
                  }
                />
              </Label>
            )}
            {selected.type === 'directed-room-change' && (
              <Label>
                Target Room
                <Select
                  value={selected.room.$ref.id}
                  onValueChange={(id) => id && replaceStep({ ...selected, room: sceneRoomRef(id) })}
                >
                  {Object.entries(project.rooms).map(([id, room]) => (
                    <SelectItem key={id} value={id}>
                      {room.label || id}
                    </SelectItem>
                  ))}
                </Select>
              </Label>
            )}
            {selected.type === 'navigation-attempt' && (
              <>
                <Label>
                  Target Room
                  <Select
                    value={selected.room.$ref.id}
                    onValueChange={(id) =>
                      id && replaceStep({ ...selected, room: sceneRoomRef(id) })
                    }
                  >
                    {Object.entries(project.rooms).map(([id, room]) => (
                      <SelectItem key={id} value={id}>
                        {room.label || id}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
                <Label>
                  Current Room Exit ID
                  <Input
                    value={selected.exitId}
                    onChange={(event) => replaceStep({ ...selected, exitId: event.target.value })}
                  />
                </Label>
              </>
            )}
            {selected.type === 'call-interaction' && (
              <>
                <Label>
                  Verb
                  <Select
                    value={selected.verb.$ref.id}
                    onValueChange={(id) =>
                      id &&
                      replaceStep({
                        ...selected,
                        verb: { $ref: { collection: 'verbs', id } },
                      })
                    }
                  >
                    {Object.entries(project.verbs).map(([id, verb]) => (
                      <SelectItem key={id} value={id}>
                        {verb.label || id}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
                <Label>
                  Typed subject bindings
                  <JsonOperationsEditor
                    value={selected.bindings}
                    onCommit={(bindings) =>
                      replaceStep({ ...selected, bindings: bindings as typeof selected.bindings })
                    }
                  />
                </Label>
              </>
            )}
            {selected.type === 'run-lua' && (
              <>
                <Label>
                  Lua source
                  <textarea
                    className="min-h-32 w-full rounded border bg-background p-2 font-mono text-sm"
                    value={selected.source}
                    onChange={(event) => replaceStep({ ...selected, source: event.target.value })}
                  />
                </Label>
                <Label className="flex items-center gap-2">
                  May yield
                  <Switch
                    checked={selected.mayYield}
                    onCheckedChange={(mayYield) => replaceStep({ ...selected, mayYield })}
                  />
                </Label>
              </>
            )}
            {selected.type === 'wait' && (
              <>
                <Label>
                  Wait kind
                  <Select
                    value={selected.waitKind}
                    onValueChange={(kind) => {
                      const common = {
                        id: selected.id,
                        label: selected.label,
                        type: 'wait' as const,
                        enabled: selected.enabled,
                        condition: selected.condition,
                        timeline: selected.timeline,
                        completionDependencies: selected.completionDependencies,
                        skippable: selected.skippable,
                      };
                      if (kind === 'input') replaceStep({ ...common, waitKind: 'input' });
                      else if (kind === 'condition')
                        replaceStep({
                          ...common,
                          waitKind: 'condition',
                          waitCondition: { kind: 'always' },
                        });
                      else if (kind === 'operation')
                        replaceStep({
                          ...common,
                          waitKind: 'operation',
                          eventId: data.events[0]?.id ?? selected.id,
                        });
                      else if (kind === 'audio')
                        replaceStep({
                          ...common,
                          waitKind: 'audio',
                          eventId: data.events[0]?.id ?? selected.id,
                        });
                      else if (kind === 'layout-signal')
                        replaceStep({
                          ...common,
                          waitKind: 'layout-signal',
                          owner: 'invocation',
                          slot: 'custom',
                          signalId: 'signal',
                        });
                      else if (kind === 'playback') {
                        const videoTarget = cinematicPlaybackTargets(data, selected.id).at(-1);
                        replaceStep({
                          ...common,
                          waitKind: 'playback',
                          target: videoTarget
                            ? { kind: 'video-event', eventId: videoTarget.id }
                            : {
                                kind: 'stage',
                                owner: 'active-room',
                                target: {
                                  slotId: 'default',
                                  address: { compositionInstances: [], terminal: ['node'] },
                                },
                              },
                          wait: { kind: 'completion', skippable: true },
                        });
                      } else replaceStep({ ...common, waitKind: 'duration', durationMs: 1000 });
                    }}
                  >
                    <SelectItem value="duration">Duration</SelectItem>
                    <SelectItem value="input">Input</SelectItem>
                    <SelectItem value="condition">Condition</SelectItem>
                    <SelectItem value="operation">Presentation Operation</SelectItem>
                    <SelectItem value="audio">Audio Operation</SelectItem>
                    <SelectItem value="layout-signal">Layout Signal</SelectItem>
                    <SelectItem value="playback">Playback</SelectItem>
                  </Select>
                </Label>
                {selected.waitKind === 'duration' && (
                  <Label>
                    Duration (ms)
                    <SemanticNumberInput
                      collection="scenes"
                      recordId={sceneId}
                      pathParts={['events', '@' + selected.id, 'durationMs']}
                      mode="integer"
                      min="0"
                      value={selected.durationMs}
                      onChange={(event) =>
                        replaceStep({ ...selected, durationMs: Number(event.target.value) })
                      }
                    />
                  </Label>
                )}
                {selected.waitKind === 'condition' &&
                  conditionEditor(selected.waitCondition, (waitCondition) =>
                    waitCondition ? replaceStep({ ...selected, waitCondition }) : undefined,
                  )}
                {(selected.waitKind === 'operation' || selected.waitKind === 'audio') && (
                  <Label>
                    Event
                    <Select
                      value={selected.eventId}
                      onValueChange={(eventId) => {
                        if (eventId) replaceStep({ ...selected, eventId });
                      }}
                    >
                      {data.events
                        .filter((step) => step.id !== selected.id)
                        .map((step) => (
                          <SelectItem key={step.id} value={step.id}>
                            {step.label}
                          </SelectItem>
                        ))}
                    </Select>
                  </Label>
                )}
                {selected.waitKind === 'playback' && (
                  <>
                    <Label>
                      Playback target type
                      <Select
                        value={selected.target.kind}
                        onValueChange={(kind) => {
                          if (kind === 'video-event') {
                            const videoTarget = cinematicPlaybackTargets(data, selected.id).at(-1);
                            replaceStep({
                              ...selected,
                              target: {
                                kind: 'video-event',
                                eventId: videoTarget?.id ?? 'play-video',
                              },
                            });
                          } else if (kind === 'stage') {
                            replaceStep({
                              ...selected,
                              target: {
                                kind: 'stage',
                                owner: 'active-room',
                                target: {
                                  slotId: 'default',
                                  address: { compositionInstances: [], terminal: ['node'] },
                                },
                              },
                            });
                          }
                        }}
                      >
                        <SelectItem value="video-event">Play Video Event</SelectItem>
                        <SelectItem value="stage">Stage Occurrence</SelectItem>
                      </Select>
                    </Label>
                    {selected.target.kind === 'video-event' && (
                      <Label>
                        Play Video target
                        <Select
                          value={selected.target.eventId}
                          onValueChange={(eventId) => {
                            if (eventId)
                              replaceStep({
                                ...selected,
                                target: { kind: 'video-event', eventId },
                              });
                          }}
                        >
                          {!cinematicPlaybackTargets(data, selected.id).some(
                            (candidate) =>
                              selected.target.kind === 'video-event' &&
                              candidate.id === selected.target.eventId,
                          ) && (
                            <SelectItem value={selected.target.eventId} disabled>
                              {selected.target.eventId} (unavailable)
                            </SelectItem>
                          )}
                          {cinematicPlaybackTargets(data, selected.id).map((candidate) => (
                            <SelectItem key={candidate.id} value={candidate.id}>
                              {candidate.label} ({candidate.id})
                            </SelectItem>
                          ))}
                        </Select>
                      </Label>
                    )}
                    <Label>
                      Playback wait condition
                      <Select
                        value={selected.wait.kind}
                        onValueChange={(value) => {
                          if (value === 'completion')
                            replaceStep({
                              ...selected,
                              wait: { kind: 'completion', skippable: selected.wait.skippable },
                            });
                          else if (value === 'loop')
                            replaceStep({
                              ...selected,
                              wait: { kind: 'loop', skippable: selected.wait.skippable },
                            });
                          else if (value === 'position')
                            replaceStep({
                              ...selected,
                              wait: {
                                kind: 'position',
                                timeMs: 0,
                                skippable: selected.wait.skippable,
                              },
                            });
                          else if (value === 'marker')
                            replaceStep({
                              ...selected,
                              wait: {
                                kind: 'marker',
                                marker: '',
                                skippable: selected.wait.skippable,
                              },
                            });
                        }}
                      >
                        <SelectItem value="completion">Wait for Completion</SelectItem>
                        <SelectItem value="loop">Wait for Loop</SelectItem>
                        <SelectItem value="position">Wait for Position</SelectItem>
                        <SelectItem value="marker">Wait for Marker</SelectItem>
                      </Select>
                    </Label>
                    {selected.wait.kind === 'position' && (
                      <Label>
                        Wait Position (ms)
                        <SemanticNumberInput
                          collection="scenes"
                          recordId={sceneId}
                          pathParts={['events', '@' + selected.id, 'wait', 'timeMs']}
                          value={selected.wait.timeMs}
                          min={0}
                          mode="decimal"
                          onChange={(event) =>
                            replaceStep({
                              ...selected,
                              wait: {
                                ...selected.wait,
                                kind: 'position',
                                timeMs: Number(event.target.value),
                              },
                            })
                          }
                        />
                      </Label>
                    )}
                    {selected.wait.kind === 'marker' && (
                      <Label>
                        Wait Marker
                        <Input
                          value={selected.wait.marker}
                          placeholder="Marker ID"
                          onChange={(event) =>
                            replaceStep({
                              ...selected,
                              wait: {
                                ...selected.wait,
                                kind: 'marker',
                                marker: event.target.value,
                              },
                            })
                          }
                        />
                      </Label>
                    )}
                  </>
                )}
                {selected.waitKind === 'layout-signal' && (
                  <>
                    <Label>
                      Mount ownership
                      <Select
                        value={selected.owner}
                        onValueChange={(owner) =>
                          replaceStep({ ...selected, owner: owner as typeof selected.owner })
                        }
                      >
                        <SelectItem value="invocation">Scene Invocation</SelectItem>
                        <SelectItem value="active-room">Active Room</SelectItem>
                        <SelectItem value="runtime-session">Runtime Session</SelectItem>
                      </Select>
                    </Label>
                    <Label>
                      Mount slot
                      <Select
                        value={selected.slot}
                        onValueChange={(slot) =>
                          replaceStep({ ...selected, slot: slot as typeof selected.slot })
                        }
                      >
                        <SelectItem value="hud">HUD</SelectItem>
                        <SelectItem value="dialogue-box">Dialogue Box</SelectItem>
                        <SelectItem value="overlay">Overlay</SelectItem>
                        <SelectItem value="custom">Custom</SelectItem>
                      </Select>
                    </Label>
                    <Label>
                      Signal ID
                      <Input
                        value={selected.signalId}
                        onChange={(event) =>
                          replaceStep({ ...selected, signalId: event.target.value })
                        }
                      />
                    </Label>
                  </>
                )}
              </>
            )}
            {selected.type === 'conditional-branch' && (
              <>
                <Label>
                  Fallback step
                  <Select
                    value={selected.fallbackStepId}
                    onValueChange={(fallbackStepId) => {
                      if (fallbackStepId) replaceStep({ ...selected, fallbackStepId });
                    }}
                  >
                    {data.events.map((step) => (
                      <SelectItem key={step.id} value={step.id}>
                        {step.label}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
                <Button
                  variant="outline"
                  onClick={() =>
                    replaceStep({
                      ...selected,
                      branches: [
                        ...selected.branches,
                        {
                          id: uniqueNestedId(
                            selected.branches.map((branch) => branch.id),
                            'branch',
                          ),
                          condition: { kind: 'always' },
                          targetStepId: data.events[0]!.id,
                        },
                      ],
                    })
                  }
                >
                  Add branch
                </Button>
                {selected.branches.map((branch, index) => (
                  <div key={branch.id} className="space-y-2 rounded border p-2">
                    <Label>
                      Branch ID
                      <Input
                        value={branch.id}
                        onChange={(event) =>
                          replaceStep({
                            ...selected,
                            branches: selected.branches.map((item, itemIndex) =>
                              itemIndex === index ? { ...item, id: event.target.value } : item,
                            ),
                          })
                        }
                      />
                    </Label>
                    {conditionEditor(
                      branch.condition,
                      (condition) =>
                        condition &&
                        replaceStep({
                          ...selected,
                          branches: selected.branches.map((item, itemIndex) =>
                            itemIndex === index ? { ...item, condition } : item,
                          ),
                        }),
                    )}
                    <Label>
                      Target
                      <Select
                        value={branch.targetStepId}
                        onValueChange={(targetStepId) => {
                          if (targetStepId)
                            replaceStep({
                              ...selected,
                              branches: selected.branches.map((item, itemIndex) =>
                                itemIndex === index ? { ...item, targetStepId } : item,
                              ),
                            });
                        }}
                      >
                        {data.events.map((step) => (
                          <SelectItem key={step.id} value={step.id}>
                            {step.label}
                          </SelectItem>
                        ))}
                      </Select>
                    </Label>
                  </div>
                ))}
              </>
            )}
            {selected.type === 'choice' && (
              <>
                <Button
                  variant="outline"
                  onClick={() =>
                    replaceStep({
                      ...selected,
                      options: [
                        ...selected.options,
                        {
                          id: uniqueNestedId(
                            selected.options.map((option) => option.id),
                            'option',
                          ),
                          seenTracking: 'normal',
                          label: {
                            source: { kind: 'inline', text: 'Option' },
                            markup: 'active-text',
                          },
                          effects: [],
                          targetStepId: data.events[0]!.id,
                        },
                      ],
                    })
                  }
                >
                  Add option
                </Button>
                {selected.options.map((option, index) => (
                  <div key={option.id} className="space-y-2 rounded border p-2">
                    <Label>
                      Option ID
                      <Input
                        value={option.id}
                        onChange={(event) =>
                          replaceStep({
                            ...selected,
                            options: selected.options.map((item, itemIndex) =>
                              itemIndex === index ? { ...item, id: event.target.value } : item,
                            ),
                          })
                        }
                      />
                    </Label>
                    <Input
                      value={option.label.source.kind === 'inline' ? option.label.source.text : ''}
                      onChange={(event) =>
                        replaceStep({
                          ...selected,
                          options: selected.options.map((item, itemIndex) =>
                            itemIndex === index
                              ? {
                                  ...item,
                                  label: {
                                    source: { kind: 'inline', text: event.target.value },
                                    markup: item.label.markup,
                                  },
                                }
                              : item,
                          ),
                        })
                      }
                    />
                    <SeenTrackingFields
                      value={option}
                      onChange={(patch) =>
                        replaceStep({
                          ...selected,
                          options: selected.options.map((item, itemIndex) =>
                            itemIndex === index ? { ...item, ...patch } : item,
                          ),
                        })
                      }
                    />
                    {conditionEditor(option.condition, (condition) =>
                      replaceStep({
                        ...selected,
                        options: selected.options.map((item, itemIndex) =>
                          itemIndex === index ? { ...item, condition } : item,
                        ),
                      }),
                    )}
                    <Select
                      value={option.targetStepId}
                      onValueChange={(targetStepId) => {
                        if (targetStepId)
                          replaceStep({
                            ...selected,
                            options: selected.options.map((item, itemIndex) =>
                              itemIndex === index ? { ...item, targetStepId } : item,
                            ),
                          });
                      }}
                    >
                      {data.events.map((step) => (
                        <SelectItem key={step.id} value={step.id}>
                          {step.label}
                        </SelectItem>
                      ))}
                    </Select>
                    <GameplayCommandListEditor
                      value={option.effects}
                      project={project}
                      policy={{
                        admittedKinds: sceneChoiceGameplayCommandKinds,
                        currentRoom: true,
                      }}
                      onChange={(effects) =>
                        replaceStep({
                          ...selected,
                          options: selected.options.map((item, itemIndex) =>
                            itemIndex === index ? { ...item, effects } : item,
                          ),
                        })
                      }
                    />
                  </div>
                ))}
              </>
            )}
            {selected.type === 'set-layout' && (
              <>
                <Label>
                  Layout
                  <Select
                    value={refId(selected.layout)}
                    onValueChange={(id) => {
                      if (id)
                        replaceStep({
                          ...selected,
                          layout: id === '__none__' ? null : sceneLayoutRef(id),
                        });
                    }}
                  >
                    <SelectItem value="__none__">None</SelectItem>
                    {Object.entries(project.layouts).map(([id, item]) => (
                      <SelectItem key={id} value={id}>
                        {item.label}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
                <Label>
                  Action
                  <Select
                    value={selected.action}
                    onValueChange={(action) =>
                      replaceStep({ ...selected, action: action as typeof selected.action })
                    }
                  >
                    {['show', 'hide', 'swap'].map((value) => (
                      <SelectItem key={value} value={value}>
                        {title(value)}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
                <Label>
                  Slot
                  <Select
                    value={selected.slot}
                    onValueChange={(slot) =>
                      replaceStep({ ...selected, slot: slot as typeof selected.slot })
                    }
                  >
                    {['hud', 'dialogue-box', 'overlay', 'custom'].map((value) => (
                      <SelectItem key={value} value={value}>
                        {title(value)}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
                <Label>
                  {t('stageMount.duringModalActivity')}
                  <Select
                    value={selected.duringModalActivity ?? 'hide'}
                    onValueChange={(value) => {
                      const { duringModalActivity: _old, ...rest } = selected;
                      replaceStep(
                        value === 'visible' ? { ...rest, duringModalActivity: 'visible' } : rest,
                      );
                    }}
                  >
                    <SelectItem value="hide">{t('stageMount.hide')}</SelectItem>
                    <SelectItem value="visible">{t('stageMount.displayOnly')}</SelectItem>
                  </Select>
                </Label>
                {selected.action !== 'hide' &&
                  selected.slot !== 'overlay' &&
                  (() => {
                    const layoutId = refId(selected.layout);
                    const targetLayout =
                      layoutId !== '__none__' ? project.layouts[layoutId] : undefined;
                    const declaredPorts = Object.keys(targetLayout?.data.contract.feeds ?? {});
                    const currentFeeds = selected.feeds ?? [];
                    const portNames = Array.from(
                      new Set([...declaredPorts, ...currentFeeds.map((entry) => entry.port)]),
                    );
                    if (portNames.length === 0) return null;
                    const continuousStages = Object.values(project.stages).filter(
                      (stage) => stage.data.continuity === 'continuous',
                    );
                    const updateFeed = (
                      port: string,
                      next: NonNullable<typeof selected.feeds>[number] | null,
                    ) => {
                      const filtered = currentFeeds.filter((entry) => entry.port !== port);
                      const updated = next ? [...filtered, next] : filtered;
                      const { feeds: _old, ...rest } = selected;
                      replaceStep(updated.length > 0 ? { ...rest, feeds: updated } : rest);
                    };
                    return (
                      <div className="space-y-2 rounded border border-border/60 p-2">
                        <div className="text-xs font-medium">{t('stageMount.cameraFeeds')}</div>
                        {portNames.map((port) => {
                          const binding = currentFeeds.find((entry) => entry.port === port);
                          const isDeclared = declaredPorts.includes(port);
                          const continuousStage =
                            binding?.mount.owner === 'continuous'
                              ? project.stages[binding.mount.stage.$ref.id]
                              : undefined;
                          const stageSurfaces = (continuousStage?.data.outputs ?? [])
                            .filter((output) => output.target.kind === 'surface')
                            .map((output) =>
                              output.target.kind === 'surface' ? output.target.surface : '',
                            )
                            .filter((name) => name.length > 0);
                          const missingProducer =
                            binding?.mount.owner === 'continuous' &&
                            (!continuousStage ||
                              continuousStage.data.continuity !== 'continuous' ||
                              !stageSurfaces.includes(binding.surface));
                          return (
                            <div key={port} className="space-y-1.5 text-xs">
                              <div className="flex items-center justify-between gap-2">
                                <span className="font-mono">
                                  {t('stageMount.feedPort', { port })}
                                </span>
                                {binding ? (
                                  <Button
                                    type="button"
                                    size="sm"
                                    variant="outline"
                                    onClick={() => updateFeed(port, null)}
                                  >
                                    {t('stageMount.feedRemove')}
                                  </Button>
                                ) : (
                                  <Button
                                    type="button"
                                    size="sm"
                                    variant="outline"
                                    onClick={() => {
                                      const defaultStage = continuousStages[0];
                                      const defaultSurface = (
                                        defaultStage?.data.outputs ?? []
                                      ).find((output) => output.target.kind === 'surface');
                                      updateFeed(port, {
                                        port,
                                        mount:
                                          defaultStage && defaultSurface?.target.kind === 'surface'
                                            ? {
                                                owner: 'continuous',
                                                stage: {
                                                  $ref: {
                                                    collection: 'stages',
                                                    id: defaultStage.id,
                                                  },
                                                },
                                              }
                                            : { owner: 'active-room', slotId: 'main' },
                                        surface:
                                          defaultSurface?.target.kind === 'surface'
                                            ? defaultSurface.target.surface
                                            : 'feed',
                                      });
                                    }}
                                  >
                                    {t('stageMount.feedBind')}
                                  </Button>
                                )}
                              </div>
                              {!isDeclared && (
                                <div className="text-destructive">
                                  {t('stageMount.feedUndeclaredPort')}
                                </div>
                              )}
                              {binding && (
                                <div className="grid gap-1.5">
                                  <Select
                                    value={binding.mount.owner}
                                    onValueChange={(owner) => {
                                      if (owner === 'continuous') {
                                        const firstStage = continuousStages[0];
                                        if (!firstStage) return;
                                        const firstSurface = (firstStage.data.outputs ?? []).find(
                                          (output) => output.target.kind === 'surface',
                                        );
                                        updateFeed(port, {
                                          port,
                                          mount: {
                                            owner: 'continuous',
                                            stage: {
                                              $ref: { collection: 'stages', id: firstStage.id },
                                            },
                                          },
                                          surface:
                                            firstSurface?.target.kind === 'surface'
                                              ? firstSurface.target.surface
                                              : binding.surface,
                                        });
                                      } else {
                                        updateFeed(port, {
                                          port,
                                          mount: {
                                            owner: owner as
                                              | 'invocation'
                                              | 'active-room'
                                              | 'runtime-session',
                                            slotId:
                                              binding.mount.owner === 'continuous'
                                                ? 'main'
                                                : binding.mount.slotId,
                                          },
                                          surface: binding.surface,
                                        });
                                      }
                                    }}
                                  >
                                    <SelectItem value="invocation">
                                      {t('stageMount.invocation')}
                                    </SelectItem>
                                    <SelectItem value="active-room">
                                      {t('stageMount.room')}
                                    </SelectItem>
                                    <SelectItem value="runtime-session">
                                      {t('stageMount.session')}
                                    </SelectItem>
                                    {continuousStages.length > 0 && (
                                      <SelectItem value="continuous">
                                        {t('stageMount.continuous')}
                                      </SelectItem>
                                    )}
                                  </Select>
                                  {binding.mount.owner === 'continuous' ? (
                                    <>
                                      <Select
                                        value={binding.mount.stage.$ref.id}
                                        onValueChange={(stageId) => {
                                          if (!stageId) return;
                                          const stageRecord = project.stages[stageId];
                                          const firstSurface = (
                                            stageRecord?.data.outputs ?? []
                                          ).find((output) => output.target.kind === 'surface');
                                          updateFeed(port, {
                                            port,
                                            mount: {
                                              owner: 'continuous',
                                              stage: {
                                                $ref: { collection: 'stages', id: stageId },
                                              },
                                            },
                                            surface:
                                              firstSurface?.target.kind === 'surface'
                                                ? firstSurface.target.surface
                                                : binding.surface,
                                          });
                                        }}
                                      >
                                        {continuousStages.map((stage) => (
                                          <SelectItem key={stage.id} value={stage.id}>
                                            {stage.label}
                                          </SelectItem>
                                        ))}
                                      </Select>
                                      {stageSurfaces.length > 0 ? (
                                        <Select
                                          value={binding.surface}
                                          onValueChange={(surface) => {
                                            if (surface) updateFeed(port, { ...binding, surface });
                                          }}
                                        >
                                          {stageSurfaces.map((name) => (
                                            <SelectItem key={name} value={name}>
                                              {name}
                                            </SelectItem>
                                          ))}
                                        </Select>
                                      ) : (
                                        <Input
                                          aria-label={t('stageMount.feedSurface')}
                                          value={binding.surface}
                                          onChange={(event) =>
                                            updateFeed(port, {
                                              ...binding,
                                              surface: event.target.value,
                                            })
                                          }
                                        />
                                      )}
                                    </>
                                  ) : (
                                    <>
                                      <Input
                                        aria-label={t('stageMount.slot')}
                                        value={binding.mount.slotId}
                                        onChange={(event) =>
                                          updateFeed(port, {
                                            ...binding,
                                            mount: {
                                              owner: binding.mount.owner as
                                                | 'invocation'
                                                | 'active-room'
                                                | 'runtime-session',
                                              slotId: event.target.value,
                                            },
                                          })
                                        }
                                      />
                                      <Input
                                        aria-label={t('stageMount.feedSurface')}
                                        value={binding.surface}
                                        onChange={(event) =>
                                          updateFeed(port, {
                                            ...binding,
                                            surface: event.target.value,
                                          })
                                        }
                                      />
                                    </>
                                  )}
                                  {missingProducer && (
                                    <div className="text-destructive">
                                      {t('stageMount.feedMissingProducer')}
                                    </div>
                                  )}
                                </div>
                              )}
                            </div>
                          );
                        })}
                      </div>
                    );
                  })()}
                <Label>
                  Transition
                  <Select
                    value={selected.transition}
                    onValueChange={(value) => {
                      const transition = value as typeof selected.transition;
                      replaceStep({
                        ...selected,
                        transition,
                        durationMs: transition === 'fade' ? Math.max(selected.durationMs, 250) : 0,
                        waitForCompletion: transition === 'fade' && selected.waitForCompletion,
                      });
                    }}
                  >
                    <SelectItem value="none">None</SelectItem>
                    <SelectItem value="fade">Fade</SelectItem>
                  </Select>
                </Label>
                <Label>
                  Duration (ms)
                  <SemanticNumberInput
                    disabled={selected.transition === 'none'}
                    collection="scenes"
                    recordId={sceneId}
                    pathParts={['events', '@' + selected.id, 'durationMs']}
                    mode="integer"
                    min="0"
                    value={selected.durationMs}
                    onChange={(event) =>
                      replaceStep({ ...selected, durationMs: Number(event.target.value) })
                    }
                  />
                </Label>
                <Label className="flex items-center gap-2">
                  Wait for completion
                  <Switch
                    disabled={selected.transition === 'none'}
                    checked={selected.waitForCompletion}
                    onCheckedChange={(waitForCompletion) =>
                      replaceStep({ ...selected, waitForCompletion })
                    }
                  />
                </Label>
                <Label className="flex items-center gap-2">
                  Skippable
                  <Switch
                    disabled={selected.transition === 'none'}
                    checked={selected.skippable}
                    onCheckedChange={(skippable) => replaceStep({ ...selected, skippable })}
                  />
                </Label>
              </>
            )}
            {selected.type === 'material-parameter' &&
              (() => {
                const targetKey =
                  selected.target.kind === 'background'
                    ? 'background'
                    : selected.target.kind === 'actor'
                      ? `actor:${selected.target.slotId}:${selected.target.layerId}`
                      : selected.target.kind === 'layout'
                        ? `layout:${selected.target.slot}`
                        : `postprocess:${selected.target.instanceId}`;
                const allowedRoles =
                  selected.target.kind === 'layout'
                    ? new Set(['rmlui-decorator'])
                    : selected.target.kind === 'postprocess'
                      ? new Set(['postprocess'])
                      : new Set(['engine-2d']);
                const materialIds = Object.keys(project.materials).filter((id) => {
                  const role = resolveMaterialData(project, id).data?.role;
                  return role ? allowedRoles.has(role) : false;
                });
                const uniforms = materialUniforms(
                  project,
                  selected.material.$ref.id,
                  materialInterfaces[selected.material.$ref.id],
                );
                const uniform = uniforms.find((item) => item.name === selected.parameter);
                const tweenable = uniform ? !['bool', 'int'].includes(uniform.type) : false;
                return (
                  <>
                    <Label>
                      Target
                      <Select
                        value={targetKey}
                        onValueChange={(value) => {
                          if (!value) return;
                          let target: typeof selected.target;
                          if (value === 'background') target = { kind: 'background' };
                          else if (value.startsWith('actor:')) {
                            const [, slotId = '', layerId = 'body'] = value.split(':');
                            target = {
                              kind: 'actor',
                              slotId,
                              layerId,
                            };
                          } else if (value.startsWith('layout:')) {
                            const [, slot = 'overlay'] = value.split(':');
                            target = {
                              kind: 'layout',
                              slot: slot as Extract<
                                typeof selected.target,
                                { kind: 'layout' }
                              >['slot'],
                            };
                          } else {
                            target = {
                              kind: 'postprocess',
                              instanceId: value.slice('postprocess:'.length),
                            };
                          }
                          const roles =
                            target.kind === 'layout'
                              ? new Set(['rmlui-decorator'])
                              : target.kind === 'postprocess'
                                ? new Set(['postprocess'])
                                : new Set(['engine-2d']);
                          const nextMaterial = Object.keys(project.materials).find((id) => {
                            const role = resolveMaterialData(project, id).data?.role;
                            return role ? roles.has(role) : false;
                          });
                          if (!nextMaterial) {
                            replaceStep({ ...selected, target });
                            return;
                          }
                          const nextUniform = materialUniforms(
                            project,
                            nextMaterial,
                            materialInterfaces[nextMaterial],
                          )[0];
                          replaceStep({
                            ...selected,
                            target,
                            material: sceneMaterialRef(nextMaterial),
                            parameter: nextUniform?.name ?? selected.parameter,
                            value: nextUniform ? defaultUniformValue(nextUniform) : selected.value,
                            transition:
                              nextUniform && ['bool', 'int'].includes(nextUniform.type)
                                ? 'none'
                                : selected.transition,
                            durationMs:
                              nextUniform && ['bool', 'int'].includes(nextUniform.type)
                                ? 0
                                : selected.durationMs,
                            waitForCompletion:
                              nextUniform && ['bool', 'int'].includes(nextUniform.type)
                                ? false
                                : selected.waitForCompletion,
                          });
                        }}
                      >
                        <SelectItem value="background">Background</SelectItem>
                        {sceneActorSlots.map((slotId) => (
                          <SelectItem key={`${slotId}-body`} value={`actor:${slotId}:body`}>
                            Actor {slotId} / body
                          </SelectItem>
                        ))}
                        {(['hud', 'dialogue-box', 'overlay', 'custom'] as const).map((slot) => (
                          <SelectItem key={slot} value={`layout:${slot}`}>
                            Layout / {title(slot)}
                          </SelectItem>
                        ))}
                        {data.events
                          .filter((step) => step.type === 'postprocess-effect')
                          .map((step) => (
                            <SelectItem
                              key={step.instanceId}
                              value={`postprocess:${step.instanceId}`}
                            >
                              Postprocess / {step.instanceId}
                            </SelectItem>
                          ))}
                      </Select>
                    </Label>
                    <Label>
                      Material
                      <Select
                        value={selected.material.$ref.id}
                        onValueChange={(materialId) => {
                          if (!materialId) return;
                          const nextUniform = materialUniforms(
                            project,
                            materialId,
                            materialInterfaces[materialId],
                          )[0];
                          replaceStep({
                            ...selected,
                            material: sceneMaterialRef(materialId),
                            parameter: nextUniform?.name ?? selected.parameter,
                            value: nextUniform ? defaultUniformValue(nextUniform) : selected.value,
                            transition:
                              nextUniform && ['bool', 'int'].includes(nextUniform.type)
                                ? 'none'
                                : selected.transition,
                            durationMs:
                              nextUniform && ['bool', 'int'].includes(nextUniform.type)
                                ? 0
                                : selected.durationMs,
                            waitForCompletion:
                              nextUniform && ['bool', 'int'].includes(nextUniform.type)
                                ? false
                                : selected.waitForCompletion,
                          });
                        }}
                      >
                        {materialIds.map((id) => (
                          <SelectItem key={id} value={id}>
                            {project.materials[id]?.label ?? id}
                          </SelectItem>
                        ))}
                      </Select>
                    </Label>
                    <Label>
                      Parameter
                      <Select
                        value={selected.parameter}
                        onValueChange={(parameter) => {
                          if (!parameter) return;
                          const nextUniform = uniforms.find((item) => item.name === parameter);
                          replaceStep({
                            ...selected,
                            parameter,
                            value: defaultUniformValue(nextUniform),
                            transition:
                              nextUniform && ['bool', 'int'].includes(nextUniform.type)
                                ? 'none'
                                : selected.transition,
                            durationMs:
                              nextUniform && ['bool', 'int'].includes(nextUniform.type)
                                ? 0
                                : selected.durationMs,
                            waitForCompletion:
                              nextUniform && ['bool', 'int'].includes(nextUniform.type)
                                ? false
                                : selected.waitForCompletion,
                          });
                        }}
                      >
                        {uniforms.map((item) => (
                          <SelectItem key={item.name} value={item.name}>
                            {item.label ?? item.name} ({item.type})
                          </SelectItem>
                        ))}
                      </Select>
                    </Label>
                    <Label>
                      Value
                      {uniform?.type === 'bool' ? (
                        <Select
                          value={selected.value === true ? 'true' : 'false'}
                          onValueChange={(value) =>
                            replaceStep({ ...selected, value: value === 'true' })
                          }
                        >
                          <SelectItem value="false">False</SelectItem>
                          <SelectItem value="true">True</SelectItem>
                        </Select>
                      ) : (
                        <Input
                          value={uniformValueText(selected.value)}
                          onChange={(event) => {
                            const value = parseUniformValue(event.target.value, uniform);
                            if (value !== null) replaceStep({ ...selected, value });
                          }}
                        />
                      )}
                    </Label>
                    <Label>
                      Transition
                      <Select
                        value={selected.transition}
                        onValueChange={(value) => {
                          const transition = value === 'tween' && tweenable ? 'tween' : 'none';
                          replaceStep({
                            ...selected,
                            transition,
                            durationMs:
                              transition === 'tween' ? Math.max(1, selected.durationMs || 250) : 0,
                            waitForCompletion:
                              transition === 'tween' ? selected.waitForCompletion : false,
                          });
                        }}
                      >
                        <SelectItem value="none">Immediate</SelectItem>
                        <SelectItem value="tween" disabled={!tweenable}>
                          Tween
                        </SelectItem>
                      </Select>
                    </Label>
                    {selected.transition === 'tween' && (
                      <>
                        <Label>
                          Duration (ms)
                          <SemanticNumberInput
                            collection="scenes"
                            recordId={sceneId}
                            pathParts={['events', '@' + selected.id, 'durationMs']}
                            mode="integer"
                            min="1"
                            value={selected.durationMs}
                            onChange={(event) =>
                              replaceStep({ ...selected, durationMs: Number(event.target.value) })
                            }
                          />
                        </Label>
                        <Label>
                          Easing
                          <Select
                            value={selected.easing}
                            onValueChange={(easing) =>
                              replaceStep({ ...selected, easing: easing as typeof selected.easing })
                            }
                          >
                            {['linear', 'ease-in', 'ease-out', 'ease-in-out'].map((value) => (
                              <SelectItem key={value} value={value}>
                                {title(value)}
                              </SelectItem>
                            ))}
                          </Select>
                        </Label>
                        <Label className="flex items-center gap-2">
                          Wait for completion
                          <Switch
                            checked={selected.waitForCompletion}
                            onCheckedChange={(waitForCompletion) =>
                              replaceStep({ ...selected, waitForCompletion })
                            }
                          />
                        </Label>
                        <Label className="flex items-center gap-2">
                          Skippable
                          <Switch
                            checked={selected.skippable}
                            onCheckedChange={(skippable) => replaceStep({ ...selected, skippable })}
                          />
                        </Label>
                      </>
                    )}
                    <Label>
                      Material clock
                      <Select
                        value={selected.clock}
                        onValueChange={(clock) =>
                          replaceStep({ ...selected, clock: clock as typeof selected.clock })
                        }
                      >
                        <SelectItem value="gameplay">Gameplay</SelectItem>
                        <SelectItem value="unscaled-presentation">Unscaled Presentation</SelectItem>
                      </Select>
                    </Label>
                  </>
                );
              })()}
            {selected.type === 'postprocess-effect' &&
              (() => {
                const postprocessMaterials = Object.keys(project.materials).filter(
                  (id) => resolveMaterialData(project, id).data?.role === 'postprocess',
                );
                return (
                  <>
                    <Label>
                      Action
                      <Select
                        value={selected.action}
                        onValueChange={(value) => {
                          const action = value === 'upsert' ? 'upsert' : 'remove';
                          if (action === 'remove') {
                            replaceStep({ ...selected, action, materialApplication: null });
                            return;
                          }
                          const nextMaterial =
                            selected.materialApplication?.material.$ref.id ??
                            postprocessMaterials[0] ??
                            '';
                          replaceStep({
                            ...selected,
                            action,
                            materialApplication: nextMaterial
                              ? (selected.materialApplication ??
                                emptyMaterialApplication(nextMaterial))
                              : null,
                          });
                        }}
                      >
                        <SelectItem value="upsert">Add / Update</SelectItem>
                        <SelectItem value="remove">Remove</SelectItem>
                      </Select>
                    </Label>
                    <Label>
                      Stable effect ID
                      <Input
                        value={selected.instanceId}
                        onChange={(event) =>
                          replaceStep({ ...selected, instanceId: event.target.value })
                        }
                      />
                    </Label>
                    {selected.action === 'upsert' && (
                      <>
                        <MaterialApplicationEditor
                          project={project}
                          value={selected.materialApplication}
                          expectedRole="postprocess"
                          allowClear={false}
                          ariaLabel="Postprocess Material"
                          onChange={(materialApplication) =>
                            replaceStep({ ...selected, materialApplication })
                          }
                        />
                        <Label>
                          Scope
                          <Select
                            value={selected.scope}
                            onValueChange={(scope) =>
                              replaceStep({
                                ...selected,
                                scope:
                                  scope === 'full-game-viewport' ? 'full-game-viewport' : 'world',
                              })
                            }
                          >
                            <SelectItem value="world">World</SelectItem>
                            <SelectItem value="full-game-viewport">Full Game Viewport</SelectItem>
                          </Select>
                        </Label>
                        <Label>
                          Order
                          <SemanticNumberInput
                            collection="scenes"
                            recordId={sceneId}
                            pathParts={['events', '@' + selected.id, 'order']}
                            mode="integer"
                            value={selected.order}
                            onChange={(event) =>
                              replaceStep({ ...selected, order: Number(event.target.value) })
                            }
                          />
                        </Label>
                        <Label>
                          Material clock
                          <Select
                            value={selected.clock}
                            onValueChange={(clock) =>
                              replaceStep({ ...selected, clock: clock as typeof selected.clock })
                            }
                          >
                            <SelectItem value="gameplay">Gameplay</SelectItem>
                            <SelectItem value="unscaled-presentation">
                              Unscaled Presentation
                            </SelectItem>
                          </Select>
                        </Label>
                      </>
                    )}
                  </>
                );
              })()}
            {selected.type === 'transition-group' && (
              <>
                <Label>
                  Transition
                  <Select
                    value={selected.transitionKind}
                    onValueChange={(transitionKind) =>
                      replaceStep({
                        ...selected,
                        transitionKind: transitionKind as typeof selected.transitionKind,
                      })
                    }
                  >
                    {['fade', 'cut', 'dissolve'].map((value) => (
                      <SelectItem key={value} value={value}>
                        {title(value)}
                      </SelectItem>
                    ))}
                  </Select>
                </Label>
                <Label>
                  Duration (ms)
                  <SemanticNumberInput
                    collection="scenes"
                    recordId={sceneId}
                    pathParts={['events', '@' + selected.id, 'durationMs']}
                    mode="integer"
                    min="0"
                    value={selected.durationMs}
                    onChange={(event) =>
                      replaceStep({ ...selected, durationMs: Number(event.target.value) })
                    }
                  />
                </Label>
                <Label>
                  Fade color
                  <Input
                    disabled={selected.transitionKind !== 'fade'}
                    value={selected.color ?? ''}
                    onChange={(event) =>
                      replaceStep({ ...selected, color: event.target.value || null })
                    }
                  />
                </Label>
                <Label className="flex items-center gap-2">
                  Wait for completion
                  <Switch
                    disabled={selected.transitionKind === 'cut'}
                    checked={selected.waitForCompletion}
                    onCheckedChange={(waitForCompletion) =>
                      replaceStep({ ...selected, waitForCompletion })
                    }
                  />
                </Label>
                <Label className="flex items-center gap-2">
                  Skippable
                  <Switch
                    checked={selected.skippable}
                    onCheckedChange={(skippable) => replaceStep({ ...selected, skippable })}
                  />
                </Label>
                <div className="space-y-2 rounded border p-2">
                  <div className="flex flex-wrap gap-2">
                    <Button
                      size="sm"
                      variant="outline"
                      onClick={() =>
                        replaceStep({
                          ...selected,
                          children: [
                            ...selected.children,
                            {
                              id: uniqueNestedId(
                                selected.children.map((child) => child.id),
                                'background',
                              ),
                              type: 'set-background',
                              asset: null,
                              materialApplication: null,
                              color: '#0f172a',
                              fit: 'cover',
                            },
                          ],
                        })
                      }
                    >
                      Add background
                    </Button>
                    <Button
                      size="sm"
                      variant="outline"
                      onClick={() =>
                        replaceStep({
                          ...selected,
                          children: [
                            ...selected.children,
                            {
                              id: uniqueNestedId(
                                selected.children.map((child) => child.id),
                                'clear-background',
                              ),
                              type: 'clear-background',
                            },
                          ],
                        })
                      }
                    >
                      Clear background
                    </Button>
                    <Button
                      size="sm"
                      variant="outline"
                      disabled={Object.keys(project.characters).length === 0}
                      onClick={() => {
                        const characterId = Object.keys(project.characters)[0];
                        if (!characterId) return;
                        replaceStep({
                          ...selected,
                          children: [
                            ...selected.children,
                            {
                              id: uniqueNestedId(
                                selected.children.map((child) => child.id),
                                'actor',
                              ),
                              type: 'actor-cue',
                              slotId: 'actor',
                              character: sceneCharacterRef(characterId),
                              action: 'show',
                              poseId: null,
                              expressionId: null,
                              position: 'center',
                              offset: { x: 0, y: 0 },
                              scale: 1,
                            },
                          ],
                        });
                      }}
                    >
                      Add actor
                    </Button>
                    <Button
                      size="sm"
                      variant="outline"
                      onClick={() =>
                        replaceStep({
                          ...selected,
                          children: [
                            ...selected.children,
                            {
                              id: uniqueNestedId(
                                selected.children.map((child) => child.id),
                                'layout',
                              ),
                              type: 'set-layout',
                              layout: null,
                              action: 'hide',
                              slot: 'overlay',
                            },
                          ],
                        })
                      }
                    >
                      Add Layout
                    </Button>
                  </div>
                  {selected.children.map((child, childIndex) => {
                    const updateChild = (next: SceneTransitionGroupChildData) =>
                      replaceStep({
                        ...selected,
                        children: selected.children.map((item, index) =>
                          index === childIndex ? next : item,
                        ),
                      });
                    return (
                      <div key={child.id} className="space-y-2 rounded border p-2">
                        <div className="flex items-center gap-2">
                          <Badge variant="outline">{title(child.type)}</Badge>
                          <Button
                            size="sm"
                            variant="ghost"
                            disabled={selected.children.length === 1}
                            onClick={() =>
                              replaceStep({
                                ...selected,
                                children: selected.children.filter(
                                  (_, index) => index !== childIndex,
                                ),
                              })
                            }
                          >
                            Remove
                          </Button>
                        </div>
                        <Label>
                          Child ID
                          <Input
                            value={child.id}
                            onChange={(event) =>
                              updateChild({
                                ...child,
                                id: event.target.value,
                              } as SceneTransitionGroupChildData)
                            }
                          />
                        </Label>
                        {child.type === 'set-background' && (
                          <>
                            <Label>
                              Asset
                              <Select
                                value={refId(child.asset)}
                                onValueChange={(id) => {
                                  if (id)
                                    updateChild({
                                      ...child,
                                      asset: id === '__none__' ? null : sceneAssetRef(id),
                                    });
                                }}
                              >
                                <SelectItem value="__none__">None</SelectItem>
                                {Object.entries(project.assets).map(([id, item]) => (
                                  <SelectItem key={id} value={id}>
                                    {item.label}
                                  </SelectItem>
                                ))}
                              </Select>
                            </Label>
                            <div className="space-y-1.5">
                              <Label>Material</Label>
                              <MaterialApplicationEditor
                                project={project}
                                value={child.materialApplication}
                                expectedRole="engine-2d"
                                ariaLabel={`Transition background ${child.id} Material`}
                                overrideLabel="Scene override"
                                onChange={(materialApplication) =>
                                  updateChild({ ...child, materialApplication })
                                }
                              />
                            </div>
                            <Label>
                              Color
                              <Input
                                value={child.color ?? ''}
                                onChange={(event) =>
                                  updateChild({ ...child, color: event.target.value || null })
                                }
                              />
                            </Label>
                            <Label>
                              Fit
                              <Select
                                value={child.fit}
                                onValueChange={(fit) =>
                                  updateChild({ ...child, fit: fit as typeof child.fit })
                                }
                              >
                                {['cover', 'contain', 'stretch', 'center'].map((value) => (
                                  <SelectItem key={value} value={value}>
                                    {title(value)}
                                  </SelectItem>
                                ))}
                              </Select>
                            </Label>
                          </>
                        )}
                        {child.type === 'actor-cue' && (
                          <>
                            <Label>
                              Actor slot
                              <Input
                                value={child.slotId}
                                onChange={(event) =>
                                  updateChild({ ...child, slotId: event.target.value })
                                }
                              />
                            </Label>
                            <Label>
                              Character
                              <Select
                                value={child.character.$ref.id}
                                onValueChange={(id) => {
                                  if (id)
                                    updateChild({ ...child, character: sceneCharacterRef(id) });
                                }}
                              >
                                {Object.entries(project.characters).map(([id, item]) => (
                                  <SelectItem key={id} value={id}>
                                    {item.label}
                                  </SelectItem>
                                ))}
                              </Select>
                            </Label>
                            <Label>
                              Action
                              <Select
                                value={child.action}
                                onValueChange={(action) =>
                                  updateChild({ ...child, action: action as typeof child.action })
                                }
                              >
                                {[
                                  'show',
                                  'hide',
                                  'move',
                                  'profile',
                                  'pose',
                                  'expression',
                                  'appearance',
                                ].map((value) => (
                                  <SelectItem key={value} value={value}>
                                    {title(value)}
                                  </SelectItem>
                                ))}
                              </Select>
                            </Label>
                            <Label>
                              Profile ID
                              <Input
                                value={child.profileId ?? ''}
                                onChange={(event) =>
                                  updateChild({ ...child, profileId: event.target.value || null })
                                }
                              />
                            </Label>
                            <Label>
                              Pose ID
                              <Input
                                value={child.poseId ?? ''}
                                onChange={(event) =>
                                  updateChild({ ...child, poseId: event.target.value || null })
                                }
                              />
                            </Label>
                            <Label>
                              Appearance ID
                              <Input
                                value={child.appearanceId ?? ''}
                                onChange={(event) =>
                                  updateChild({
                                    ...child,
                                    appearanceId: event.target.value || null,
                                  })
                                }
                              />
                            </Label>
                            <Label>
                              Expression ID
                              <Input
                                value={child.expressionId ?? ''}
                                onChange={(event) =>
                                  updateChild({
                                    ...child,
                                    expressionId: event.target.value || null,
                                  })
                                }
                              />
                            </Label>
                            <ExpressionWeightField
                              value={child.weight}
                              placeholder={child.expressionId ? '1' : 'preserve'}
                              onChange={(weight) =>
                                updateChild(withExpressionWeight(child, weight))
                              }
                            />
                            <Label>
                              Position
                              <Select
                                value={child.position}
                                onValueChange={(position) =>
                                  updateChild({
                                    ...child,
                                    position: position as typeof child.position,
                                  })
                                }
                              >
                                {['left', 'center', 'right', 'custom'].map((value) => (
                                  <SelectItem key={value} value={value}>
                                    {title(value)}
                                  </SelectItem>
                                ))}
                              </Select>
                            </Label>
                            <Label>
                              Offset X
                              <SemanticNumberInput
                                collection="scenes"
                                recordId={sceneId}
                                pathParts={[
                                  'events',
                                  '@' + selected.id,
                                  'children',
                                  '@' + child.id,
                                  'offset',
                                  'x',
                                ]}
                                value={child.offset.x}
                                onChange={(event) =>
                                  updateChild({
                                    ...child,
                                    offset: { ...child.offset, x: Number(event.target.value) },
                                  })
                                }
                              />
                            </Label>
                            <Label>
                              Offset Y
                              <SemanticNumberInput
                                collection="scenes"
                                recordId={sceneId}
                                pathParts={[
                                  'events',
                                  '@' + selected.id,
                                  'children',
                                  '@' + child.id,
                                  'offset',
                                  'y',
                                ]}
                                value={child.offset.y}
                                onChange={(event) =>
                                  updateChild({
                                    ...child,
                                    offset: { ...child.offset, y: Number(event.target.value) },
                                  })
                                }
                              />
                            </Label>
                            <Label>
                              Scale
                              <SemanticNumberInput
                                collection="scenes"
                                recordId={sceneId}
                                pathParts={[
                                  'events',
                                  '@' + selected.id,
                                  'children',
                                  '@' + child.id,
                                  'scale',
                                ]}
                                min="0.01"
                                step="0.05"
                                value={child.scale}
                                onChange={(event) =>
                                  updateChild({ ...child, scale: Number(event.target.value) })
                                }
                              />
                            </Label>
                          </>
                        )}
                        {child.type === 'set-layout' && (
                          <>
                            <Label>
                              Layout
                              <Select
                                value={refId(child.layout)}
                                onValueChange={(id) => {
                                  if (id)
                                    updateChild({
                                      ...child,
                                      layout: id === '__none__' ? null : sceneLayoutRef(id),
                                    });
                                }}
                              >
                                <SelectItem value="__none__">None</SelectItem>
                                {Object.entries(project.layouts).map(([id, item]) => (
                                  <SelectItem key={id} value={id}>
                                    {item.label}
                                  </SelectItem>
                                ))}
                              </Select>
                            </Label>
                            <Label>
                              Action
                              <Select
                                value={child.action}
                                onValueChange={(action) =>
                                  updateChild({ ...child, action: action as typeof child.action })
                                }
                              >
                                {['show', 'hide', 'swap'].map((value) => (
                                  <SelectItem key={value} value={value}>
                                    {title(value)}
                                  </SelectItem>
                                ))}
                              </Select>
                            </Label>
                            <Label>
                              WorldOverlay slot
                              <Select
                                value={child.slot}
                                onValueChange={(slot) =>
                                  updateChild({ ...child, slot: slot as 'overlay' | 'custom' })
                                }
                              >
                                <SelectItem value="overlay">Overlay</SelectItem>
                                <SelectItem value="custom">Custom</SelectItem>
                              </Select>
                            </Label>
                          </>
                        )}
                      </div>
                    );
                  })}
                </div>
              </>
            )}
            {selected.type === 'comment' && (
              <Label>
                Comment
                <textarea
                  className="min-h-28 w-full rounded border bg-background p-2 text-sm"
                  value={selected.text}
                  onChange={(event) => replaceStep({ ...selected, text: event.target.value })}
                />
              </Label>
            )}
          </div>
        )}
      </section>

      <DerivedPreviewPane
        ownerTabId={tab.id}
        previewMode="scene"
        shortcutFrameMode="interactive"
        previewDocument={previewDocument}
      />
    </div>
  );
}
