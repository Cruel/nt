import { createContext, useContext, useRef, useState, type ReactNode } from 'react';
import { useTranslation } from 'react-i18next';
import { Diamond } from 'lucide-react';
import { cn } from '@/lib/utils';
import { Button } from '@/components/ui/button';
import {
  DropdownMenu,
  DropdownMenuContent,
  DropdownMenuItem,
  DropdownMenuSeparator,
  DropdownMenuSub,
  DropdownMenuSubContent,
  DropdownMenuSubTrigger,
  DropdownMenuTrigger,
} from '@/components/ui/dropdown-menu';
import { useEditorDraftDirty } from '@/workbench/draft-dirty-store';
import {
  compositionBindingInput,
  type CompositionBinding,
  type CompositionResponseMapping,
} from '../../../../shared/project-schema/authoring-composition-contract';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import { ResponseMappingFields } from '../ResponseMappingFields';
import {
  authoredParameter,
  initialMapping,
  mappingProblem,
  parameterInputChoices,
  parameterPatch,
  parameterPropertyChoices,
  parameterState,
  reactiveDriversWith,
  type ParameterInputChoice,
  type ParameterOwner,
  type ParameterSource,
  type ParameterValue,
} from '../parameter-control';

export interface StageParameterContextValue {
  owner: ParameterOwner;
  tabId: string;
  onCommit: (patch: Partial<StageNodeData>, label: string) => Promise<boolean>;
  onOpenInput: (name: string) => void;
  onOpenProperty: (id: string) => void;
}

/** Absent for read-only Nodes, which keeps their fields plain. */
export const StageParameterContext = createContext<StageParameterContextValue | null>(null);

interface ControlProps<V extends ParameterValue> {
  /** Address of the field, as bindings store it: `transform.position` or `inputs.Wind`. */
  path: string;
  label: string;
  value: V;
  /** Components that the field shows, which may be fewer than it stores. */
  components?: number;
  children: (field: { value: V; readOnly: boolean }) => ReactNode;
}

/** Shows where a numeric or vector field gets its value, with one menu to change that source. */
export function StageParameterControl<V extends ParameterValue>(props: ControlProps<V>) {
  const context = useContext(StageParameterContext);
  if (!context) return props.children({ value: props.value, readOnly: false });
  return <ActiveParameterControl {...props} context={context} />;
}

function ActiveParameterControl<V extends ParameterValue>({
  path,
  label,
  value,
  components = typeof value === 'number' ? 1 : value.length,
  children,
  context,
}: ControlProps<V> & { context: StageParameterContextValue }) {
  const { t } = useTranslation('workspace');
  const { owner, tabId, onCommit, onOpenInput, onOpenProperty } = context;
  const [open, setOpen] = useState(false);
  const [draft, setDraft] = useState<CompositionResponseMapping | null>(null);
  const root = useRef<HTMLDivElement>(null);
  const focusAfterClose = useRef<'field' | 'mapping' | null>(null);

  const state = parameterState(owner, path);
  const readOnly = state.binding !== undefined || state.property !== undefined;
  const shown = readOnly ? ((state.bound ?? value) as V) : value;
  const inputs = parameterInputChoices(owner, path, components);
  const properties = parameterPropertyChoices(owner, path);
  const drivers = reactiveDriversWith(owner.node, path);
  const boundInput = state.binding && compositionBindingInput(state.binding);
  const mappable = inputs.find((choice) => choice.name === boundInput && choice.mapped);
  const overridden = !state.binding && authoredParameter(owner.node, path) !== undefined;

  const describe = (source: ParameterSource): string => {
    switch (source.kind) {
      case 'input':
        return t(
          source.mapped
            ? 'stageInspector.parameter.source.mappedInput'
            : 'stageInspector.parameter.source.input',
          { name: source.input },
        );
      case 'property':
        return t('stageInspector.parameter.source.property', {
          name: properties.some((record) => record.id === source.property)
            ? owner.project.variables[source.property]!.label
            : t('stageInspector.compositionInstance.invalidPropertySource', {
                id: source.property,
              }),
        });
      case 'track':
        return t('stageInspector.parameter.source.track', { name: source.track });
      case 'additive-track':
        return t('stageInspector.parameter.source.additiveTrack', { name: source.track });
      case 'driver':
        return t('stageInspector.parameter.source.driver');
      case 'default':
        return t('stageInspector.parameter.source.default');
      default:
        return t('stageInspector.parameter.source.literal');
    }
  };
  const [winner, ...added] = state.sources.map(describe);
  const sourceText = [winner, ...added].join(' + ');
  const plain =
    state.sources.length === 1 && ['literal', 'default'].includes(state.sources[0]!.kind);

  const commit = (
    change: Parameters<typeof parameterPatch>[2],
    action: 'bind' | 'unbind' | 'reset',
  ) =>
    onCommit(
      parameterPatch(owner.node, path, change),
      t(`stageInspector.parameter.commands.${action}`, { label }),
    );
  const editMapping = (choice: ParameterInputChoice, binding?: CompositionBinding) => {
    focusAfterClose.current = 'mapping';
    setDraft(
      typeof binding === 'object'
        ? binding
        : initialMapping(
            choice.name,
            owner.composition!.inputs[choice.name]!,
            choice.mapped!,
            shown,
            choice.direct,
          ),
    );
  };
  const bindInput = (choice: ParameterInputChoice) => {
    if (choice.direct) void commit({ binding: choice.name }, 'bind');
    else editMapping(choice);
  };

  const problem = draft && mappingProblem(owner, path, draft);
  const applyMapping = async () => {
    if (!draft) return true;
    if (problem || !(await commit({ binding: draft }, 'bind'))) return false;
    setDraft(null);
    return true;
  };
  useEditorDraftDirty(tabId, !!draft, {
    key: `${tabId}:mapping:${JSON.stringify(owner.nodePath)}:${path}`,
    label: t('stageInspector.parameter.mapping.title', { label }),
    apply: applyMapping,
    discard: () => setDraft(null),
  });
  const draftDirect = inputs.some((choice) => choice.name === draft?.input && choice.direct);

  return (
    <div
      ref={root}
      data-parameter={path}
      className="space-y-0.5"
      onContextMenu={(event) => {
        // The mapping form keeps the usual text menu.
        if ((event.target as Element).closest('[data-parameter-mapping]')) return;
        event.preventDefault();
        event.stopPropagation();
        setOpen(true);
      }}
    >
      <div className="flex items-end gap-0.5">
        <div className="min-w-0 flex-1">{children({ value: shown, readOnly })}</div>
        <DropdownMenu open={open} onOpenChange={setOpen}>
          <DropdownMenuTrigger
            render={
              <button
                type="button"
                aria-label={t('stageInspector.parameter.menu', { label, source: sourceText })}
                title={sourceText}
                className="flex h-6 w-4 shrink-0 items-center justify-center rounded text-muted-foreground outline-none hover:text-foreground focus-visible:ring-1 focus-visible:ring-ring"
              />
            }
          >
            <Diamond
              className={cn('size-2.5', !plain && 'fill-current text-primary')}
              aria-hidden="true"
            />
          </DropdownMenuTrigger>
          <DropdownMenuContent
            align="end"
            className="w-auto min-w-48"
            finalFocus={() => {
              const target = focusAfterClose.current;
              focusAfterClose.current = null;
              if (!target) return true;
              return (
                root.current?.querySelector<HTMLElement>(
                  target === 'mapping' ? '[data-parameter-mapping] input' : 'input',
                ) ?? true
              );
            }}
          >
            {!readOnly && (
              <DropdownMenuItem
                onClick={() => {
                  focusAfterClose.current = 'field';
                }}
              >
                {t('stageInspector.parameter.setValue')}
              </DropdownMenuItem>
            )}
            {boundInput !== undefined && (
              <DropdownMenuItem onClick={() => onOpenInput(boundInput)}>
                {t('stageInspector.parameter.goToInput', { name: boundInput })}
              </DropdownMenuItem>
            )}
            {mappable && (
              <DropdownMenuItem onClick={() => editMapping(mappable, state.binding)}>
                {t('stageInspector.parameter.editMapping')}
              </DropdownMenuItem>
            )}
            {state.property !== undefined && (
              <DropdownMenuItem onClick={() => onOpenProperty(state.property!)}>
                {t('stageInspector.parameter.goToProperty')}
              </DropdownMenuItem>
            )}
            {readOnly && (
              <DropdownMenuItem onClick={() => void commit({ value: shown }, 'unbind')}>
                {t('stageInspector.parameter.unbind')}
              </DropdownMenuItem>
            )}
            {inputs.length + properties.length > 0 && <DropdownMenuSeparator />}
            {inputs.length > 0 && (
              <DropdownMenuSub>
                <DropdownMenuSubTrigger>
                  {t('stageInspector.parameter.bindInput')}
                </DropdownMenuSubTrigger>
                <DropdownMenuSubContent>
                  {inputs.map((choice) => (
                    <DropdownMenuItem
                      key={choice.name}
                      disabled={choice.name === boundInput}
                      onClick={() => bindInput(choice)}
                    >
                      {choice.label}
                    </DropdownMenuItem>
                  ))}
                </DropdownMenuSubContent>
              </DropdownMenuSub>
            )}
            {properties.length > 0 && (
              <DropdownMenuSub>
                <DropdownMenuSubTrigger>
                  {t('stageInspector.parameter.bindProperty')}
                </DropdownMenuSubTrigger>
                <DropdownMenuSubContent>
                  {properties.map((record) => (
                    <DropdownMenuItem
                      key={record.id}
                      disabled={record.id === state.property}
                      onClick={() =>
                        void commit({ value: { kind: 'property', property: record.id } }, 'bind')
                      }
                    >
                      {record.label}
                    </DropdownMenuItem>
                  ))}
                </DropdownMenuSubContent>
              </DropdownMenuSub>
            )}
            {(drivers || overridden) && <DropdownMenuSeparator />}
            {drivers && (
              <DropdownMenuItem
                onClick={() =>
                  void onCommit(
                    { reactiveDrivers: drivers },
                    t('stageInspector.parameter.commands.driver', { label }),
                  )
                }
              >
                {t('stageInspector.parameter.addDriver')}
              </DropdownMenuItem>
            )}
            {overridden && (
              <DropdownMenuItem onClick={() => void commit({}, 'reset')}>
                {t('stageInspector.parameter.reset')}
              </DropdownMenuItem>
            )}
          </DropdownMenuContent>
        </DropdownMenu>
      </div>
      {!plain && (
        <p
          data-parameter-source=""
          className="truncate text-[10px] text-primary"
          title={sourceText}
        >
          {sourceText}
        </p>
      )}
      {draft && (
        <div
          data-parameter-mapping=""
          role="group"
          aria-label={t('stageInspector.parameter.mapping.title', { label })}
          className="space-y-1"
          onKeyDown={(event) => {
            if (event.key !== 'Escape') return;
            event.stopPropagation();
            setDraft(null);
          }}
        >
          <ResponseMappingFields target={label} mapping={draft} onValue={setDraft} />
          {problem && (
            <p role="alert" className="text-[11px] text-destructive">
              {t(`stageInspector.parameter.mapping.problem.${problem}`)}
            </p>
          )}
          <div className="flex flex-wrap gap-1">
            <Button
              type="button"
              size="xs"
              disabled={Boolean(problem)}
              onClick={() => void applyMapping()}
            >
              {t('stageInspector.parameter.mapping.apply')}
            </Button>
            <Button type="button" size="xs" variant="ghost" onClick={() => setDraft(null)}>
              {t('stageInspector.parameter.mapping.cancel')}
            </Button>
            {draftDirect && typeof state.binding === 'object' && (
              <Button
                type="button"
                size="xs"
                variant="outline"
                onClick={() =>
                  void commit({ binding: draft.input }, 'bind').then((ok) => {
                    if (ok) setDraft(null);
                  })
                }
              >
                {t('stageInspector.parameter.mapping.remove')}
              </Button>
            )}
          </div>
        </div>
      )}
    </div>
  );
}
