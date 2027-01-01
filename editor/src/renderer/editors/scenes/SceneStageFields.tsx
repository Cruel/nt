import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { Select, SelectItem } from '@/components/ui/select';
import { Switch } from '@/components/ui/switch';
import { buildLayoutDetailTabForRecord } from '@/workbench/editor-registry';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  sceneVariableRef,
  type SceneData,
  type SceneStepData,
} from '../../../shared/project-schema/authoring-scenes';
import { CompositionInputControl } from '../stages/CompositionInputControl';
import {
  initialValue,
  propertyChoices,
  typeAssignable,
  valueMatches,
  type InputType,
} from '../stages/composition-contract-editing';
import { uniqueSpatialId } from '../stages/spatial-record-editing';
import {
  activityStages,
  stageActivityContracts,
  stageActivityController,
} from '../stages/stage-activity-contract';
import {
  StageBoundsFields,
  StageMountFields,
  StageReferenceSelect,
  StageSlotField,
} from '../stages/StageMountFields';
import type { StageFieldScope } from '../stages/DurableStageInput';

type ActivityStep = Extract<SceneStepData, { type: 'run-stage-activity' }>;
type MountStep = Extract<SceneStepData, { type: 'mount-stage' | 'unmount-stage' }>;
type Source = ActivityStep['inputs'][string];

function inputChoices(scene: SceneData, type: InputType) {
  return scene.inputs.filter((input) => typeAssignable({ type: input.type }, type));
}

function sourceMatches(
  source: Source,
  type: InputType,
  project: AuthoringProject,
  scene: SceneData,
) {
  if ('literal' in source) return valueMatches(type, source.literal, project);
  if ('globalProperty' in source)
    return propertyChoices(project, type, 'input').some(
      (item) => item.id === source.globalProperty.$ref.id,
    );
  return inputChoices(scene, type).some((item) => item.id === source.sceneInput);
}

function defaultSource(
  type: InputType,
  project: AuthoringProject,
  scene: SceneData,
): Source | undefined {
  const literal = initialValue(type, project);
  if (literal !== undefined) return { literal };
  const property = propertyChoices(project, type, 'input')[0];
  if (property) return { globalProperty: sceneVariableRef(property.id) };
  const input = inputChoices(scene, type)[0];
  return input ? { sceneInput: input.id } : undefined;
}

function runtimeEvents(scene: SceneData) {
  return scene.events.filter((event) => event.type !== 'comment' && event.enabled !== false);
}

export function configureActivityStep(
  step: ActivityStep,
  stageId: string,
  project: AuthoringProject,
  scene: SceneData,
): ActivityStep {
  const stage = project.stages[stageId];
  const contract = stage && stageActivityContracts(stage.data.nodes)[0];
  if (!contract) return step;
  const index = scene.events.findIndex((event) => event.id === step.id);
  const target =
    (index >= 0
      ? scene.events
          .slice(index + 1)
          .find((event) => event.type !== 'comment' && event.enabled !== false)?.id
      : undefined) ??
    uniqueSpatialId(
      'activity-continuation',
      scene.events.map((event) => event.id),
    );
  const events = runtimeEvents(scene);
  const sameStage = step.stage.$ref.id === stageId;
  const inputs: ActivityStep['inputs'] = {};
  const outcomes: ActivityStep['outcomes'] = {};
  for (const [name, type] of Object.entries(contract.inputs ?? {})) {
    const previous = sameStage ? step.inputs[name] : undefined;
    const source =
      previous && sourceMatches(previous, type, project, scene)
        ? previous
        : defaultSource(type, project, scene);
    if (source) inputs[name] = source;
  }
  for (const [name, outcome] of Object.entries(contract.outcomes)) {
    const previous = sameStage ? step.outcomes[name] : undefined;
    const branch: ActivityStep['outcomes'][string] = {
      targetStepId:
        previous && events.some((event) => event.id === previous.targetStepId)
          ? previous.targetStepId
          : target,
    };
    if (
      previous?.payloadProperty &&
      outcome.payload &&
      propertyChoices(project, outcome.payload, 'output').some(
        (item) => item.id === previous.payloadProperty!.$ref.id,
      )
    )
      branch.payloadProperty = previous.payloadProperty;
    outcomes[name] = branch;
  }
  const { onCancel: _cancel, onFault: _fault, ...rest } = step;
  return {
    ...rest,
    stage: { $ref: { collection: 'stages', id: stageId } },
    inputs,
    outcomes,
    ...(contract.allowCancel
      ? {
          onCancel:
            sameStage && step.onCancel && events.some((event) => event.id === step.onCancel)
              ? step.onCancel
              : target,
        }
      : {}),
    ...(sameStage && step.onFault && events.some((event) => event.id === step.onFault)
      ? { onFault: step.onFault }
      : {}),
  };
}

function BranchSelect({
  label,
  value,
  scene,
  optional,
  onValue,
}: {
  label: string;
  value: string | undefined;
  scene: SceneData;
  optional?: boolean;
  onValue: (value: string | undefined) => void;
}) {
  const { t } = useTranslation('workspace');
  return (
    <label className="block space-y-1">
      {label}
      <Select
        value={value ?? null}
        placeholderItem={optional ? t('stageMount.noBranch') : t('stageMount.selectBranch')}
        onValueChange={(target) => {
          if (optional || target) onValue(target ?? undefined);
        }}
      >
        {value && !runtimeEvents(scene).some((event) => event.id === value) && (
          <SelectItem value={value} disabled>
            {value}
          </SelectItem>
        )}
        {runtimeEvents(scene).map((event) => (
          <SelectItem key={event.id} value={event.id}>
            {event.label} ({event.id})
          </SelectItem>
        ))}
      </Select>
    </label>
  );
}

function ActivityInputFields({
  name,
  declaration,
  value,
  project,
  scene,
  onValue,
}: {
  name: string;
  declaration: InputType;
  value: Source | undefined;
  project: AuthoringProject;
  scene: SceneData;
  onValue: (source: Source) => void;
}) {
  const { t } = useTranslation('workspace');
  const literal = initialValue(declaration, project);
  const globals = propertyChoices(project, declaration, 'input');
  const sceneInputs = inputChoices(scene, declaration);
  const kind = value
    ? 'literal' in value
      ? 'literal'
      : 'globalProperty' in value
        ? 'globalProperty'
        : 'sceneInput'
    : null;
  return (
    <div className="space-y-1 rounded border p-2">
      <label className="block space-y-1">
        {name} · {declaration.type}
        <Select
          value={kind}
          placeholderItem={t('stageMount.inputSource')}
          onValueChange={(next) => {
            if (next === 'literal' && literal !== undefined) onValue({ literal });
            if (next === 'globalProperty' && globals[0])
              onValue({ globalProperty: sceneVariableRef(globals[0].id) });
            if (next === 'sceneInput' && sceneInputs[0]) onValue({ sceneInput: sceneInputs[0].id });
          }}
        >
          <SelectItem value="literal" disabled={literal === undefined}>
            {t('stageMount.literal')}
          </SelectItem>
          <SelectItem value="globalProperty" disabled={!globals.length}>
            {t('stageMount.globalProperty')}
          </SelectItem>
          <SelectItem value="sceneInput" disabled={!sceneInputs.length}>
            {t('stageMount.sceneInput')}
          </SelectItem>
        </Select>
      </label>
      {value && 'literal' in value && (
        <CompositionInputControl
          key={declaration.type}
          name={name}
          declaration={{ ...declaration, default: literal ?? value.literal }}
          value={value.literal}
          project={project}
          onValue={(next) => onValue({ literal: next })}
        />
      )}
      {value && 'globalProperty' in value && (
        <Select
          value={value.globalProperty.$ref.id}
          onValueChange={(id) => {
            if (id) onValue({ globalProperty: sceneVariableRef(id) });
          }}
        >
          {!globals.some((item) => item.id === value.globalProperty.$ref.id) && (
            <SelectItem value={value.globalProperty.$ref.id} disabled>
              {value.globalProperty.$ref.id}
            </SelectItem>
          )}
          {globals.map((item) => (
            <SelectItem key={item.id} value={item.id}>
              {item.label}
            </SelectItem>
          ))}
        </Select>
      )}
      {value && 'sceneInput' in value && (
        <Select
          value={value.sceneInput}
          onValueChange={(id) => {
            if (id) onValue({ sceneInput: id });
          }}
        >
          {!sceneInputs.some((item) => item.id === value.sceneInput) && (
            <SelectItem value={value.sceneInput} disabled>
              {value.sceneInput}
            </SelectItem>
          )}
          {sceneInputs.map((item) => (
            <SelectItem key={item.id} value={item.id}>
              {item.label}
            </SelectItem>
          ))}
        </Select>
      )}
    </div>
  );
}

export function SceneActivityFields({
  scope,
  step,
  scene,
  project,
  onChange,
}: {
  scope: StageFieldScope;
  step: ActivityStep;
  scene: SceneData;
  project: AuthoringProject;
  onChange: (step: ActivityStep) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  const stages = activityStages(project);
  const contract =
    stages[step.stage.$ref.id] && stageActivityContracts(stages[step.stage.$ref.id]!.data.nodes)[0];
  const openTab = useWorkbenchStore((state) => state.openTab);
  const hudLayoutId = stages[step.stage.$ref.id]
    ? stageActivityController(stages[step.stage.$ref.id]!.data.nodes)?.hudLayout?.$ref.id
    : undefined;
  const hudLayout = hudLayoutId ? project.layouts[hudLayoutId] : undefined;
  const reconcile = () => configureActivityStep(step, step.stage.$ref.id, project, scene);
  const updateBranch = (name: string, branch: ActivityStep['outcomes'][string]) =>
    onChange({ ...step, outcomes: { ...step.outcomes, [name]: branch } });
  return (
    <div className="space-y-3">
      <StageReferenceSelect
        value={step.stage}
        stages={stages}
        onValue={(stage) => onChange(configureActivityStep(step, stage.$ref.id, project, scene))}
      />
      <StageBoundsFields
        scope={scope}
        value={step.bounds}
        onValue={(bounds) => {
          const { bounds: _previous, ...rest } = step;
          return onChange(bounds ? { ...rest, bounds } : rest);
        }}
      />
      {hudLayoutId && (
        <div className="space-y-1 rounded border p-2">
          <label className="flex items-center gap-2">
            <Switch
              checked={step.showHud ?? true}
              onCheckedChange={(showHud) => {
                const { showHud: _previous, ...rest } = step;
                void onChange(showHud ? rest : { ...rest, showHud: false });
              }}
            />
            {t('stageMount.showHud')}
          </label>
          <div className="flex items-center justify-between gap-2">
            <span>{t('stageMount.inheritedHud', { name: hudLayout?.label ?? hudLayoutId })}</span>
            <Button
              size="sm"
              variant="outline"
              disabled={!hudLayout}
              onClick={() => openTab(buildLayoutDetailTabForRecord(hudLayoutId, hudLayout?.label))}
            >
              {t('stageMount.openHudLayout')}
            </Button>
          </div>
        </div>
      )}
      {contract ? (
        <>
          <Button size="sm" variant="outline" onClick={() => onChange(reconcile())}>
            {t('stageMount.syncContract')}
          </Button>
          <h4 className="font-medium">{t('stageController.inputs')}</h4>
          {Object.entries(contract.inputs ?? {}).map(([name, declaration]) => (
            <ActivityInputFields
              key={name}
              name={name}
              declaration={declaration}
              value={step.inputs[name]}
              project={project}
              scene={scene}
              onValue={(value) => onChange({ ...step, inputs: { ...step.inputs, [name]: value } })}
            />
          ))}
          <h4 className="font-medium">{t('stageController.outcomes')}</h4>
          {Object.entries(contract.outcomes).map(([name, outcome]) => {
            const branch = step.outcomes[name];
            const compatible = outcome.payload
              ? propertyChoices(project, outcome.payload, 'output')
              : [];
            return (
              <div className="space-y-1 rounded border p-2" key={name}>
                <BranchSelect
                  label={t('stageMount.outcomeBranch', { name })}
                  value={branch?.targetStepId}
                  scene={scene}
                  onValue={(targetStepId) => {
                    if (targetStepId) void updateBranch(name, { ...branch, targetStepId });
                  }}
                />
                {outcome.payload && branch && (
                  <label className="block space-y-1">
                    {t('stageMount.payloadProperty', { name })}
                    <Select
                      value={branch.payloadProperty?.$ref.id ?? null}
                      placeholderItem={t('stageMount.noBinding')}
                      onValueChange={(id) =>
                        updateBranch(name, {
                          targetStepId: branch.targetStepId,
                          ...(id ? { payloadProperty: sceneVariableRef(id) } : {}),
                        })
                      }
                    >
                      {branch.payloadProperty &&
                        !compatible.some((item) => item.id === branch.payloadProperty?.$ref.id) && (
                          <SelectItem value={branch.payloadProperty.$ref.id} disabled>
                            {branch.payloadProperty.$ref.id}
                          </SelectItem>
                        )}
                      {compatible.map((item) => (
                        <SelectItem key={item.id} value={item.id}>
                          {item.label}
                        </SelectItem>
                      ))}
                    </Select>
                  </label>
                )}
              </div>
            );
          })}
          {contract.allowCancel && (
            <BranchSelect
              label={t('stageMount.cancelBranch')}
              value={step.onCancel}
              scene={scene}
              onValue={(onCancel) => {
                if (onCancel) void onChange({ ...step, onCancel });
              }}
            />
          )}
          <BranchSelect
            label={t('stageMount.faultBranch')}
            value={step.onFault}
            scene={scene}
            optional
            onValue={(onFault) => {
              const { onFault: _previous, ...rest } = step;
              void onChange(onFault ? { ...rest, onFault } : rest);
            }}
          />
        </>
      ) : (
        <p className="text-xs text-muted-foreground">{t('stageMount.noActivityStage')}</p>
      )}
    </div>
  );
}

export function SceneStageMountFields({
  scope,
  step,
  project,
  onChange,
}: {
  scope: StageFieldScope;
  step: MountStep;
  project: AuthoringProject;
  onChange: (step: MountStep) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  return (
    <div className="space-y-2">
      <label className="block space-y-1">
        {t('stageMount.owner')}
        <Select
          value={step.owner}
          onValueChange={(owner) => {
            if (owner) void onChange({ ...step, owner });
          }}
        >
          <SelectItem value="invocation">{t('stageMount.invocation')}</SelectItem>
          <SelectItem value="active-room">{t('stageMount.room')}</SelectItem>
          <SelectItem value="runtime-session">{t('stageMount.session')}</SelectItem>
        </Select>
      </label>
      <StageSlotField
        scope={scope}
        value={step.slotId}
        onValue={(slotId) => onChange({ ...step, slotId })}
      />
      {step.type === 'mount-stage' && (
        <>
          <StageReferenceSelect
            value={step.stage}
            stages={project.stages}
            onValue={(stage) => onChange({ ...step, stage })}
          />
          <StageMountFields
            scope={scope}
            value={step}
            onValue={(patch) => onChange({ ...step, ...patch })}
          />
        </>
      )}
    </div>
  );
}
