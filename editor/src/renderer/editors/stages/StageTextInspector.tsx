import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  stageTextSchema,
  type StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';
import { Input } from '@/components/ui/input';

type TextAttachment = NonNullable<StageNodeData['text']>;

export function StageTextInspector({
  text,
  project,
  disabled,
  onChange,
  onError,
}: {
  text: TextAttachment;
  project: AuthoringProject;
  disabled: boolean;
  onChange: (next: TextAttachment) => void;
  onError: (message: string | null) => void;
}) {
  function change(patch: Partial<TextAttachment>) {
    const result = stageTextSchema.safeParse(JSON.parse(JSON.stringify({ ...text, ...patch })));
    if (!result.success) {
      onError(result.error.issues[0]?.message ?? 'Invalid Text attachment.');
      return;
    }
    onChange(result.data);
  }
  const source = text.content.source;
  const messages = Object.values(project.localization.messages)
    .flatMap((message) => (message.kind === 'named' ? [message.key] : []))
    .sort();
  const numericFields = [
    ['reveal', 'Reveal', 1, 0, 1],
    ['revealFeatherGlyphs', 'Reveal feather glyphs', 1, 0, undefined],
    ['pixelsPerMeter', 'Pixels per meter', 100, 0, undefined],
  ] as const;
  return (
    <fieldset disabled={disabled} className="mt-4 space-y-2">
      <legend className="font-medium">Text</legend>
      <label className="block">
        Content source
        <select
          className="block w-full rounded border bg-background"
          value={source.kind}
          onChange={(event) =>
            change({
              content: {
                ...text.content,
                source:
                  event.target.value === 'inline'
                    ? { kind: 'inline', text: '' }
                    : { kind: 'localized', key: messages[0]! },
              },
            })
          }
        >
          <option value="inline">Inline</option>
          <option value="localized" disabled={!messages.length}>
            Message
          </option>
        </select>
      </label>
      <label className="block">
        {' '}
        {source.kind === 'inline' ? 'Content' : 'Message key'}
        {source.kind === 'localized' ? (
          <select
            className="block w-full rounded border bg-background"
            value={source.key}
            onChange={(event) =>
              change({
                content: {
                  ...text.content,
                  source: { kind: 'localized', key: event.target.value },
                },
              })
            }
          >
            {!messages.includes(source.key) && (
              <option value={source.key}>{source.key} (missing)</option>
            )}
            {messages.map((key) => (
              <option key={key}>{key}</option>
            ))}
          </select>
        ) : (
          <textarea
            key={JSON.stringify(source)}
            className="block w-full rounded border bg-background p-1"
            defaultValue={source.text}
            onBlur={(event) => {
              const value = event.currentTarget.value;
              if (value === source.text) return;
              change({ content: { ...text.content, source: { kind: 'inline', text: value } } });
            }}
          />
        )}
      </label>
      <label className="block">
        Markup
        <select
          className="block w-full rounded border bg-background"
          value={text.content.markup}
          onChange={(event) =>
            change({
              content: {
                ...text.content,
                markup: event.target.value as TextAttachment['content']['markup'],
              },
            })
          }
        >
          <option value="plain">Plain</option>
          <option value="active-text">Active Text</option>
        </select>
      </label>
      <label className="block">
        Text Style
        <select
          className="block w-full rounded border bg-background"
          value={text.style ?? ''}
          onChange={(event) => change({ style: event.target.value || undefined })}
        >
          <option value="">Project default</option>
          {Object.keys(project.typography?.styles ?? {}).map((id) => (
            <option key={id}>{id}</option>
          ))}
        </select>
      </label>
      <label className="block">
        Alignment
        <select
          className="block w-full rounded border bg-background"
          value={text.alignment ?? 'start'}
          onChange={(event) =>
            change({ alignment: event.target.value as TextAttachment['alignment'] })
          }
        >
          <option value="start">Start</option>
          <option value="center">Center</option>
          <option value="end">End</option>
        </select>
      </label>
      <label className="block">
        Wrap
        <select
          className="block w-full rounded border bg-background"
          value={text.wrap ?? 'word'}
          onChange={(event) => change({ wrap: event.target.value as TextAttachment['wrap'] })}
        >
          <option value="none">None</option>
          <option value="word">Word</option>
          <option value="character">Character</option>
        </select>
      </label>
      {numericFields.map(([field, label, fallback, min, max]) => (
        <label key={field} className="block">
          {label}
          <Input
            key={text[field]}
            type="number"
            min={min}
            max={max}
            step="any"
            defaultValue={text[field] ?? fallback}
            onBlur={(event) => {
              const value = event.currentTarget.valueAsNumber;
              if (value !== (text[field] ?? fallback)) change({ [field]: value });
            }}
          />
        </label>
      ))}
      <div className="grid grid-cols-2 gap-1">
        {(['x', 'y', 'width', 'height'] as const).map((field) => (
          <label key={field}>
            {field}
            <Input
              key={text.bounds[field]}
              type="number"
              step="any"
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
    </fieldset>
  );
}
