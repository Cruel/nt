import { useEffect, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Badge } from '@/components/ui/badge';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { usePreferencesStore } from '@/stores/preferences-store';
import {
  DEFAULT_VIDEO_MAX_RESOLUTION,
  DEFAULT_VIDEO_QUALITY,
  VIDEO_MAX_RESOLUTION_DIMENSION,
  VIDEO_MAX_RESOLUTION_PRESET_BOUNDS,
  resolveEffectiveVideoEncoding,
  videoMaxResolutionPresetValues,
  videoQualityValues,
  type ProjectVideoSettings,
  type VideoBounds,
  type VideoEncodingSettings,
  type VideoMaxResolution,
  type VideoQuality,
  type VideoSettingOrigin,
} from '../../../shared/project-schema/authoring-video';

interface VideoEncodingInspectorProps {
  assetId: string;
  assetEncoding?: VideoEncodingSettings;
  projectVideoSettings?: ProjectVideoSettings;
  referenceResolution: VideoBounds;
  sourceDimensions?: VideoBounds | null;
  onCommit: (next: VideoEncodingSettings | undefined) => Promise<boolean> | boolean;
}

const INHERIT_VALUE = '__inherit__';

function maxResolutionSelectKey(value: VideoMaxResolution | undefined): string {
  if (!value) return INHERIT_VALUE;
  switch (value.kind) {
    case 'project':
      return 'project';
    case 'source':
      return 'source';
    case 'preset':
      return `preset:${value.preset}`;
    case 'custom':
      return 'custom';
  }
}

function maxResolutionFromSelectKey(
  key: string,
  fallbackCustom: VideoBounds,
): VideoMaxResolution | undefined {
  if (key === INHERIT_VALUE) return undefined;
  if (key === 'project') return { kind: 'project' };
  if (key === 'source') return { kind: 'source' };
  if (key === 'custom') {
    return {
      kind: 'custom',
      width: Math.max(
        1,
        Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, Math.trunc(fallbackCustom.width)),
      ),
      height: Math.max(
        1,
        Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, Math.trunc(fallbackCustom.height)),
      ),
    };
  }
  if (key.startsWith('preset:')) {
    const preset = key.slice('preset:'.length) as (typeof videoMaxResolutionPresetValues)[number];
    return { kind: 'preset', preset };
  }
  return undefined;
}

function cleanEncoding(next: VideoEncodingSettings): VideoEncodingSettings | undefined {
  const cleaned: VideoEncodingSettings = {};
  if (next.quality !== undefined) cleaned.quality = next.quality;
  if (next.maxResolution !== undefined) cleaned.maxResolution = next.maxResolution;
  return Object.keys(cleaned).length > 0 ? cleaned : undefined;
}

function originVariant(origin: VideoSettingOrigin): 'default' | 'secondary' | 'outline' {
  if (origin === 'asset') return 'default';
  if (origin === 'project') return 'secondary';
  return 'outline';
}

export function VideoEncodingInspector({
  assetId,
  assetEncoding,
  projectVideoSettings,
  referenceResolution,
  sourceDimensions,
  onCommit,
}: VideoEncodingInspectorProps) {
  const { t } = useTranslation('workspace');
  const workingHeight = usePreferencesStore((state) => state.videoCache.workingHeight);

  const effective = resolveEffectiveVideoEncoding({
    projectSettings: projectVideoSettings,
    assetEncoding,
    referenceResolution,
    workingHeight,
    sourceDimensions,
  });

  const customOverride =
    assetEncoding?.maxResolution?.kind === 'custom' ? assetEncoding.maxResolution : undefined;
  const [customWidthDraft, setCustomWidthDraft] = useState(
    String(customOverride?.width ?? referenceResolution.width),
  );
  const [customHeightDraft, setCustomHeightDraft] = useState(
    String(customOverride?.height ?? referenceResolution.height),
  );

  const customWidth = customOverride?.width;
  const customHeight = customOverride?.height;
  useEffect(() => {
    if (customWidth !== undefined && customHeight !== undefined) {
      setCustomWidthDraft(String(customWidth));
      setCustomHeightDraft(String(customHeight));
    }
  }, [customWidth, customHeight]);

  const qualityLabel = (value: VideoQuality) => t(`videoEncoding.quality.${value}`);

  const maxResolutionLabel = (value: VideoMaxResolution) => {
    switch (value.kind) {
      case 'project':
        return t('videoEncoding.maxResolution.projectWithSize', {
          width: referenceResolution.width,
          height: referenceResolution.height,
        });
      case 'source':
        return t('videoEncoding.maxResolution.source');
      case 'preset': {
        const bounds = VIDEO_MAX_RESOLUTION_PRESET_BOUNDS[value.preset];
        return t('videoEncoding.maxResolution.presetWithSize', {
          preset: value.preset,
          width: bounds.width,
          height: bounds.height,
        });
      }
      case 'custom':
        return t('videoEncoding.maxResolution.customWithSize', {
          width: value.width,
          height: value.height,
        });
    }
  };

  const inheritedQuality = projectVideoSettings?.quality ?? DEFAULT_VIDEO_QUALITY;
  const inheritedMaxResolution =
    projectVideoSettings?.maxResolution ?? DEFAULT_VIDEO_MAX_RESOLUTION;

  const commitEncoding = (patch: Partial<VideoEncodingSettings>) => {
    const merged: VideoEncodingSettings = {
      ...assetEncoding,
      ...patch,
    };
    void onCommit(cleanEncoding(merged));
  };

  const commitCustomDimensions = () => {
    const width = Number(customWidthDraft);
    const height = Number(customHeightDraft);
    if (
      !Number.isInteger(width) ||
      !Number.isInteger(height) ||
      width < 1 ||
      width > VIDEO_MAX_RESOLUTION_DIMENSION ||
      height < 1 ||
      height > VIDEO_MAX_RESOLUTION_DIMENSION
    ) {
      if (customOverride) {
        setCustomWidthDraft(String(customOverride.width));
        setCustomHeightDraft(String(customOverride.height));
      }
      return;
    }
    commitEncoding({ maxResolution: { kind: 'custom', width, height } });
  };

  return (
    <section className="rounded border p-3" data-workbench-anchor="asset.videoEncoding">
      <div className="flex items-start justify-between gap-2">
        <div>
          <h3 className="text-sm font-medium">{t('videoEncoding.title')}</h3>
          <p className="mt-1 text-xs text-muted-foreground">{t('videoEncoding.description')}</p>
        </div>
        {assetEncoding && (assetEncoding.quality || assetEncoding.maxResolution) ? (
          <Button type="button" size="sm" variant="ghost" onClick={() => void onCommit(undefined)}>
            {t('videoEncoding.resetAll')}
          </Button>
        ) : null}
      </div>

      <div className="mt-3 grid gap-3 @3xl:grid-cols-2">
        <div className="space-y-1.5">
          <div className="flex items-center justify-between gap-2">
            <Label htmlFor={`video-quality-${assetId}`}>{t('videoEncoding.qualityLabel')}</Label>
            <Badge variant={originVariant(effective.quality.origin)}>
              {t(`videoEncoding.origin.${effective.quality.origin}`)}
            </Badge>
          </div>
          <Select
            id={`video-quality-${assetId}`}
            value={assetEncoding?.quality ?? INHERIT_VALUE}
            onValueChange={(value) => {
              commitEncoding({
                quality: value === INHERIT_VALUE ? undefined : (value as VideoQuality),
              });
            }}
          >
            <SelectItem value={INHERIT_VALUE}>
              {t('videoEncoding.inheritValue', { value: qualityLabel(inheritedQuality) })}
            </SelectItem>
            {videoQualityValues.map((quality) => (
              <SelectItem key={quality} value={quality}>
                {qualityLabel(quality)}
              </SelectItem>
            ))}
          </Select>
          <p className="text-xs text-muted-foreground">
            {t('videoEncoding.effectiveQuality', {
              value: qualityLabel(effective.quality.value),
              origin: t(`videoEncoding.origin.${effective.quality.origin}`),
            })}
          </p>
        </div>

        <div className="space-y-1.5">
          <div className="flex items-center justify-between gap-2">
            <Label htmlFor={`video-max-res-${assetId}`}>
              {t('videoEncoding.maxResolutionLabel')}
            </Label>
            <Badge variant={originVariant(effective.maxResolution.origin)}>
              {t(`videoEncoding.origin.${effective.maxResolution.origin}`)}
            </Badge>
          </div>
          <Select
            id={`video-max-res-${assetId}`}
            value={maxResolutionSelectKey(assetEncoding?.maxResolution)}
            onValueChange={(value) => {
              if (!value) return;
              const next = maxResolutionFromSelectKey(value, customOverride ?? referenceResolution);
              commitEncoding({ maxResolution: next });
            }}
          >
            <SelectItem value={INHERIT_VALUE}>
              {t('videoEncoding.inheritValue', {
                value: maxResolutionLabel(inheritedMaxResolution),
              })}
            </SelectItem>
            <SelectItem value="project">{maxResolutionLabel({ kind: 'project' })}</SelectItem>
            <SelectItem value="source">{t('videoEncoding.maxResolution.source')}</SelectItem>
            {videoMaxResolutionPresetValues.map((preset) => (
              <SelectItem key={preset} value={`preset:${preset}`}>
                {maxResolutionLabel({ kind: 'preset', preset })}
              </SelectItem>
            ))}
            <SelectItem value="custom">{t('videoEncoding.maxResolution.custom')}</SelectItem>
          </Select>
          <p className="text-xs text-muted-foreground">
            {t('videoEncoding.effectiveMaxResolution', {
              value: maxResolutionLabel(effective.maxResolution.value),
              origin: t(`videoEncoding.origin.${effective.maxResolution.origin}`),
            })}
          </p>
        </div>
      </div>

      {customOverride ? (
        <div className="mt-3 grid gap-2 rounded-md border bg-muted/20 p-2.5 @3xl:grid-cols-2">
          <div className="space-y-1">
            <Label htmlFor={`video-custom-width-${assetId}`}>
              {t('videoEncoding.customWidthLabel')}
            </Label>
            <Input
              id={`video-custom-width-${assetId}`}
              type="number"
              min={1}
              max={VIDEO_MAX_RESOLUTION_DIMENSION}
              value={customWidthDraft}
              onChange={(event) => setCustomWidthDraft(event.currentTarget.value)}
              onBlur={commitCustomDimensions}
            />
          </div>
          <div className="space-y-1">
            <Label htmlFor={`video-custom-height-${assetId}`}>
              {t('videoEncoding.customHeightLabel')}
            </Label>
            <Input
              id={`video-custom-height-${assetId}`}
              type="number"
              min={1}
              max={VIDEO_MAX_RESOLUTION_DIMENSION}
              value={customHeightDraft}
              onChange={(event) => setCustomHeightDraft(event.currentTarget.value)}
              onBlur={commitCustomDimensions}
            />
          </div>
        </div>
      ) : null}

      {effective.quality.value === 'lossless' ? (
        <p
          className="mt-3 rounded-md border border-amber-500/40 bg-amber-500/10 p-2 text-xs text-foreground"
          data-testid="video-lossless-note"
        >
          {t('videoEncoding.losslessNote')}
        </p>
      ) : null}

      <div className="mt-3 space-y-1 rounded-md border bg-muted/20 p-2.5 text-xs text-muted-foreground">
        {effective.distributionDimensions ? (
          <div>
            {t('videoEncoding.fittedDistributionDimensions', {
              width: effective.distributionDimensions.width,
              height: effective.distributionDimensions.height,
            })}
          </div>
        ) : null}
        <div>
          {effective.workingDimensions
            ? t('videoEncoding.fittedWorkingDimensions', {
                width: effective.workingDimensions.width,
                height: effective.workingDimensions.height,
                ceiling: workingHeight,
              })
            : t('videoEncoding.workingCeilingSummary', {
                width: effective.workingBounds.width,
                height: effective.workingBounds.height,
                ceiling: workingHeight,
              })}
        </div>
        <div>{t('videoEncoding.geometryAndAlphaNote')}</div>
      </div>
    </section>
  );
}
