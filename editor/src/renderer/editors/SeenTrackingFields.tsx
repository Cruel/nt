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
  return (
    <div className="grid gap-2">
      <Label>
        Seen tracking
        <Select
          value={value.seenTracking ?? 'normal'}
          onValueChange={(tracking) =>
            onChange({ seenTracking: tracking === 'never' ? 'never' : 'normal' })
          }
        >
          <SelectItem value="normal">Track seen content</SelectItem>
          <SelectItem value="never">Never track</SelectItem>
        </Select>
      </Label>
      <Label>
        Seen key (optional)
        <Input
          value={value.seenKey ?? ''}
          onChange={(event) => onChange({ seenKey: event.currentTarget.value || undefined })}
        />
      </Label>
    </div>
  );
}
