import { useTranslation } from 'react-i18next';
import type {
  CompositionResponseEndpoint,
  CompositionResponseMapping,
  CompositionResponseRange,
} from '../../../shared/project-schema/authoring-composition-contract';
import type { MaterialCurveStop } from '../../../shared/project-schema/authoring-shaders';

const fieldClass = 'w-full rounded border bg-background px-1 py-1 text-xs';
const buttonClass = 'rounded border px-2 py-1 text-xs disabled:opacity-50';

function EndpointField({
  label,
  value,
  onValue,
}: {
  label: string;
  value: CompositionResponseEndpoint;
  onValue: (next: CompositionResponseEndpoint) => void;
}) {
  if (typeof value === 'number')
    return (
      <input
        aria-label={label}
        type="number"
        step="any"
        className={fieldClass}
        value={value}
        onChange={(event) => {
          const n = event.currentTarget.valueAsNumber;
          if (Number.isFinite(n)) onValue(n);
        }}
      />
    );
  if (typeof value === 'string')
    return (
      <input
        aria-label={label}
        className={fieldClass}
        value={value}
        onChange={(event) => onValue(event.currentTarget.value)}
      />
    );
  return (
    <div className="flex gap-1">
      {value.map((component, index) => (
        <input
          key={index}
          aria-label={`${label} ${index}`}
          type="number"
          step="any"
          className={fieldClass}
          value={component}
          onChange={(event) => {
            const n = event.currentTarget.valueAsNumber;
            if (!Number.isFinite(n)) return;
            const copy = [...value] as [number, number] | [number, number, number];
            copy[index] = n;
            onValue(copy);
          }}
        />
      ))}
    </div>
  );
}

/** Edits a Response Mapping: input range, both output endpoints and curve stops. */
export function ResponseMappingFields({
  target,
  mapping,
  onValue,
}: {
  target: string;
  mapping: CompositionResponseMapping;
  onValue: (next: CompositionResponseMapping) => void;
}) {
  const { t } = useTranslation('workspace');
  const text = (key: string, values?: Record<string, unknown>) =>
    t(`stageInspector.parameter.mapping.${key}`, { target, ...values });
  const stops = mapping.curve ?? [];
  const updateStop = (index: number, patch: Partial<MaterialCurveStop>) =>
    onValue({
      ...mapping,
      curve: stops.map((stop, i) => (i === index ? { ...stop, ...patch } : stop)),
    });
  return (
    <div className="mt-1 space-y-1 rounded border p-1">
      <div className="grid grid-cols-2 gap-1">
        <label className="text-[11px]">
          {text('fromMin')}
          <input
            aria-label={text('fromMinLabel')}
            type="number"
            step="any"
            className={fieldClass}
            value={mapping.from[0]}
            onChange={(event) => {
              const n = event.currentTarget.valueAsNumber;
              if (Number.isFinite(n)) onValue({ ...mapping, from: [n, mapping.from[1]] });
            }}
          />
        </label>
        <label className="text-[11px]">
          {text('fromMax')}
          <input
            aria-label={text('fromMaxLabel')}
            type="number"
            step="any"
            className={fieldClass}
            value={mapping.from[1]}
            onChange={(event) => {
              const n = event.currentTarget.valueAsNumber;
              if (Number.isFinite(n)) onValue({ ...mapping, from: [mapping.from[0], n] });
            }}
          />
        </label>
      </div>
      <div className="space-y-1">
        <label className="block text-[11px]">
          {text('toStart')}
          <EndpointField
            label={text('toStartLabel')}
            value={mapping.to[0]}
            onValue={(value) =>
              onValue({ ...mapping, to: [value, mapping.to[1]] as CompositionResponseRange })
            }
          />
        </label>
        <label className="block text-[11px]">
          {text('toEnd')}
          <EndpointField
            label={text('toEndLabel')}
            value={mapping.to[1]}
            onValue={(value) =>
              onValue({ ...mapping, to: [mapping.to[0], value] as CompositionResponseRange })
            }
          />
        </label>
      </div>
      <div className="space-y-1">
        <div className="flex items-center justify-between text-[11px]">
          <span>{text('curve', { count: stops.length })}</span>
          <div className="flex gap-1">
            {stops.length === 0 ? (
              <button
                type="button"
                className={buttonClass}
                onClick={() =>
                  onValue({
                    ...mapping,
                    curve: [
                      { t: 0, value: 0, mode: 'smooth' },
                      { t: 1, value: 1, mode: 'smooth' },
                    ],
                  })
                }
              >
                {text('addCurve')}
              </button>
            ) : (
              <>
                <button
                  type="button"
                  className={buttonClass}
                  disabled={stops.length >= 16}
                  onClick={() =>
                    onValue({
                      ...mapping,
                      curve: [...stops, { t: 1, value: 1, mode: 'linear' }],
                    })
                  }
                >
                  {text('addStop')}
                </button>
                <button
                  type="button"
                  className={buttonClass}
                  onClick={() => onValue({ ...mapping, curve: undefined })}
                >
                  {text('clearCurve')}
                </button>
              </>
            )}
          </div>
        </div>
        {stops.map((stop, index) => (
          <div key={index} className="grid grid-cols-4 gap-1">
            <input
              aria-label={text('stopPosition', { index })}
              type="number"
              step="any"
              className={fieldClass}
              value={stop.t}
              onChange={(event) => {
                const n = event.currentTarget.valueAsNumber;
                if (Number.isFinite(n)) updateStop(index, { t: n });
              }}
            />
            <input
              aria-label={text('stopValue', { index })}
              type="number"
              step="any"
              className={fieldClass}
              value={stop.value}
              onChange={(event) => {
                const n = event.currentTarget.valueAsNumber;
                if (Number.isFinite(n)) updateStop(index, { value: n });
              }}
            />
            <select
              aria-label={text('stopMode', { index })}
              className={fieldClass}
              value={stop.mode}
              onChange={(event) =>
                updateStop(index, { mode: event.currentTarget.value as 'linear' | 'smooth' })
              }
            >
              <option value="linear">{text('linear')}</option>
              <option value="smooth">{text('smooth')}</option>
            </select>
            <button
              type="button"
              className={buttonClass}
              aria-label={text('removeStop', { index })}
              disabled={stops.length <= 1}
              onClick={() => onValue({ ...mapping, curve: stops.filter((_, i) => i !== index) })}
            >
              ×
            </button>
          </div>
        ))}
      </div>
    </div>
  );
}
