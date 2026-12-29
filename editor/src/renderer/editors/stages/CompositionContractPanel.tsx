import { CompositionSurfaceFields } from './CompositionSurfaceFields';
import { useState } from 'react';
import { useEditorDraftDirty } from '@/workbench/draft-dirty-store';
import {
  compositionBindingInput,
  type CompositionBinding,
  type CompositionResponseEndpoint,
  type CompositionResponseEndpointKind,
  type CompositionResponseMapping,
  type CompositionResponseRange,
} from '../../../shared/project-schema/authoring-composition-contract';
import type { MaterialCurveStop } from '../../../shared/project-schema/authoring-shaders';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type {
  CompositionData,
  StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';
import { CompositionInputControl, type CompositionInput } from './CompositionInputControl';
import {
  assetKinds,
  bindingTargets,
  commitCompositionData,
  defaultType,
  editContractNode,
  handleEligible,
  initialValue,
  inputKinds,
  responseMappingTargets,
  typeAssignable,
  validName,
  valueMatches,
  type InputType,
} from './composition-contract-editing';
import { spatialChildren } from './spatial-record-editing';

const fieldClass = 'w-full rounded border bg-background px-1 py-1 text-xs';
const buttonClass = 'rounded border px-2 py-1 text-xs disabled:opacity-50';
function TypeFields({
  value,
  onValue,
  label,
  project,
}: {
  value: InputType;
  onValue: (value: InputType) => void;
  label: string;
  project: AuthoringProject;
}) {
  return (
    <div className="space-y-1">
      <select
        aria-label={label}
        className={fieldClass}
        value={value.type}
        onChange={(event) =>
          onValue(defaultType(event.currentTarget.value as InputType['type'], project))
        }
      >
        {inputKinds.map((kind) => (
          <option key={kind}>{kind}</option>
        ))}
      </select>
      {value.type === 'enum' && (
        <input
          aria-label={label + ' enum values'}
          className={fieldClass}
          value={(value.values ?? []).join(',')}
          placeholder="Comma-separated values"
          onChange={(event) =>
            onValue({
              type: 'enum',
              values: event.currentTarget.value.split(',').map((item) => item.trim()),
            })
          }
        />
      )}
      {value.type === 'asset' && (
        <fieldset className="grid grid-cols-2 gap-1">
          <legend className="text-xs">Allowed Asset kinds</legend>
          {assetKinds.map((kind) => (
            <label key={kind} className="text-xs">
              <input
                type="checkbox"
                checked={value.allowedKinds?.includes(kind) ?? false}
                onChange={(event) =>
                  onValue({
                    type: 'asset',
                    allowedKinds: event.currentTarget.checked
                      ? [...(value.allowedKinds ?? []), kind]
                      : (value.allowedKinds ?? []).filter((item) => item !== kind),
                  })
                }
              />{' '}
              {kind}
            </label>
          ))}
        </fieldset>
      )}
      {value.type === 'text-style' && (
        <fieldset className="space-y-1">
          <legend className="text-xs">Allowed Text Styles</legend>
          {Object.keys(project.typography?.styles ?? {})
            .sort()
            .map((id) => (
              <label key={id} className="block text-xs">
                <input
                  type="checkbox"
                  checked={value.allowedStyles?.includes(id) ?? false}
                  onChange={(event) =>
                    onValue({
                      type: 'text-style',
                      allowedStyles: event.currentTarget.checked
                        ? [...(value.allowedStyles ?? []), id]
                        : (value.allowedStyles ?? []).filter((style) => style !== id),
                    })
                  }
                />{' '}
                {id}
              </label>
            ))}
          {!Object.keys(project.typography?.styles ?? {}).length && (
            <p className="text-xs text-muted-foreground">
              Define a Text Style in Typography first.
            </p>
          )}
        </fieldset>
      )}
    </div>
  );
}

function InputDeclarationFields({
  name,
  input,
  data,
  project,
  onValue,
}: {
  name: string;
  input: CompositionInput;
  data: CompositionData;
  project: AuthoringProject;
  onValue: (value: CompositionInput) => void;
}) {
  const numeric = ['integer', 'number', 'vec2', 'vec3'].includes(input.type);
  const eligible = handleEligible(data, name, input);
  const updateType = (type: InputType) => {
    if (type.type === input.type) {
      const { values: _values, allowedKinds: _kinds, allowedStyles: _styles, ...rest } = input;
      onValue({
        ...rest,
        ...type,
        default: valueMatches(type, input.default, project)
          ? input.default
          : (initialValue(type, project) ?? ''),
      });
    } else {
      onValue({
        ...type,
        default: initialValue(type, project) ?? '',
        label: input.label,
        group: input.group,
      });
    }
  };
  return (
    <div className="space-y-2">
      <TypeFields label={name + ' type'} value={input} onValue={updateType} project={project} />
      <CompositionInputControl
        key={input.type}
        name={name + ' default'}
        declaration={{ ...input, label: name + ' default' }}
        value={input.default}
        project={project}
        onValue={(value) => onValue({ ...input, default: value })}
      />
      {!valueMatches(input, input.default, project) && (
        <p className="text-xs text-destructive">A valid typed default is required.</p>
      )}
      {(['label', 'group'] as const).map((field) => (
        <label key={field} className="block text-xs">
          {field}
          <input
            aria-label={name + ' ' + field}
            className={fieldClass}
            value={input[field] ?? ''}
            onChange={(event) =>
              onValue({ ...input, [field]: event.currentTarget.value || undefined })
            }
          />
        </label>
      ))}
      {numeric && (
        <div className="grid grid-cols-3 gap-1">
          {(['min', 'max', 'step'] as const).map((field) => (
            <label key={field} className="text-xs">
              {field}
              <input
                aria-label={name + ' ' + field}
                className={fieldClass}
                type="number"
                step="any"
                value={input[field] ?? ''}
                onChange={(event) =>
                  onValue({
                    ...input,
                    [field]:
                      event.currentTarget.value === ''
                        ? undefined
                        : event.currentTarget.valueAsNumber,
                  })
                }
              />
            </label>
          ))}
        </div>
      )}
      <label
        className="block text-xs"
        title="Requires exactly one direct position, scale or pivot binding."
      >
        <input
          type="checkbox"
          aria-label={name + ' viewport handle'}
          checked={input.viewportHandle ?? false}
          disabled={!eligible && !input.viewportHandle}
          onChange={(event) => onValue({ ...input, viewportHandle: event.currentTarget.checked })}
        />{' '}
        Viewport handle
      </label>
    </div>
  );
}

type Emission = NonNullable<NonNullable<StageNodeData['inputRegion']>['signal']>;
function SignalEmissionFields({
  data,
  node,
  project,
  onValue,
}: {
  data: CompositionData;
  node: StageNodeData;
  project: AuthoringProject;
  onValue: (value: Emission | undefined) => void;
}) {
  const emission = node.inputRegion?.signal;
  const fields = data.signals?.[emission?.name ?? ''] ?? {};
  return (
    <div className="space-y-2">
      <h4 className="text-xs font-medium">Input Region signal</h4>
      <select
        aria-label="Emitted signal"
        className={fieldClass}
        value={emission?.name ?? ''}
        onChange={(event) => {
          const name = event.currentTarget.value;
          if (!name) {
            onValue(undefined);
            return;
          }
          onValue({
            name,
            payload: Object.fromEntries(
              Object.entries(data.signals?.[name] ?? {}).map(([key, type]) => [
                key,
                { literal: initialValue(type, project) ?? '' },
              ]),
            ),
          });
        }}
      >
        <option value="">None</option>
        {Object.keys(data.signals ?? {}).map((name) => (
          <option key={name}>{name}</option>
        ))}
      </select>
      {emission &&
        Object.entries(fields).map(([name, type]) => {
          const source = emission.payload[name];
          const inputName = source && 'input' in source ? source.input : '';
          const literal =
            source && 'literal' in source ? source.literal : (initialValue(type, project) ?? '');
          const setSource = (source: Emission['payload'][string]) =>
            onValue({
              ...emission,
              payload: { ...emission.payload, [name]: source },
            });
          return (
            <div key={name} className="space-y-1">
              <label className="text-xs">
                {name}
                <select
                  aria-label={name + ' signal source'}
                  className={fieldClass}
                  value={inputName}
                  onChange={(event) =>
                    setSource(
                      event.currentTarget.value
                        ? { input: event.currentTarget.value }
                        : { literal },
                    )
                  }
                >
                  <option value="">Literal</option>
                  {Object.entries(data.inputs ?? {})
                    .filter(([, input]) => typeAssignable(input, type))
                    .map(([key]) => (
                      <option key={key}>{key}</option>
                    ))}
                </select>
              </label>
              {!inputName && (
                <CompositionInputControl
                  name={name + ' signal literal'}
                  declaration={{ ...type, default: literal }}
                  value={literal}
                  project={project}
                  onValue={(value) => setSource({ literal: value })}
                />
              )}
            </div>
          );
        })}
    </div>
  );
}

function defaultRange(kind: CompositionResponseEndpointKind): CompositionResponseRange {
  if (kind === 'number') return [0, 1];
  if (kind === 'vec2')
    return [
      [0, 0],
      [0, 0],
    ];
  if (kind === 'vec3')
    return [
      [0, 0, 0],
      [0, 0, 0],
    ];
  return ['#000000', '#ffffff'];
}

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

function ResponseMappingFields({
  target,
  mapping,
  onValue,
}: {
  target: string;
  mapping: CompositionResponseMapping;
  onValue: (next: CompositionResponseMapping) => void;
}) {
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
          from[0]
          <input
            aria-label={`${target} from min`}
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
          from[1]
          <input
            aria-label={`${target} from max`}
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
          to[0]
          <EndpointField
            label={`${target} to start`}
            value={mapping.to[0]}
            onValue={(value) =>
              onValue({ ...mapping, to: [value, mapping.to[1]] as CompositionResponseRange })
            }
          />
        </label>
        <label className="block text-[11px]">
          to[1]
          <EndpointField
            label={`${target} to end`}
            value={mapping.to[1]}
            onValue={(value) =>
              onValue({ ...mapping, to: [mapping.to[0], value] as CompositionResponseRange })
            }
          />
        </label>
      </div>
      <div className="space-y-1">
        <div className="flex items-center justify-between text-[11px]">
          <span>Curve ({stops.length})</span>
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
                Add curve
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
                  Add stop
                </button>
                <button
                  type="button"
                  className={buttonClass}
                  onClick={() => onValue({ ...mapping, curve: undefined })}
                >
                  Clear curve
                </button>
              </>
            )}
          </div>
        </div>
        {stops.map((stop, index) => (
          <div key={index} className="grid grid-cols-4 gap-1">
            <input
              aria-label={`${target} curve stop ${index} t`}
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
              aria-label={`${target} curve stop ${index} value`}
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
              aria-label={`${target} curve stop ${index} mode`}
              className={fieldClass}
              value={stop.mode}
              onChange={(event) =>
                updateStop(index, { mode: event.currentTarget.value as 'linear' | 'smooth' })
              }
            >
              <option value="linear">linear</option>
              <option value="smooth">smooth</option>
            </select>
            <button
              type="button"
              className={buttonClass}
              disabled={stops.length <= 1}
              onClick={() =>
                onValue({ ...mapping, curve: stops.filter((_, i) => i !== index) })
              }
            >
              ×
            </button>
          </div>
        ))}
      </div>
    </div>
  );
}

export function CompositionContractPanel({
  tabId,
  id,
  data,
  project,
  selection,
  onError,
}: {
  tabId: string;
  id: string;
  data: CompositionData;
  project: AuthoringProject;
  selection: string[] | null;
  onError: (message: string | null) => void;
}) {
  const [draft, setDraft] = useState<{ base: CompositionData; next: CompositionData } | null>(null);
  const [inputName, setInputName] = useState('');
  const [signalName, setSignalName] = useState('');
  const [fieldName, setFieldName] = useState('');
  const [activeSignal, setActiveSignal] = useState('');
  const [bindingInput, setBindingInput] = useState('');
  const [bindingTarget, setBindingTarget] = useState('');
  const [busy, setBusy] = useState(false);
  const next = draft?.next ?? data;
  const update = (value: CompositionData) =>
    setDraft((previous) => ({ base: previous?.base ?? data, next: value }));
  const selected =
    selection &&
    spatialChildren(next.nodes, selection.slice(0, -1))?.find(
      (node) => node.id === selection.at(-1),
    );
  const selectedInput = next.inputs?.[bindingInput];
  const directTargets =
    selected && selectedInput ? bindingTargets(selected, selectedInput, project) : [];
  const mappedTargets =
    selected && selectedInput ? responseMappingTargets(selected, selectedInput, project) : [];
  const targets = [
    ...new Set([...directTargets, ...mappedTargets.map((entry) => entry.target)]),
  ];
  const isNumericInput = selectedInput?.type === 'number' || selectedInput?.type === 'integer';
  const updateNode = (edit: (node: StageNodeData) => StageNodeData) => {
    if (selection && selected) update(editContractNode(next, selection, edit));
  };
  async function apply() {
    if (!draft) return true;
    if (busy) return false;
    setBusy(true);
    try {
      await commitCompositionData(id, draft.base, draft.next, 'Edit Composition contract');
      setDraft(null);
      onError(null);
      return true;
    } catch (error) {
      onError(error instanceof Error ? error.message : String(error));
      return false;
    } finally {
      setBusy(false);
    }
  }
  useEditorDraftDirty(tabId, !!draft, {
    key: tabId + ':composition-contract',
    label: 'Composition Contract',
    apply,
    discard: () => setDraft(null),
  });
  return (
    <details className="space-y-2 border-b pb-3">
      <summary className="cursor-pointer text-xs font-medium">
        {selection ? 'Node bindings' : 'Composition Contract'}
        {draft ? ' · draft' : ''}
      </summary>
      <fieldset disabled={busy} className="space-y-3">
        {!selection && (
          <>
            <h3 className="text-xs font-semibold">Input declarations</h3>
            <div className="flex gap-1">
              <input
                aria-label="New input name"
                className={fieldClass}
                value={inputName}
                onChange={(event) => setInputName(event.currentTarget.value)}
              />
              <button
                type="button"
                className={buttonClass}
                disabled={!validName(inputName) || Object.hasOwn(next.inputs ?? {}, inputName)}
                onClick={() => {
                  update({
                    ...next,
                    inputs: { ...next.inputs, [inputName]: { type: 'boolean', default: false } },
                  });
                  setInputName('');
                }}
              >
                Add input
              </button>
            </div>
            {Object.entries(next.inputs ?? {}).map(([name, input]) => (
              <details key={name} className="space-y-2 rounded border p-2">
                <summary className="cursor-pointer text-xs">
                  {name} · {input.type}
                </summary>
                <InputDeclarationFields
                  name={name}
                  input={input}
                  data={next}
                  project={project}
                  onValue={(value) =>
                    update({ ...next, inputs: { ...next.inputs, [name]: value } })
                  }
                />
                <button
                  type="button"
                  className={buttonClass}
                  onClick={() => {
                    const inputs = { ...next.inputs };
                    delete inputs[name];
                    update({ ...next, inputs });
                  }}
                >
                  Remove {name}
                </button>
              </details>
            ))}
            <CompositionSurfaceFields
              data={next}
              project={project}
              onChange={(surfaces) =>
                update({ ...next, surfaces: Object.keys(surfaces).length ? surfaces : undefined })
              }
            />
            <h3 className="text-xs font-semibold">Signals</h3>
            <div className="flex gap-1">
              <input
                aria-label="New signal name"
                className={fieldClass}
                value={signalName}
                onChange={(event) => setSignalName(event.currentTarget.value)}
              />
              <button
                type="button"
                className={buttonClass}
                disabled={!validName(signalName) || Object.hasOwn(next.signals ?? {}, signalName)}
                onClick={() => {
                  update({ ...next, signals: { ...next.signals, [signalName]: {} } });
                  setActiveSignal(signalName);
                  setSignalName('');
                }}
              >
                Add signal
              </button>
            </div>
            <select
              aria-label="Signal declaration"
              className={fieldClass}
              value={activeSignal}
              onChange={(event) => setActiveSignal(event.currentTarget.value)}
            >
              <option value="">Select signal</option>
              {Object.keys(next.signals ?? {}).map((name) => (
                <option key={name}>{name}</option>
              ))}
            </select>
            {activeSignal && next.signals?.[activeSignal] && (
              <>
                <div className="flex gap-1">
                  <input
                    aria-label="New signal field name"
                    className={fieldClass}
                    value={fieldName}
                    onChange={(event) => setFieldName(event.currentTarget.value)}
                  />
                  <button
                    type="button"
                    className={buttonClass}
                    disabled={
                      !validName(fieldName) || Object.hasOwn(next.signals[activeSignal]!, fieldName)
                    }
                    onClick={() => {
                      update({
                        ...next,
                        signals: {
                          ...next.signals,
                          [activeSignal]: {
                            ...next.signals?.[activeSignal],
                            [fieldName]: { type: 'boolean' },
                          },
                        },
                      });
                      setFieldName('');
                    }}
                  >
                    Add field
                  </button>
                </div>
                {Object.entries(next.signals[activeSignal]!).map(([name, type]) => (
                  <div key={name} className="space-y-1">
                    <span className="text-xs">{name}</span>
                    <TypeFields
                      label={name + ' signal type'}
                      project={project}
                      value={type}
                      onValue={(value) =>
                        update({
                          ...next,
                          signals: {
                            ...next.signals,
                            [activeSignal]: { ...next.signals?.[activeSignal], [name]: value },
                          },
                        })
                      }
                    />
                    <button
                      type="button"
                      className={buttonClass}
                      onClick={() => {
                        const fields = { ...next.signals?.[activeSignal] };
                        delete fields[name];
                        update({ ...next, signals: { ...next.signals, [activeSignal]: fields } });
                      }}
                    >
                      Remove field {name}
                    </button>
                  </div>
                ))}
                <button
                  type="button"
                  className={buttonClass}
                  onClick={() => {
                    const signals = { ...next.signals };
                    delete signals[activeSignal];
                    update({ ...next, signals });
                    setActiveSignal('');
                  }}
                >
                  Remove signal {activeSignal}
                </button>
              </>
            )}
          </>
        )}
        {selected && (
          <div className="space-y-2">
            <h3 className="text-xs font-semibold">Bindings · {selected.id}</h3>
            {Object.entries(selected.bindings ?? {}).map(([target, rawBinding]) => {
              const binding = rawBinding as CompositionBinding;
              const name = compositionBindingInput(binding);
              const input = next.inputs?.[name];
              const mappedKind =
                input &&
                responseMappingTargets(selected, input, project).find(
                  (entry) => entry.target === target,
                )?.kind;
              const canMap = Boolean(mappedKind);
              return (
                <div key={target} className="space-y-1 text-xs">
                  <div className="flex flex-wrap items-center gap-1">
                    <span>
                      {target} ← {name}
                    </span>
                    {typeof binding === 'string' && canMap && mappedKind && (
                      <button
                        type="button"
                        className={buttonClass}
                        onClick={() =>
                          updateNode((node) => ({
                            ...node,
                            bindings: {
                              ...node.bindings,
                              [target]: {
                                input: name,
                                from: [0, 1],
                                to: defaultRange(mappedKind),
                              },
                            },
                          }))
                        }
                      >
                        Map range {target}
                      </button>
                    )}
                    {typeof binding !== 'string' &&
                      input &&
                      bindingTargets(selected, input, project).includes(target) && (
                        <button
                          type="button"
                          className={buttonClass}
                          onClick={() =>
                            updateNode((node) => ({
                              ...node,
                              bindings: { ...node.bindings, [target]: name },
                            }))
                          }
                        >
                          Use direct {target}
                        </button>
                      )}
                    <button
                      type="button"
                      className={buttonClass}
                      onClick={() =>
                        updateNode((node) => {
                          const bindings = { ...node.bindings };
                          delete bindings[target];
                          return { ...node, bindings };
                        })
                      }
                    >
                      Remove binding {target}
                    </button>
                  </div>
                  {typeof binding !== 'string' && (
                    <ResponseMappingFields
                      target={target}
                      mapping={binding}
                      onValue={(updated) =>
                        updateNode((node) => ({
                          ...node,
                          bindings: { ...node.bindings, [target]: updated },
                        }))
                      }
                    />
                  )}
                </div>
              );
            })}
            <select
              aria-label="Binding input"
              className={fieldClass}
              value={bindingInput}
              onChange={(event) => {
                setBindingInput(event.currentTarget.value);
                setBindingTarget('');
              }}
            >
              <option value="">Select input</option>
              {Object.keys(next.inputs ?? {}).map((name) => (
                <option key={name}>{name}</option>
              ))}
            </select>
            <select
              aria-label="Binding target"
              className={fieldClass}
              value={bindingTarget}
              onChange={(event) => setBindingTarget(event.currentTarget.value)}
            >
              <option value="">Select target</option>
              {targets.map((target) => (
                <option key={target}>{target}</option>
              ))}
            </select>
            <button
              type="button"
              className={buttonClass}
              disabled={!targets.includes(bindingTarget)}
              onClick={() => {
                const mapped = mappedTargets.find((entry) => entry.target === bindingTarget);
                const useDirect = directTargets.includes(bindingTarget);
                const nextBinding: CompositionBinding =
                  useDirect || !isNumericInput || !mapped
                    ? bindingInput
                    : {
                        input: bindingInput,
                        from: [0, 1],
                        to: defaultRange(mapped.kind),
                      };
                updateNode((node) => ({
                  ...node,
                  bindings: { ...node.bindings, [bindingTarget]: nextBinding },
                }));
              }}
            >
              Bind input
            </button>
            {selected.inputRegion && (
              <SignalEmissionFields
                data={next}
                node={selected}
                project={project}
                onValue={(signal) =>
                  updateNode((node) => ({ ...node, inputRegion: { ...node.inputRegion!, signal } }))
                }
              />
            )}
          </div>
        )}
        {draft && (
          <div className="flex gap-2">
            <button type="button" className={buttonClass} onClick={() => void apply()}>
              Apply contract
            </button>
            <button type="button" className={buttonClass} onClick={() => setDraft(null)}>
              Discard draft
            </button>
          </div>
        )}
      </fieldset>
    </details>
  );
}
