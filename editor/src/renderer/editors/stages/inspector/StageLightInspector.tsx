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
import { liveFields, type LiveField } from './live-fields';
import { ScrubNumberField, type ScrubNumberFieldProps } from './ScrubNumberField';
import { StageParameterControl } from './StageParameterControl';

type LightData = NonNullable<StageNodeData['light']>;

export interface StageLightInspectorProps {
  light: LightData;
  disabled: boolean;
  transientScrub?: StageTransientScrubController;
  onCommit: (next: LightData | undefined) => Promise<boolean>;
}

const SHADOW_RESOLUTIONS = [512, 1024, 2048] as const;

function LightColorField({
  path,
  label,
  field,
}: {
  path: string;
  label: string;
  field: LiveField<string>;
}) {
  const { onCommit, value, disabled, ...rest } = field;
  return (
    <StageParameterControl path={path} label={label} value={value}>
      {({ value: shown, readOnly }) => (
        <div className="space-y-1">
          <div className="text-[11px] text-muted-foreground">{label}</div>
          <ColorField
            ariaLabel={label}
            clearable={false}
            compact
            {...rest}
            value={shown}
            disabled={disabled || readOnly}
            onValueChange={(next) => (next ? onCommit(next) : undefined)}
          />
        </div>
      )}
    </StageParameterControl>
  );
}

function LightNumberField({
  path,
  ...props
}: { path: string; label: string } & ScrubNumberFieldProps) {
  return (
    <StageParameterControl path={path} label={props.label} value={props.value}>
      {(field) => <ScrubNumberField {...props} {...field} />}
    </StageParameterControl>
  );
}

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

  const live = liveFields({ path: '/light', data: light, disabled, transientScrub, onCommit });

  const handleKindChange = (kind: string) => {
    if (!kind) {
      void live.commit(undefined);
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
    void live.commit(next);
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

      <StageParameterControl
        path="light.enabled"
        label={t('lighting.enabled')}
        value={light.enabled ?? true}
      >
        {({ value, readOnly }) => (
          <div className="flex h-6 items-center justify-between gap-2">
            <span className="text-[11px] text-muted-foreground">{t('lighting.enabled')}</span>
            <Switch
              size="sm"
              aria-label={t('lighting.enabled')}
              checked={value}
              disabled={disabled || readOnly}
              onCheckedChange={(enabled) => void live.patch({ enabled })}
            />
          </div>
        )}
      </StageParameterControl>

      {light.kind === 'hemisphere' ? (
        <>
          <LightColorField
            path="light.skyColor"
            label={t('lighting.skyColor')}
            field={live.field('skyColor', '#ffffff')}
          />
          <LightColorField
            path="light.groundColor"
            label={t('lighting.groundColor')}
            field={live.field('groundColor', light.skyColor ?? '#ffffff')}
          />
        </>
      ) : (
        <LightColorField
          path="light.color"
          label={t('lighting.color')}
          field={live.field('color', '#ffffff')}
        />
      )}

      <LightNumberField
        path="light.intensity"
        label={t('lighting.intensity')}
        min={0}
        step={0.05}
        {...live.field('intensity', 1)}
      />

      {light.kind === 'point' || light.kind === 'spot' ? (
        <LightNumberField
          path="light.range"
          label={t('lighting.range')}
          min={light.kind === 'spot' && light.castShadows ? shadowNear + 0.01 : 0.01}
          step={0.25}
          {...live.field('range', 10)}
        />
      ) : null}

      {light.kind === 'spot' ? (
        <div className="space-y-1.5">
          <LightNumberField
            path="light.innerConeAngleDeg"
            label={t('lighting.innerConeAngleDeg')}
            min={0}
            max={Math.min(89.9, outerCone)}
            step={1}
            precision={2}
            suffix="°"
            {...live.field('innerConeAngleDeg', 0)}
          />
          <LightNumberField
            path="light.outerConeAngleDeg"
            label={t('lighting.outerConeAngleDeg')}
            min={Math.max(light.castShadows ? 0.1 : 0, innerCone)}
            max={89.9}
            step={1}
            precision={2}
            suffix="°"
            {...live.field('outerConeAngleDeg', 45)}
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
                  onCheckedChange={(castShadows) => void live.patch({ castShadows })}
                />
              </div>

              {light.kind === 'directional' ? (
                <ScrubNumberField
                  label={t('lighting.shadowExtent')}
                  min={0.01}
                  step={0.5}
                  {...live.field('shadowExtent', 10)}
                />
              ) : null}

              <ScrubNumberField
                label={t('lighting.shadowNear')}
                min={0.001}
                max={
                  light.kind === 'directional'
                    ? Math.max(0.002, (light.shadowFar ?? 40) - 0.01)
                    : light.castShadows
                      ? Math.max(0.002, spotRange - 0.01)
                      : undefined
                }
                step={0.05}
                {...live.field('shadowNear', 0.1)}
              />
              {light.kind === 'directional' ? (
                <ScrubNumberField
                  label={t('lighting.shadowFar')}
                  min={shadowNear + 0.01}
                  step={1}
                  {...live.field('shadowFar', 40)}
                />
              ) : null}

              <label className="flex items-center justify-between gap-2">
                <span className="text-[11px] text-muted-foreground">
                  {t('lighting.shadowResolution')}
                </span>
                <select
                  aria-label={t('lighting.shadowResolution')}
                  value={light.shadowResolution ?? 1024}
                  disabled={disabled}
                  onChange={(event) =>
                    void live.patch({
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

              <ScrubNumberField
                label={t('lighting.shadowBias')}
                min={0}
                step={0.0005}
                precision={5}
                {...live.field('shadowBias', 0.001)}
              />
              <ScrubNumberField
                label={t('lighting.shadowNormalBias')}
                min={0}
                step={0.005}
                precision={4}
                {...live.field('shadowNormalBias', 0.02)}
              />
            </div>
          ) : null}
        </div>
      ) : null}
    </div>
  );
}
