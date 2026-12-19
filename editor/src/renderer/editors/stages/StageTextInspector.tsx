import { useTranslation } from 'react-i18next';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  stageTextSchema,
  type StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';
import { Input } from '@/components/ui/input';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';

type TextAttachment = NonNullable<StageNodeData['text']>;

function Choice<T extends string>({
  label,
  value,
  options,
  disabled,
  onChange,
}: {
  label: string;
  value: T;
  options: readonly { value: T; label: string; disabled?: boolean }[];
  disabled: boolean;
  onChange: (value: T) => void;
}) {
  return (
    <div className="space-y-1">
      <span className="block text-[11px] text-muted-foreground">{label}</span>
      <Select
        items={options}
        value={value}
        disabled={disabled}
        onValueChange={(next) => {
          if (next !== null) onChange(next);
        }}
      >
        <SelectTrigger size="sm" aria-label={label} className="w-full">
          <SelectValue />
        </SelectTrigger>
        <SelectContent>
          {options.map((option) => (
            <SelectItem key={option.value} value={option.value} disabled={option.disabled}>
              {option.label}
            </SelectItem>
          ))}
        </SelectContent>
      </Select>
    </div>
  );
}

export function StageTextInspector({
  text,
  project,
  disabled,
  hideHeader = false,
  onChange,
  onError,
}: {
  text: TextAttachment;
  project: AuthoringProject;
  disabled: boolean;
  hideHeader?: boolean;
  onChange: (next: TextAttachment) => void;
  onError: (message: string | null) => void;
}) {
  const { t } = useTranslation('workspace');
  function change(patch: Partial<TextAttachment>) {
    const result = stageTextSchema.safeParse(JSON.parse(JSON.stringify({ ...text, ...patch })));
    if (!result.success) {
      onError(t('stageTextInspector.invalid'));
      return;
    }
    onChange(result.data);
  }
  const source = text.content.source;
  const messages = Object.values(project.localization.messages)
    .flatMap((message) => (message.kind === 'named' ? [message.key] : []))
    .sort();
  const styles = Object.keys(project.typography?.styles ?? {});
  const numericFields = [
    ['reveal', 1, 0, 1],
    ['revealFeatherGlyphs', 1, 0, undefined],
    ['pixelsPerMeter', 100, 0, undefined],
  ] as const;
  return (
    <div className="space-y-2 text-xs" aria-label={t('stageTextInspector.title')}>
      {!hideHeader && <div className="font-medium">{t('stageTextInspector.title')}</div>}
      <Choice<TextAttachment['content']['source']['kind']>
        label={t('stageTextInspector.source')}
        value={source.kind}
        disabled={disabled}
        options={[
          { value: 'inline', label: t('stageTextInspector.inline') },
          {
            value: 'localized',
            label: t('stageTextInspector.message'),
            disabled: !messages.length,
          },
        ]}
        onChange={(kind) => {
          if (kind === source.kind || (kind === 'localized' && !messages.length)) return;
          change({
            content: {
              ...text.content,
              source:
                kind === 'inline'
                  ? { kind: 'inline', text: '' }
                  : { kind: 'localized', key: messages[0]! },
            },
          });
        }}
      />
      {source.kind === 'localized' ? (
        <Choice
          label={t('stageTextInspector.messageKey')}
          value={source.key}
          disabled={disabled}
          options={[
            ...(!messages.includes(source.key)
              ? [{ value: source.key, label: t('stageTextInspector.missing', { id: source.key }) }]
              : []),
            ...messages.map((key) => ({ value: key, label: key })),
          ]}
          onChange={(key) =>
            change({ content: { ...text.content, source: { kind: 'localized', key } } })
          }
        />
      ) : (
        <label className="block space-y-1">
          <span className="block text-[11px] text-muted-foreground">
            {t('stageTextInspector.content')}
          </span>
          <textarea
            key={JSON.stringify(source)}
            rows={3}
            disabled={disabled}
            className="block w-full rounded-md border border-input bg-input/20 px-2 py-1 text-xs outline-none transition-colors focus-visible:border-ring focus-visible:ring-2 focus-visible:ring-ring/30 disabled:cursor-not-allowed disabled:opacity-50 dark:bg-input/30"
            defaultValue={source.text}
            onBlur={(event) => {
              const value = event.currentTarget.value;
              if (value === source.text) return;
              change({ content: { ...text.content, source: { kind: 'inline', text: value } } });
            }}
          />
        </label>
      )}
      <Choice<TextAttachment['content']['markup']>
        label={t('stageTextInspector.markup')}
        value={text.content.markup}
        disabled={disabled}
        options={[
          { value: 'plain', label: t('stageTextInspector.plain') },
          { value: 'active-text', label: t('stageTextInspector.activeText') },
        ]}
        onChange={(markup) => change({ content: { ...text.content, markup } })}
      />
      <Choice
        label={t('stageTextInspector.style')}
        value={text.style ?? ''}
        disabled={disabled}
        options={[
          { value: '', label: t('stageTextInspector.projectDefault') },
          ...(text.style && !styles.includes(text.style)
            ? [{ value: text.style, label: t('stageTextInspector.missing', { id: text.style }) }]
            : []),
          ...styles.map((id) => ({ value: id, label: id })),
        ]}
        onChange={(style) => change({ style: style || undefined })}
      />
      <div className="grid grid-cols-2 gap-1.5">
        <Choice<NonNullable<TextAttachment['alignment']>>
          label={t('stageTextInspector.alignment')}
          value={text.alignment ?? 'start'}
          disabled={disabled}
          options={(['start', 'center', 'end'] as const).map((value) => ({
            value,
            label: t(`stageTextInspector.${value}`),
          }))}
          onChange={(alignment) => change({ alignment })}
        />
        <Choice<NonNullable<TextAttachment['wrap']>>
          label={t('stageTextInspector.wrap')}
          value={text.wrap ?? 'word'}
          disabled={disabled}
          options={(['none', 'word', 'character'] as const).map((value) => ({
            value,
            label: t(`stageTextInspector.${value}`),
          }))}
          onChange={(wrap) => change({ wrap })}
        />
      </div>
      <div className="space-y-1.5">
        {numericFields.map(([field, fallback, min, max]) => (
          <label key={field} className="block space-y-1">
            <span className="block text-[11px] text-muted-foreground">
              {t(`stageTextInspector.${field}`)}
            </span>
            <Input
              key={text[field]}
              type="number"
              min={min}
              max={max}
              step="any"
              disabled={disabled}
              className="h-6 font-mono text-xs"
              defaultValue={text[field] ?? fallback}
              onBlur={(event) => {
                const value = event.currentTarget.valueAsNumber;
                if (value !== (text[field] ?? fallback)) change({ [field]: value });
              }}
            />
          </label>
        ))}
      </div>
      <div className="space-y-1">
        <span className="block text-[11px] text-muted-foreground">
          {t('stageTextInspector.bounds')}
        </span>
        <div className="grid grid-cols-2 gap-1.5">
          {(['x', 'y', 'width', 'height'] as const).map((field) => (
            <label key={field} className="block space-y-0.5">
              <span className="block text-[10px] text-muted-foreground">
                {t(`stageTextInspector.${field}`)}
              </span>
              <Input
                key={text.bounds[field]}
                type="number"
                step="any"
                disabled={disabled}
                className="h-6 font-mono text-xs"
                defaultValue={text.bounds[field]}
                onBlur={(event) => {
                  const value = event.currentTarget.valueAsNumber;
                  if (value !== text.bounds[field])
                    change({ bounds: { ...text.bounds, [field]: value } });
                }}
              />
            </label>
          ))}
        </div>
      </div>
    </div>
  );
}
