import { useTranslation } from 'react-i18next';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';

export interface SeenTrackingData {
  seenTracking?: 'normal' | 'never';
  seenKey?: string;
}

export function SeenTrackingFields({
  value,
  onChange,
}: {
  value: SeenTrackingData;
  onChange: (patch: SeenTrackingData) => void;
}) {
  const { t } = useTranslation('workspace');
  return (
    <div className="grid gap-2">
      <Label>
        {t('seenTracking.label')}
        <Select
          value={value.seenTracking ?? 'normal'}
          onValueChange={(tracking) =>
            onChange({ seenTracking: tracking === 'never' ? 'never' : 'normal' })
          }
        >
          <SelectItem value="normal">{t('seenTracking.trackNormal')}</SelectItem>
          <SelectItem value="never">{t('seenTracking.neverTrack')}</SelectItem>
        </Select>
      </Label>
      <Label>
        {t('seenTracking.keyLabel')}
        <Input
          value={value.seenKey ?? ''}
          onChange={(event) => onChange({ seenKey: event.currentTarget.value || undefined })}
        />
      </Label>
    </div>
  );
}
