import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import type { StageLookAt } from '../../../shared/project-schema/authoring-stage-changes';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { SemanticNumberInput } from '../scene-dialogue-fields';
import type { StageStepField } from './SceneInputEasingFields';
import {
  stageAimTargets,
  type StageTransformContext,
  type StageTransformStep,
} from './stage-transform-preview';

type Vector = [number, number, number];
const axes = ['X', 'Y', 'Z'] as const;

/** Chooses degrees or a one-time aim for the rotation, and edits the aim. */
export function StageAimFields({
  context,
  field,
  step,
  angles,
  replace,
}: {
  context: StageTransformContext | null;
  field: StageStepField;
  step: StageTransformStep;
  angles: readonly number[];
  replace: (step: StageTransformStep) => void;
}) {
  const { t } = useTranslation('workspace');
  const aim = step.set.lookAt;
  // The document cannot hold a zero direction, so the refused edit is explained here.
  const [zeroUp, setZeroUp] = useState(false);
  const targets = context ? stageAimTargets(context, step) : new Map<string, never>();
  const setAim = (lookAt: StageLookAt) => {
    const { rotationDeg: _angles, ...set } = step.set;
    replace({ ...step, set: { ...set, lookAt } });
  };
  const vector = (member: 'worldPoint' | 'offset' | 'up', name: string, value: Vector) =>
    aim && (
      <fieldset className="space-y-1">
        <legend className="text-xs">{name}</legend>
        <div className="grid grid-cols-3 gap-2">
          {axes.map((axis, index) => (
            <SemanticNumberInput
              key={axis}
              aria-label={t('stageTransform.axis', { channel: name, axis })}
              collection={field.collection}
              recordId={field.recordId}
              pathParts={[...field.path, 'set', 'lookAt', member, String(index)]}
              value={value[index]!}
              onChange={(event) => {
                const next: Vector = [...value];
                next[index] = Number(event.target.value);
                const refused = member === 'up' && next.every((axis) => axis === 0);
                setZeroUp(refused);
                if (refused) return;
                setAim({ ...aim, [member]: next });
              }}
            />
          ))}
        </div>
      </fieldset>
    );
  const turned = context?.chain.at(-1);
  const cameraPivot = Boolean(
    turned?.camera && turned.transform?.pivot?.some((value) => value !== 0),
  );
  const selected = aim?.node?.terminal.join('/') ?? '';

  return (
    <div className="space-y-2">
      <Label>
        {t('stageTransform.rotationSource')}
        <Select
          aria-label={t('stageTransform.rotationSource')}
          value={aim ? 'lookAt' : 'angles'}
          onValueChange={(source) => {
            if (source === 'lookAt' && !aim) setAim({ worldPoint: [0, 0, 0], up: [0, 1, 0] });
            else if (source === 'angles' && aim) {
              const { lookAt: _aim, ...set } = step.set;
              replace({
                ...step,
                set: { ...set, rotationDeg: [angles[0]!, angles[1]!, angles[2]!] },
              });
            }
          }}
        >
          <SelectItem value="angles">{t('stageTransform.rotationAngles')}</SelectItem>
          <SelectItem value="lookAt" disabled={!aim && Boolean(context?.canvas)}>
            {t('stageTransform.rotationLookAt')}
          </SelectItem>
        </Select>
      </Label>
      {aim && (
        <>
          <Label>
            {t('stageTransform.aimTarget')}
            <Select
              aria-label={t('stageTransform.aimTarget')}
              value={aim.node ? 'node' : 'worldPoint'}
              onValueChange={(kind) => {
                const first = targets.values().next().value;
                if (kind === 'worldPoint' && aim.node)
                  setAim({ worldPoint: [0, 0, 0], up: aim.up });
                else if (kind === 'node' && !aim.node && first) setAim({ node: first, up: aim.up });
              }}
            >
              <SelectItem value="worldPoint">{t('stageTransform.aimWorldPoint')}</SelectItem>
              <SelectItem value="node" disabled={!aim.node && targets.size === 0}>
                {t('stageTransform.aimNodeKind')}
              </SelectItem>
            </Select>
          </Label>
          {aim.node ? (
            <>
              <Label>
                {t('stageTransform.aimNode')}
                <Select
                  aria-label={t('stageTransform.aimNode')}
                  value={selected}
                  onValueChange={(key) => {
                    const node = key && targets.get(key);
                    if (node) setAim({ ...aim, node });
                  }}
                >
                  {!targets.has(selected) && (
                    <SelectItem value={selected} disabled>
                      {selected}
                    </SelectItem>
                  )}
                  {[...targets.keys()].map((key) => (
                    <SelectItem key={key} value={key}>
                      {key}
                    </SelectItem>
                  ))}
                </Select>
              </Label>
              {vector('offset', t('stageTransform.aimOffset'), aim.offset ?? [0, 0, 0])}
            </>
          ) : (
            vector('worldPoint', t('stageTransform.aimWorldPoint'), aim.worldPoint ?? [0, 0, 0])
          )}
          {vector('up', t('stageTransform.aimUp'), aim.up)}
          {zeroUp && (
            <p role="alert" className="text-xs text-destructive">
              {t('stageTransform.issues.aimZeroUp')}
            </p>
          )}
          <p className="text-xs text-muted-foreground">{t('stageTransform.aimNote')}</p>
          {cameraPivot && (
            <p role="note" className="text-xs text-amber-500">
              {t('stageInspector.camera.pivotAdvisory')}
            </p>
          )}
        </>
      )}
    </div>
  );
}
