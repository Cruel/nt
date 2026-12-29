import {
  createContext,
  useContext,
  useEffect,
  useRef,
  useState,
  type ReactNode,
  type RefObject,
} from 'react';
import { useTranslation } from 'react-i18next';
import { Diamond, Key } from 'lucide-react';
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
import type { MaterialApplicationParameterOverride } from '../../../../shared/project-schema/authoring-material-applications';
import { ResponseMappingFields } from '../ResponseMappingFields';
import { keyAt, keyedTrack, keyProblem, timeInTrack } from '../motion-record';
import { useMotionRecordStore } from '../motion-record-store';
import {
  animatableField,
  animateProblem,
  animateTrackChoices,
  fittingShapes,
  planAddToTrack,
  planAnimate,
  type MotionPlan,
} from '../motion-animate';
import {
  authoredParameter,
  initialMapping,
  mappingProblem,
  parameterInputChoices,
  parameterPatch,
  parameterPropertyChoices,
  parameterResettable,
  parameterState,
  reactiveDriversWith,
  type ParameterInputChoice,
  type ParameterOwner,
  type ParameterSource,
} from '../parameter-control';

export interface StageParameterContextValue {
  owner: ParameterOwner;
  tabId: string;
  onCommit: (patch: Partial<StageNodeData>, label: string) => Promise<boolean>;
  /** Saves new motion in one step, then opens its lane. */
  onAnimate: (plan: () => MotionPlan, label: string) => Promise<boolean>;
  /** Keys the shown value of a field in one of the owner's inline tracks. */
  onKey: (path: string, track: string, label: string) => void;
  /** Names the timeline of the owner in the record store. */
  recordKey: string;
  onOpenInput: (name: string) => void;
  onOpenProperty: (id: string) => void;
  /** A field to open and focus once. Its section opens first, so the field may mount later. */
  reveal?: { path: string } | null;
  onRevealed?: () => void;
}

/** Absent for read-only Nodes, which keeps their fields plain. */
export const StageParameterContext = createContext<StageParameterContextValue | null>(null);

/** Sources that a value stores in itself, such as the Property or facet of a Material Parameter. */
export interface ParameterOwnSources {
  /** Names the current source, unless the value is a literal. */
  current?: string;
  /** What the current source supplies, in the shape that the field stores, when it is known. */
  value?: unknown;
  /** Replaces the current source with a literal. */
  onUnbind: () => void;
  groups: readonly {
    label: string;
    items: readonly { id: string; label: string; current: boolean; onSelect: () => void }[];
  }[];
}

interface ControlProps<V> {
  /** Address of the field, as bindings store it: `transform.position` or `inputs.Wind`. */
  path: string;
  label: string;
  /** The value in the shape that the field stores. */
  value: V;
  /** Components that a vector field shows, which may be fewer than it stores. */
  components?: number;
  own?: ParameterOwnSources;
  /** False for a value that shares this editor but that no binding can address. */
  bindable?: boolean;
  /** Leaves the source to the menu's name, for a field in a tight row. */
  compact?: boolean;
  children: (field: { value: V; readOnly: boolean }) => ReactNode;
}

/** Shows where a field gets its value, with one menu to change that source. */
export function StageParameterControl<V>(props: ControlProps<V>) {
  const context = useContext(StageParameterContext);
  if (context && props.bindable !== false)
    return <ActiveParameterControl {...props} context={context} />;
  const { own, value, children } = props;
  // Without a binding, a value may still choose its own source.
  return own ? <OwnSourceControl {...props} own={own} /> : children({ value, readOnly: false });
}

function OwnSourceControl<V>({
  path,
  label,
  value,
  own,
  compact,
  children,
}: ControlProps<V> & { own: ParameterOwnSources }) {
  const { t } = useTranslation('workspace');
  const [open, setOpen] = useState(false);
  const root = useRef<HTMLDivElement>(null);
  const readOnly = own.current !== undefined;
  return (
    <SourceMenu
      root={root}
      path={path}
      label={label}
      text={own.current ?? t('stageInspector.parameter.source.literal')}
      plain={!readOnly}
      compact={compact}
      open={open}
      onOpenChange={setOpen}
      field={children({ value, readOnly })}
    >
      {readOnly && (
        <DropdownMenuItem onClick={own.onUnbind}>
          {t('stageInspector.parameter.unbind')}
        </DropdownMenuItem>
      )}
      <OwnSourceItems own={own} />
    </SourceMenu>
  );
}

function OwnSourceItems({ own }: { own: ParameterOwnSources }) {
  return own.groups.map(
    ({ label, items }) =>
      items.length > 0 && (
        <DropdownMenuSub key={label}>
          <DropdownMenuSubTrigger>{label}</DropdownMenuSubTrigger>
          <DropdownMenuSubContent>
            {items.map((item) => (
              <DropdownMenuItem key={item.id} disabled={item.current} onClick={item.onSelect}>
                {item.label}
              </DropdownMenuItem>
            ))}
          </DropdownMenuSubContent>
        </DropdownMenuSub>
      ),
  );
}

function SourceMenu({
  root,
  path,
  label,
  text,
  plain,
  compact = false,
  open,
  onOpenChange,
  finalFocus,
  field,
  action,
  footer,
  children,
}: {
  root: RefObject<HTMLDivElement | null>;
  path: string;
  label: string;
  text: string;
  plain: boolean;
  compact?: boolean;
  open: boolean;
  onOpenChange: (open: boolean) => void;
  finalFocus?: () => HTMLElement | true;
  field: ReactNode;
  action?: ReactNode;
  footer?: ReactNode;
  children: ReactNode;
}) {
  const { t } = useTranslation('workspace');
  return (
    <div
      ref={root}
      data-parameter={path}
      className="min-w-0 space-y-0.5"
      onContextMenu={(event) => {
        // The mapping form keeps the usual text menu.
        if ((event.target as Element).closest('[data-parameter-mapping]')) return;
        event.preventDefault();
        event.stopPropagation();
        onOpenChange(true);
      }}
    >
      <div className="flex items-end gap-0.5">
        <div data-parameter-field="" className="min-w-0 flex-1">
          {field}
        </div>
        {action}
        <DropdownMenu open={open} onOpenChange={onOpenChange}>
          <DropdownMenuTrigger
            render={
              <button
                type="button"
                data-parameter-menu=""
                aria-label={t('stageInspector.parameter.menu', { label, source: text })}
                title={text}
                className="flex h-6 w-4 shrink-0 items-center justify-center rounded text-muted-foreground outline-none hover:text-foreground focus-visible:ring-1 focus-visible:ring-ring"
              />
            }
          >
            <Diamond
              className={cn('size-2.5', !plain && 'fill-current text-primary')}
              aria-hidden="true"
            />
          </DropdownMenuTrigger>
          <DropdownMenuContent align="end" className="w-auto min-w-48" finalFocus={finalFocus}>
            {children}
          </DropdownMenuContent>
        </DropdownMenu>
      </div>
      {!plain && !compact && (
        <p data-parameter-source="" className="truncate text-[10px] text-primary" title={text}>
          {text}
        </p>
      )}
      {footer}
    </div>
  );
}

function ActiveParameterControl<V>({
  path,
  label,
  value,
  components = Array.isArray(value) ? value.length : 1,
  own,
  compact,
  children,
  context,
}: ControlProps<V> & { context: StageParameterContextValue }) {
  const { t } = useTranslation('workspace');
  const { owner, tabId, onCommit, onAnimate, onOpenInput, onOpenProperty, reveal, onRevealed } =
    context;
  const [open, setOpen] = useState(false);
  const [draft, setDraft] = useState<CompositionResponseMapping | null>(null);
  const root = useRef<HTMLDivElement>(null);
  const focusAfterClose = useRef<'field' | 'mapping' | null>(null);

  const state = parameterState(owner, path);
  const bound = state.binding !== undefined || state.property !== undefined;
  // A binding hides the source that the value stores.
  const ownSource = state.binding === undefined ? own?.current : undefined;
  const readOnly = bound || ownSource !== undefined;
  const shown = bound ? ((state.bound ?? value) as V) : value;
  const inputs = parameterInputChoices(owner, path, components);
  const properties = parameterPropertyChoices(owner, path);
  const drivers = reactiveDriversWith(owner.node, path);
  const boundInput = state.binding && compositionBindingInput(state.binding);
  const mappable = inputs.find((choice) => choice.name === boundInput && choice.mapped);
  const overridden =
    !state.binding &&
    parameterResettable(owner.node, path) &&
    authoredParameter(owner.node, path) !== undefined;

  const revealed = reveal?.path === path;
  useEffect(() => {
    if (!revealed) return;
    const menu = root.current?.querySelector<HTMLElement>('[data-parameter-menu]');
    menu?.scrollIntoView?.({ block: 'nearest' });
    menu?.focus();
    onRevealed?.();
  }, [revealed, onRevealed]);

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
          name: owner.project.variables[source.property]
            ? owner.project.variables[source.property]!.label
            : t('stageInspector.compositionInstance.invalidPropertySource', {
                id: source.property,
              }),
        });
      case 'facet':
        return t('stageInspector.parameter.source.facet', { name: source.facet });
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
    <SourceMenu
      root={root}
      path={path}
      label={label}
      text={sourceText}
      plain={plain}
      compact={compact}
      open={open}
      onOpenChange={setOpen}
      finalFocus={() => {
        const target = focusAfterClose.current;
        focusAfterClose.current = null;
        if (!target) return true;
        return (
          root.current?.querySelector<HTMLElement>(
            target === 'mapping'
              ? '[data-parameter-mapping] input'
              : '[data-parameter-field] :is(input, select, textarea, button, [role=switch])',
          ) ?? true
        );
      }}
      field={children({ value: shown, readOnly })}
      action={<KeyButton context={context} path={path} label={label} />}
      footer={
        <>
          <RecordNote context={context} path={path} />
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
        </>
      }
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
        <DropdownMenuItem
          onClick={() => (ownSource ? own!.onUnbind() : void commit({ value: shown }, 'unbind'))}
        >
          {t('stageInspector.parameter.unbind')}
        </DropdownMenuItem>
      )}
      {inputs.length + properties.length > 0 && <DropdownMenuSeparator />}
      {inputs.length > 0 && (
        <DropdownMenuSub>
          <DropdownMenuSubTrigger>{t('stageInspector.parameter.bindInput')}</DropdownMenuSubTrigger>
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
      {own && <OwnSourceItems own={own} />}
      <AnimateItems
        owner={owner}
        path={path}
        label={label}
        value={ownSource === undefined ? shown : own?.value}
        onAnimate={onAnimate}
      />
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
    </SourceMenu>
  );
}

/** Keys an animated field at the playhead. It shows a filled diamond on an existing key. */
function KeyButton({
  context: { owner, recordKey, onKey },
  path,
  label,
}: {
  context: StageParameterContextValue;
  path: string;
  label: string;
}) {
  const { t } = useTranslation('workspace');
  const selected = useMotionRecordStore((state) => state.timelines[recordKey]?.track ?? null);
  const track = keyedTrack(owner, path, selected);
  // The playhead moves every frame, so only its effect on this button causes a render.
  const status = useMotionRecordStore((state) => {
    if (!track) return null;
    const time = timeInTrack(owner, track, state.timelines[recordKey]?.timeMs ?? 0);
    return (
      keyProblem(owner, path, track, time) ??
      (keyAt(track, owner.nodePath, path, time) ? 'update' : 'add')
    );
  });
  if (!track || !status) return null;
  const problem = status === 'add' || status === 'update' ? null : status;
  const name = problem
    ? t(`motionRecord.reason.${problem}`)
    : t(`motionRecord.key.${status}`, { label, track: track.id });
  return (
    <button
      type="button"
      data-parameter-key=""
      aria-label={problem ? t('motionRecord.key.add', { label, track: track.id }) : name}
      aria-disabled={!!problem}
      title={name}
      className="flex h-6 w-4 shrink-0 items-center justify-center rounded text-muted-foreground outline-none hover:text-foreground focus-visible:ring-1 focus-visible:ring-ring aria-disabled:opacity-40"
      onClick={() => {
        if (!problem) onKey(path, track.id, t('motionRecord.key.command', { label }));
      }}
    >
      <Key
        className={cn('size-3', status === 'update' && 'fill-current text-primary')}
        aria-hidden="true"
      />
    </button>
  );
}

/** Tells the artist in advance that Record cannot take this field. */
function RecordNote({
  context: { owner, recordKey },
  path,
}: {
  context: StageParameterContextValue;
  path: string;
}) {
  const { t } = useTranslation('workspace');
  const problem = useMotionRecordStore((state) => {
    const timeline = state.timelines[recordKey];
    const track =
      timeline?.recording && owner.motionTracks.find((item) => item.id === timeline.track);
    return track
      ? keyProblem(owner, path, track, timeInTrack(owner, track, timeline.timeMs))
      : null;
  });
  return (
    problem && (
      <p role="note" className="text-[10px] text-muted-foreground">
        {t('motionRecord.notRecorded', { reason: t(`motionRecord.reason.${problem}`) })}
      </p>
    )
  );
}

/** Offers motion for a field that a Motion Track can write, and nothing for any other field. */
function AnimateItems({
  owner,
  path,
  label,
  value,
  onAnimate,
}: {
  owner: ParameterOwner;
  path: string;
  label: string;
  value: unknown;
  onAnimate: StageParameterContextValue['onAnimate'];
}) {
  const { t } = useTranslation('workspace');
  const field = animatableField(owner, path, value);
  // The engine computes a facet, so its current value is unknown here.
  const authored = authoredParameter(owner.node, path) as
    | Partial<MaterialApplicationParameterOverride>
    | undefined;
  if (!field && authored?.source?.kind === 'standard-facet')
    return (
      <DropdownMenuItem disabled>{t('stageInspector.parameter.animate.facet')}</DropdownMenuItem>
    );
  if (!field) return null;
  const problem = animateProblem(owner, path);
  const tracks = animateTrackChoices(owner, path, field);
  const command = t('stageInspector.parameter.commands.animate', { label });
  return (
    <>
      <DropdownMenuSeparator />
      <DropdownMenuSub>
        <DropdownMenuSubTrigger>
          {t('stageInspector.parameter.animate.title')}
        </DropdownMenuSubTrigger>
        <DropdownMenuSubContent className="max-w-72">
          {problem && (
            <p role="note" className="px-2 py-1 text-[11px] text-muted-foreground">
              {t(`stageInspector.parameter.animate.${problem}`)}
            </p>
          )}
          {fittingShapes(field, owner.space).map((shape) => (
            <DropdownMenuItem
              key={shape}
              disabled={!!problem}
              onClick={() => void onAnimate(() => planAnimate(owner, path, field, shape), command)}
            >
              {t(`stageInspector.parameter.animate.${shape}`)}
            </DropdownMenuItem>
          ))}
          {tracks.length > 0 && <DropdownMenuSeparator />}
          {tracks.map((track) => (
            <DropdownMenuItem
              key={track.id}
              disabled={!!track.problem}
              onClick={() =>
                void onAnimate(() => planAddToTrack(owner, path, field, track.id), command)
              }
            >
              <span>
                {t('stageInspector.parameter.animate.addTo', { name: track.id })}
                {track.problem && (
                  <span className="block text-[11px]">
                    {t(`stageInspector.parameter.animate.${track.problem}`)}
                  </span>
                )}
              </span>
            </DropdownMenuItem>
          ))}
        </DropdownMenuSubContent>
      </DropdownMenuSub>
    </>
  );
}

/** True while a field below one of these addresses waits to be focused. */
export function useParameterReveal(prefixes: readonly string[] | undefined): boolean {
  const path = useContext(StageParameterContext)?.reveal?.path;
  return !!path && !!prefixes?.some((prefix) => path.startsWith(prefix));
}
