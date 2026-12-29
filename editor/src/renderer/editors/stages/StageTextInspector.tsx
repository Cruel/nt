import { useTranslation } from 'react-i18next';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  stageTextSchema,
  type StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';
import { ScrubNumberField } from './inspector/ScrubNumberField';
import { StageParameterControl } from './inspector/StageParameterControl';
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
  const messages = Object.values(project.localization.messages)
    .flatMap((message) => (message.kind === 'named' ? [message.key] : []))
    .sort();
  const styles = Object.keys(project.typography?.styles ?? {});
  const numericFields = [
    ['reveal', 1, 0, 1, 0.05],
    ['revealFeatherGlyphs', 1, 0, undefined, 0.5],
    ['pixelsPerMeter', 100, 0.001, undefined, 5],
  ] as const;
  return (
    <div className="space-y-2 text-xs" aria-label={t('stageTextInspector.title')}>
      {!hideHeader && <div className="font-medium">{t('stageTextInspector.title')}</div>}
      <StageParameterControl
        path="text.content"
        label={t('stageTextInspector.content')}
        value={text.content}
      >
        {({ value: content, readOnly }) => {
          const shownSource = content.source;
          return (
            <div className="space-y-2">
              <Choice<TextAttachment['content']['source']['kind']>
                label={t('stageTextInspector.source')}
                value={shownSource.kind}
                disabled={disabled || readOnly}
                options={[
                  { value: 'inline', label: t('stageTextInspector.inline') },
                  {
                    value: 'localized',
                    label: t('stageTextInspector.message'),
                    disabled: !messages.length,
                  },
                ]}
                onChange={(kind) => {
                  if (kind === shownSource.kind || (kind === 'localized' && !messages.length))
                    return;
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
              {shownSource.kind === 'localized' ? (
                <Choice
                  label={t('stageTextInspector.messageKey')}
                  value={shownSource.key}
                  disabled={disabled || readOnly}
                  options={[
                    ...(!messages.includes(shownSource.key)
                      ? [
                          {
                            value: shownSource.key,
                            label: t('stageTextInspector.missing', { id: shownSource.key }),
                          },
                        ]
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
                    key={JSON.stringify(shownSource)}
                    rows={3}
                    disabled={disabled || readOnly}
                    className="block w-full rounded-md border border-input bg-input/20 px-2 py-1 text-xs outline-none transition-colors focus-visible:border-ring focus-visible:ring-2 focus-visible:ring-ring/30 disabled:cursor-not-allowed disabled:opacity-50 dark:bg-input/30"
                    defaultValue={shownSource.text}
                    onBlur={(event) => {
                      const value = event.currentTarget.value;
                      if (value === shownSource.text) return;
                      change({
                        content: { ...text.content, source: { kind: 'inline', text: value } },
                      });
                    }}
                  />
                </label>
              )}
              <Choice<TextAttachment['content']['markup']>
                label={t('stageTextInspector.markup')}
                value={content.markup}
                disabled={disabled || readOnly}
                options={[
                  { value: 'plain', label: t('stageTextInspector.plain') },
                  { value: 'active-text', label: t('stageTextInspector.activeText') },
                ]}
                onChange={(markup) => change({ content: { ...text.content, markup } })}
              />
            </div>
          );
        }}
      </StageParameterControl>
      <StageParameterControl
        path="text.style"
        label={t('stageTextInspector.style')}
        value={text.style}
      >
        {({ value: style, readOnly }) => (
          <Choice
            label={t('stageTextInspector.style')}
            value={style ?? ''}
            disabled={disabled || readOnly}
            options={[
              { value: '', label: t('stageTextInspector.projectDefault') },
              ...(style && !styles.includes(style)
                ? [{ value: style, label: t('stageTextInspector.missing', { id: style }) }]
                : []),
              ...styles.map((id) => ({ value: id, label: id })),
            ]}
            onChange={(next) => change({ style: next || undefined })}
          />
        )}
      </StageParameterControl>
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
        {numericFields.map(([field, fallback, min, max, step]) => {
          const label = t(`stageTextInspector.${field}`);
          const input = (value: number, readOnly = false) => (
            <ScrubNumberField
              key={field}
              label={label}
              ariaLabel={label}
              value={value}
              min={min}
              max={max}
              step={step}
              disabled={disabled}
              readOnly={readOnly}
              onReject={() => onError(t('stageTextInspector.invalid'))}
              onCommit={(next) => {
                if (next !== (text[field] ?? fallback)) change({ [field]: next });
              }}
            />
          );
          const value = text[field] ?? fallback;
          return field === 'reveal' ? (
            <StageParameterControl key={field} path="text.reveal" label={label} value={value}>
              {(shown) => input(shown.value, shown.readOnly)}
            </StageParameterControl>
          ) : (
            input(value)
          );
        })}
      </div>
      <div className="space-y-1">
        <span className="block text-[11px] text-muted-foreground">
          {t('stageTextInspector.bounds')}
        </span>
        <div className="grid grid-cols-2 gap-1.5">
          {(['x', 'y', 'width', 'height'] as const).map((field) => (
            <ScrubNumberField
              key={field}
              label={t(`stageTextInspector.${field}`)}
              ariaLabel={t(`stageTextInspector.${field}`)}
              value={text.bounds[field]}
              min={field === 'width' || field === 'height' ? 0.001 : undefined}
              step={1}
              disabled={disabled}
              onReject={() => onError(t('stageTextInspector.invalid'))}
              onCommit={(value) => {
                if (value !== text.bounds[field])
                  change({ bounds: { ...text.bounds, [field]: value } });
              }}
            />
          ))}
        </div>
      </div>
    </div>
  );
}
