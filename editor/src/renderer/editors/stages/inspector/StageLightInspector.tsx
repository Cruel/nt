import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import { ChevronDown, ChevronRight } from 'lucide-react';
import { ColorField } from '@/components/ui/color-field';
import { Switch } from '@/components/ui/switch';
import type { StageTransientScrubController } from '@/preview/use-stage-transient-scrub';
import {
  spatialLightSchema,
  type StageNodeData,
} from '../../../../shared/project-schema/authoring-spatial';
import { ScrubNumberField } from './ScrubNumberField';

type LightData = NonNullable<StageNodeData['light']>;

export interface StageLightInspectorProps {
  light: LightData;
  disabled: boolean;
  transientScrub?: StageTransientScrubController;
  onCommit: (next: LightData | undefined) => Promise<boolean>;
}

const SHADOW_RESOLUTIONS = [512, 1024, 2048] as const;

export function StageLightInspector({
  light,
  disabled,
  transientScrub,
  onCommit,
}: StageLightInspectorProps) {
  const { t } = useTranslation('workspace');
  const [shadowsOpen, setShadowsOpen] = useState(
    () => (light.kind === 'directional' || light.kind === 'spot') && Boolean(light.castShadows),
  );

  const commitLight = async (next: LightData | undefined): Promise<boolean> => {
    if (disabled) return false;
    transientScrub?.markCommitted(true);
    const ok = await onCommit(next);
    if (!ok) transientScrub?.cancel();
    return ok;
  };

  const patchLight = (patch: Partial<LightData>) =>
    commitLight({ ...light, ...patch } as LightData);

  const scrubLightField = (
    field: 'intensity' | 'range' | 'innerConeAngleDeg' | 'outerConeAngleDeg',
    value: number,
  ) => {
    if (disabled) return;
    const current = (light as Record<string, unknown>)[field];
    transientScrub?.previewOps([
      {
        op: current === undefined ? 'add' : 'replace',
        path: `/light/${field}`,
        value,
      },
    ]);
  };

  const handleKindChange = (kind: string) => {
    if (!kind) {
      void commitLight(undefined);
      return;
    }
    const next = spatialLightSchema.parse({
      kind,
      ...(light.enabled !== undefined ? { enabled: light.enabled } : {}),
      ...(light.intensity !== undefined ? { intensity: light.intensity } : {}),
      ...(light.kind === 'hemisphere' && kind !== 'hemisphere' && light.skyColor
        ? { color: light.skyColor }
        : light.kind !== 'hemisphere' && light.color
          ? kind === 'hemisphere'
            ? { skyColor: light.color }
            : { color: light.color }
          : {}),
      ...((light.kind === 'point' || light.kind === 'spot') &&
      (kind === 'point' || kind === 'spot') &&
      light.range !== undefined
        ? { range: light.range }
        : {}),
    });
    void commitLight(next);
  };

  const innerCone = light.kind === 'spot' ? (light.innerConeAngleDeg ?? 0) : 0;
  const outerCone = light.kind === 'spot' ? (light.outerConeAngleDeg ?? 45) : 45;
  const spotRange = light.kind === 'spot' ? (light.range ?? 10) : 10;
  const shadowNear =
    light.kind === 'directional' || light.kind === 'spot' ? (light.shadowNear ?? 0.1) : 0.1;
  const spotShadowsEligible = light.kind === 'spot' && outerCone > 0 && spotRange > shadowNear;

  return (
    <div className="space-y-2">
      <label className="flex items-center justify-between gap-2">
        <span className="text-[11px] text-muted-foreground">{t('lighting.kind')}</span>
        <select
          aria-label={t('lighting.kind')}
          value={light.kind}
          disabled={disabled}
          onChange={(event) => handleKindChange(event.currentTarget.value)}
          className="h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
        >
          {(['hemisphere', 'directional', 'point', 'spot'] as const).map((kind) => (
            <option key={kind} value={kind}>
              {t(`lighting.${kind}`)}
            </option>
          ))}
        </select>
      </label>

      <div className="flex items-center justify-between gap-2">
        <span className="text-[11px] text-muted-foreground">{t('lighting.enabled')}</span>
        <Switch
          size="sm"
          aria-label={t('lighting.enabled')}
          checked={light.enabled ?? true}
          disabled={disabled}
          onCheckedChange={(enabled) => void patchLight({ enabled })}
        />
      </div>

      {light.kind === 'hemisphere' ? (
        <>
          <div className="space-y-1">
            <div className="text-[11px] text-muted-foreground">{t('lighting.skyColor')}</div>
            <ColorField
              ariaLabel={t('lighting.skyColor')}
              value={light.skyColor ?? '#ffffff'}
              disabled={disabled}
              clearable={false}
              compact
              onValueChange={(next) => {
                if (next) void patchLight({ skyColor: next });
              }}
            />
          </div>
          <div className="space-y-1">
            <div className="text-[11px] text-muted-foreground">{t('lighting.groundColor')}</div>
            <ColorField
              ariaLabel={t('lighting.groundColor')}
              value={light.groundColor ?? light.skyColor ?? '#ffffff'}
              disabled={disabled}
              clearable={false}
              compact
              onValueChange={(next) => {
                if (next) void patchLight({ groundColor: next });
              }}
            />
          </div>
        </>
      ) : (
        <div className="space-y-1">
          <div className="text-[11px] text-muted-foreground">{t('lighting.color')}</div>
          <ColorField
            ariaLabel={t('lighting.color')}
            value={light.color ?? '#ffffff'}
            disabled={disabled}
            clearable={false}
            compact
            onValueChange={(next) => {
              if (next) void patchLight({ color: next });
            }}
          />
        </div>
      )}

      <ScrubNumberField
        label={t('lighting.intensity')}
        ariaLabel={t('lighting.intensity')}
        value={light.intensity ?? 1}
        min={0}
        step={0.05}
        disabled={disabled}
        onScrub={(next) => scrubLightField('intensity', next)}
        onScrubCancel={() => transientScrub?.cancel()}
        onCommit={(intensity) => patchLight({ intensity })}
      />

      {light.kind === 'point' || light.kind === 'spot' ? (
        <ScrubNumberField
          label={t('lighting.range')}
          ariaLabel={t('lighting.range')}
          value={light.range ?? 10}
          min={light.kind === 'spot' && light.castShadows ? shadowNear + 0.01 : 0.01}
          step={0.25}
          disabled={disabled}
          onScrub={(next) => scrubLightField('range', next)}
          onScrubCancel={() => transientScrub?.cancel()}
          onCommit={(range) => patchLight({ range })}
        />
      ) : null}

      {light.kind === 'spot' ? (
        <div className="space-y-1.5">
          <ScrubNumberField
            label={t('lighting.innerConeAngleDeg')}
            ariaLabel={t('lighting.innerConeAngleDeg')}
            value={innerCone}
            min={0}
            max={Math.min(89.9, outerCone)}
            step={1}
            precision={2}
            suffix="°"
            disabled={disabled}
            onScrub={(next) => scrubLightField('innerConeAngleDeg', next)}
            onScrubCancel={() => transientScrub?.cancel()}
            onCommit={(innerConeAngleDeg) => patchLight({ innerConeAngleDeg })}
          />
          <ScrubNumberField
            label={t('lighting.outerConeAngleDeg')}
            ariaLabel={t('lighting.outerConeAngleDeg')}
            value={outerCone}
            min={Math.max(light.castShadows ? 0.1 : 0, innerCone)}
            max={89.9}
            step={1}
            precision={2}
            suffix="°"
            disabled={disabled}
            onScrub={(next) => scrubLightField('outerConeAngleDeg', next)}
            onScrubCancel={() => transientScrub?.cancel()}
            onCommit={(outerConeAngleDeg) => patchLight({ outerConeAngleDeg })}
          />
        </div>
      ) : null}

      {light.kind === 'directional' || light.kind === 'spot' ? (
        <div className="rounded border border-border/60 bg-muted/20">
          <button
            type="button"
            aria-expanded={shadowsOpen}
            onClick={() => setShadowsOpen((open) => !open)}
            className="flex w-full items-center gap-1.5 px-2 py-1 text-left text-[11px] font-medium text-foreground hover:bg-muted/50"
          >
            {shadowsOpen ? (
              <ChevronDown className="size-3 text-muted-foreground" aria-hidden="true" />
            ) : (
              <ChevronRight className="size-3 text-muted-foreground" aria-hidden="true" />
            )}
            <span>{t('stageInspector.light.shadows')}</span>
            {light.castShadows ? (
              <span className="ml-auto rounded bg-primary/15 px-1 text-[10px] text-primary">
                {t('stageInspector.light.shadowsOn')}
              </span>
            ) : null}
          </button>
          {shadowsOpen ? (
            <div className="space-y-2 border-t border-border/50 px-2 py-2">
              <div className="flex items-center justify-between gap-2">
                <span className="text-[11px] text-muted-foreground">
                  {t('lighting.castShadows')}
                </span>
                <Switch
                  size="sm"
                  aria-label={t('lighting.castShadows')}
                  checked={light.castShadows ?? false}
                  disabled={disabled || (light.kind === 'spot' && !spotShadowsEligible)}
                  onCheckedChange={(castShadows) => void patchLight({ castShadows })}
                />
              </div>

              {light.kind === 'directional' ? (
                <div className="space-y-1">
                  <div className="text-[11px] text-muted-foreground">
                    {t('lighting.shadowExtent')}
                  </div>
                  <ScrubNumberField
                    ariaLabel={t('lighting.shadowExtent')}
                    value={light.shadowExtent ?? 10}
                    min={0.01}
                    step={0.5}
                    disabled={disabled}
                    onCommit={(shadowExtent) => patchLight({ shadowExtent })}
                  />
                </div>
              ) : null}

              <div className={light.kind === 'directional' ? 'grid grid-cols-2 gap-1.5' : ''}>
                <div className="space-y-1">
                  <div className="text-[11px] text-muted-foreground">
                    {t('lighting.shadowNear')}
                  </div>
                  <ScrubNumberField
                    ariaLabel={t('lighting.shadowNear')}
                    value={shadowNear}
                    min={0.001}
                    max={
                      light.kind === 'directional'
                        ? Math.max(0.002, (light.shadowFar ?? 40) - 0.01)
                        : light.castShadows
                          ? Math.max(0.002, spotRange - 0.01)
                          : undefined
                    }
                    step={0.05}
                    disabled={disabled}
                    onCommit={(nextNear) => patchLight({ shadowNear: nextNear })}
                  />
                </div>
                {light.kind === 'directional' ? (
                  <div className="space-y-1">
                    <div className="text-[11px] text-muted-foreground">
                      {t('lighting.shadowFar')}
                    </div>
                    <ScrubNumberField
                      ariaLabel={t('lighting.shadowFar')}
                      value={light.shadowFar ?? 40}
                      min={shadowNear + 0.01}
                      step={1}
                      disabled={disabled}
                      onCommit={(shadowFar) => patchLight({ shadowFar })}
                    />
                  </div>
                ) : null}
              </div>

              <label className="flex items-center justify-between gap-2">
                <span className="text-[11px] text-muted-foreground">
                  {t('lighting.shadowResolution')}
                </span>
                <select
                  aria-label={t('lighting.shadowResolution')}
                  value={light.shadowResolution ?? 1024}
                  disabled={disabled}
                  onChange={(event) =>
                    void patchLight({
                      shadowResolution: Number(event.currentTarget.value) as 512 | 1024 | 2048,
                    })
                  }
                  className="h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
                >
                  {SHADOW_RESOLUTIONS.map((size) => (
                    <option key={size} value={size}>
                      {size}
                    </option>
                  ))}
                </select>
              </label>

              <div className="grid grid-cols-2 gap-1.5">
                <div className="space-y-1">
                  <div className="text-[11px] text-muted-foreground">
                    {t('lighting.shadowBias')}
                  </div>
                  <ScrubNumberField
                    ariaLabel={t('lighting.shadowBias')}
                    value={light.shadowBias ?? 0.001}
                    min={0}
                    step={0.0005}
                    precision={5}
                    disabled={disabled}
                    onCommit={(shadowBias) => patchLight({ shadowBias })}
                  />
                </div>
                <div className="space-y-1">
                  <div className="text-[11px] text-muted-foreground">
                    {t('lighting.shadowNormalBias')}
                  </div>
                  <ScrubNumberField
                    ariaLabel={t('lighting.shadowNormalBias')}
                    value={light.shadowNormalBias ?? 0.02}
                    min={0}
                    step={0.005}
                    precision={4}
                    disabled={disabled}
                    onCommit={(shadowNormalBias) => patchLight({ shadowNormalBias })}
                  />
                </div>
              </div>
            </div>
          ) : null}
        </div>
      ) : null}
    </div>
  );
}
