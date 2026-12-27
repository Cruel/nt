import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';

interface AssetRef {
  $ref: { collection: 'assets'; id: string };
}

/** Picks one Asset of a kind, or none where `emptyLabel` names that choice. */
export function StageAssetSelect({
  label,
  emptyLabel,
  kind = 'image',
  project,
  value,
  disabled,
  onChange,
}: {
  label: string;
  emptyLabel?: string;
  kind?: 'image' | 'audio';
  project: AuthoringProject | null | undefined;
  value: AssetRef | undefined;
  disabled: boolean;
  onChange: (next: AssetRef | undefined) => void;
}) {
  const records = project
    ? Object.values(project.assets)
        .filter((record) => record.data.kind === kind)
        .sort((a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id))
    : [];
  return (
    <select
      aria-label={label}
      value={value?.$ref.id ?? ''}
      disabled={disabled}
      onChange={(event) => {
        const id = event.currentTarget.value;
        onChange(id ? { $ref: { collection: 'assets', id } } : undefined);
      }}
      className="block h-6 w-full rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
    >
      {emptyLabel === undefined && value ? null : <option value="">{emptyLabel}</option>}
      {records.map((record) => (
        <option key={record.id} value={record.id}>
          {record.label}
        </option>
      ))}
    </select>
  );
}
