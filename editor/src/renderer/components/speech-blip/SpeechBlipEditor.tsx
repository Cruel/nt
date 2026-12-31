import { useTranslation } from 'react-i18next';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
import { Switch } from '@/components/ui/switch';
import type {
  SpeechBlipConfig,
  SpeechBlipOverride,
} from '../../../shared/project-schema/authoring-typography';

type BlipMode = 'inherit' | 'disabled' | 'custom';

function isDisabled(value: SpeechBlipOverride | undefined): value is { enabled: false } {
  return value !== undefined && 'enabled' in value && value.enabled === false;
}

export function SpeechBlipEditor({
  value,
  audioAssetIds,
  allowDisable = false,
  onChange,
}: {
  value: SpeechBlipOverride | undefined;
  audioAssetIds: readonly string[];
  allowDisable?: boolean;
  onChange: (next: SpeechBlipOverride | undefined) => void;
}) {
  const { t } = useTranslation('workspace');
  const mode: BlipMode =
    value === undefined ? 'inherit' : isDisabled(value) ? 'disabled' : 'custom';
  const config: SpeechBlipConfig | undefined =
    value !== undefined && !isDisabled(value) ? value : undefined;

  const modeItems = [
    {
      value: 'inherit',
      label: allowDisable ? t('typographyEditor.speechBlipInherit') : t('typographyEditor.inherit'),
    },
    ...(allowDisable
      ? [{ value: 'disabled', label: t('typographyEditor.speechBlipDisabled') }]
      : []),
    { value: 'custom', label: t('typographyEditor.speechBlipCustom') },
  ];

  const handleModeChange = (nextMode: string | null) => {
    if (!nextMode || nextMode === 'inherit') {
      onChange(undefined);
      return;
    }
    if (nextMode === 'disabled') {
      onChange({ enabled: false });
      return;
    }
    if (config) {
      onChange(config);
      return;
    }
    const defaultAsset = audioAssetIds[0];
    if (!defaultAsset) return;
    onChange({
      asset: { $ref: { collection: 'assets', id: defaultAsset } },
      gain: 1,
      cadenceGraphemes: 1,
      minIntervalMs: 45,
      pitchJitter: 0.05,
      skipWhitespace: true,
      skipPunctuation: true,
    });
  };

  const update = (patch: Partial<SpeechBlipConfig>) => {
    if (!config) return;
    onChange({ ...config, ...patch });
  };

  const assetItems = audioAssetIds.map((id) => ({ value: id, label: id }));

  return (
    <div className="space-y-2 rounded border p-2">
      <div className="space-y-1">
        <Label>{t('typographyEditor.speechBlipMode')}</Label>
        <Select items={modeItems} value={mode} onValueChange={handleModeChange}>
          <SelectTrigger aria-label={t('typographyEditor.speechBlipMode')} className="w-full">
            <SelectValue />
          </SelectTrigger>
          <SelectContent>
            {modeItems.map((item) => (
              <SelectItem
                key={item.value}
                value={item.value}
                disabled={item.value === 'custom' && !config && audioAssetIds.length === 0}
              >
                {item.label}
              </SelectItem>
            ))}
          </SelectContent>
        </Select>
      </div>
      {config && (
        <div className="grid gap-2 @3xl:grid-cols-2">
          <div className="space-y-1 @3xl:col-span-2">
            <Label>{t('typographyEditor.speechBlipAsset')}</Label>
            <Select
              items={assetItems}
              value={config.asset.$ref.id}
              onValueChange={(id) => {
                if (id) update({ asset: { $ref: { collection: 'assets', id } } });
              }}
            >
              <SelectTrigger aria-label={t('typographyEditor.speechBlipAsset')} className="w-full">
                <SelectValue placeholder={t('typographyEditor.speechBlipChooseAsset')} />
              </SelectTrigger>
              <SelectContent>
                {assetItems.map((item) => (
                  <SelectItem key={item.value} value={item.value}>
                    {item.label}
                  </SelectItem>
                ))}
              </SelectContent>
            </Select>
          </div>
          <label className="space-y-1">
            <span>{t('typographyEditor.speechBlipGain')}</span>
            <Input
              type="number"
              min={0}
              max={1}
              step={0.05}
              value={config.gain}
              onChange={(event) => {
                const next = Number(event.target.value);
                if (Number.isFinite(next)) update({ gain: Math.min(1, Math.max(0, next)) });
              }}
            />
          </label>
          <label className="space-y-1">
            <span>{t('typographyEditor.speechBlipCadence')}</span>
            <Input
              type="number"
              min={1}
              max={64}
              step={1}
              value={config.cadenceGraphemes}
              onChange={(event) => {
                const next = Number(event.target.value);
                if (Number.isInteger(next))
                  update({ cadenceGraphemes: Math.min(64, Math.max(1, next)) });
              }}
            />
          </label>
          <label className="space-y-1">
            <span>{t('typographyEditor.speechBlipMinInterval')}</span>
            <Input
              type="number"
              min={0}
              max={5000}
              step={5}
              value={config.minIntervalMs}
              onChange={(event) => {
                const next = Number(event.target.value);
                if (Number.isInteger(next))
                  update({ minIntervalMs: Math.min(5000, Math.max(0, next)) });
              }}
            />
          </label>
          <label className="space-y-1">
            <span>{t('typographyEditor.speechBlipPitchJitter')}</span>
            <Input
              type="number"
              min={0}
              max={0.5}
              step={0.01}
              value={config.pitchJitter}
              onChange={(event) => {
                const next = Number(event.target.value);
                if (Number.isFinite(next))
                  update({ pitchJitter: Math.min(0.5, Math.max(0, next)) });
              }}
            />
          </label>
          <label className="flex items-center gap-2">
            <Switch
              checked={config.skipWhitespace}
              onCheckedChange={(checked) => update({ skipWhitespace: checked })}
            />
            <span>{t('typographyEditor.speechBlipSkipWhitespace')}</span>
          </label>
          <label className="flex items-center gap-2">
            <Switch
              checked={config.skipPunctuation}
              onCheckedChange={(checked) => update({ skipPunctuation: checked })}
            />
            <span>{t('typographyEditor.speechBlipSkipPunctuation')}</span>
          </label>
        </div>
      )}
    </div>
  );
}
