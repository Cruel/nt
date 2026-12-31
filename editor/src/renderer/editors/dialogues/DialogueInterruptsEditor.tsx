import { useTranslation } from 'react-i18next';
import { RecursiveConditionEditor } from '@/components/conditions/ConditionEditor';
import { GameplayCommandListEditor } from '@/components/gameplay-commands/GameplayCommandEditor';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { Switch } from '@/components/ui/switch';
import type { AuthoringEditorProject } from '@/editors/interactions/InteractionProgramEditor';
import {
  dialogueInterruptContinuationsValues,
  dialogueInterruptPayloadTypeValues,
  type DialogueBlockData,
  type DialogueConditionData,
  type DialogueData,
  type DialogueInterruptData,
  type DialogueInterruptRouteData,
  type DialogueSequenceBlockData,
} from '../../../shared/project-schema/authoring-dialogues';
import { inlineTextContent, type TextContent } from '../../../shared/project-schema/authoring-flow';
import { parseLayoutData } from '../../../shared/project-schema/authoring-layouts';

export type InterruptContinuationsPolicy = (typeof dialogueInterruptContinuationsValues)[number];
export type DialogueInterruptOverrideData = NonNullable<
  DialogueSequenceBlockData['interrupts']
>[number];

function nextUniqueId(existing: readonly string[], prefix: string): string {
  const taken = new Set(existing);
  let index = 1;
  while (taken.has(`${prefix}-${index}`)) index += 1;
  return `${prefix}-${index}`;
}

function inlineText(value: TextContent | undefined): string {
  if (!value) return '';
  if (value.source.kind === 'inline') return value.source.text;
  if (value.source.kind === 'localized') return value.source.key;
  return value.source.source;
}

function updateText(current: TextContent | undefined, next: string): TextContent | undefined {
  if (!next) return undefined;
  if (!current) return inlineTextContent(next);
  if (current.source.kind === 'inline')
    return { ...current, source: { kind: 'inline', text: next } };
  if (current.source.kind === 'localized')
    return { ...current, source: { kind: 'localized', key: next } };
  return { ...current, source: { kind: 'lua-expression', source: next } };
}

function allRouteIds(data: DialogueData): string[] {
  const ids: string[] = [];
  for (const interrupt of data.interrupts ?? []) {
    for (const route of interrupt.routes) ids.push(route.id);
  }
  for (const block of data.blocks) {
    if (block.type !== 'sequence') continue;
    for (const item of block.interrupts ?? []) {
      for (const route of item.routes ?? []) ids.push(route.id);
    }
    for (const segment of block.segments) {
      if (segment.type !== 'line') continue;
      for (const item of segment.interrupts ?? []) {
        for (const route of item.routes ?? []) ids.push(route.id);
      }
    }
  }
  return ids;
}

export function InterruptContinuationsSelect({
  value,
  onChange,
}: {
  value: InterruptContinuationsPolicy | undefined;
  onChange: (next: InterruptContinuationsPolicy) => void;
}) {
  const { t } = useTranslation('workspace');
  return (
    <Label>
      {t('dialogueInterrupts.continuations.label')}
      <Select
        value={value ?? 'preserve'}
        onValueChange={(next) => onChange(String(next) as InterruptContinuationsPolicy)}
      >
        {dialogueInterruptContinuationsValues.map((policy) => (
          <SelectItem key={policy} value={policy}>
            {t(`dialogueInterrupts.continuations.${policy}`)}
          </SelectItem>
        ))}
      </Select>
    </Label>
  );
}

function InterruptRoutesEditor({
  routes,
  data,
  runtimeBlocks,
  project,
  onChange,
}: {
  routes: readonly DialogueInterruptRouteData[];
  data: DialogueData;
  runtimeBlocks: readonly DialogueBlockData[];
  project: AuthoringEditorProject;
  onChange: (next: DialogueInterruptRouteData[]) => void;
}) {
  const { t } = useTranslation('workspace');
  const fallbackBlockId = runtimeBlocks[0]?.id ?? data.entryBlockId;

  function addRoute() {
    const id = nextUniqueId(allRouteIds(data), 'route');
    onChange([
      ...routes,
      {
        id,
        effects: [],
        dismissSource: false,
        canReturn: false,
        target: { kind: 'block', blockId: fallbackBlockId },
      },
    ]);
  }

  function updateRoute(index: number, patch: Partial<DialogueInterruptRouteData>) {
    onChange(routes.map((route, i) => (i === index ? { ...route, ...patch } : route)));
  }

  function moveRoute(index: number, delta: number) {
    const target = index + delta;
    if (target < 0 || target >= routes.length) return;
    const next = [...routes];
    const [item] = next.splice(index, 1);
    next.splice(target, 0, item!);
    onChange(next);
  }

  return (
    <div className="space-y-2">
      <div className="flex items-center justify-between gap-2">
        <span className="text-xs font-medium">{t('dialogueInterrupts.routes')}</span>
        <Button type="button" size="sm" variant="outline" onClick={addRoute}>
          {t('dialogueInterrupts.addRoute')}
        </Button>
      </div>
      {routes.map((route, index) => (
        <div key={`${route.id}-${index}`} className="space-y-2 rounded border p-2">
          <div className="flex items-center justify-between gap-1">
            <Input
              aria-label={t('dialogueInterrupts.routeId')}
              value={route.id}
              onChange={(event) => updateRoute(index, { id: event.currentTarget.value })}
            />
            <Button type="button" size="sm" variant="outline" onClick={() => moveRoute(index, -1)}>
              {t('dialogueInterrupts.moveUp')}
            </Button>
            <Button type="button" size="sm" variant="outline" onClick={() => moveRoute(index, 1)}>
              {t('dialogueInterrupts.moveDown')}
            </Button>
            <Button
              type="button"
              size="sm"
              variant="ghost"
              onClick={() => onChange(routes.filter((_, i) => i !== index))}
            >
              {t('dialogueInterrupts.remove')}
            </Button>
          </div>
          <div className="flex flex-wrap gap-4">
            <label className="flex items-center gap-2 text-xs">
              <Switch
                checked={route.dismissSource ?? false}
                onCheckedChange={(checked) => updateRoute(index, { dismissSource: checked })}
              />
              {t('dialogueInterrupts.dismissSource')}
            </label>
            <label className="flex items-center gap-2 text-xs">
              <Switch
                checked={route.canReturn ?? false}
                onCheckedChange={(checked) => updateRoute(index, { canReturn: checked })}
              />
              {t('dialogueInterrupts.canReturn')}
            </label>
          </div>
          <div className="grid gap-2 sm:grid-cols-2">
            <Label>
              {t('dialogueInterrupts.targetKind')}
              <Select
                value={route.target.kind}
                onValueChange={(value) => {
                  if (String(value) === 'handoff') {
                    updateRoute(index, {
                      target: { kind: 'handoff', resumeBlockId: fallbackBlockId },
                    });
                  } else {
                    updateRoute(index, {
                      target: { kind: 'block', blockId: fallbackBlockId },
                    });
                  }
                }}
              >
                <SelectItem value="block">{t('dialogueInterrupts.targetBlock')}</SelectItem>
                <SelectItem value="handoff">{t('dialogueInterrupts.targetHandoff')}</SelectItem>
              </Select>
            </Label>
            <Label>
              {route.target.kind === 'block'
                ? t('dialogueInterrupts.targetBlockId')
                : t('dialogueInterrupts.resumeBlockId')}
              <Select
                value={
                  route.target.kind === 'block' ? route.target.blockId : route.target.resumeBlockId
                }
                onValueChange={(value) => {
                  const id = String(value);
                  updateRoute(index, {
                    target:
                      route.target.kind === 'block'
                        ? { ...route.target, blockId: id }
                        : { ...route.target, resumeBlockId: id },
                  });
                }}
              >
                {runtimeBlocks.map((block) => (
                  <SelectItem key={block.id} value={block.id}>
                    {block.label}
                  </SelectItem>
                ))}
              </Select>
            </Label>
          </div>
          <div className="space-y-1 rounded border p-2">
            <Label className="text-xs">{t('dialogueInterrupts.condition')}</Label>
            {route.condition ? (
              <>
                <RecursiveConditionEditor
                  value={route.condition}
                  project={project}
                  onChange={(condition: DialogueConditionData) =>
                    updateRoute(index, { condition })
                  }
                />
                <Button
                  type="button"
                  size="sm"
                  variant="ghost"
                  onClick={() => updateRoute(index, { condition: undefined })}
                >
                  {t('dialogueInterrupts.removeCondition')}
                </Button>
              </>
            ) : (
              <Button
                type="button"
                size="sm"
                variant="outline"
                onClick={() => updateRoute(index, { condition: { kind: 'always' } })}
              >
                {t('dialogueInterrupts.addCondition')}
              </Button>
            )}
          </div>
          <div className="space-y-1">
            <Label className="text-xs">{t('dialogueInterrupts.effects')}</Label>
            <GameplayCommandListEditor
              value={route.effects}
              project={project}
              policy={{ currentRoom: true, playerInventory: true }}
              onChange={(effects) => updateRoute(index, { effects })}
            />
          </div>
        </div>
      ))}
    </div>
  );
}

export function DialogueInterruptDeclarationsSection({
  data,
  runtimeBlocks,
  project,
  onChange,
}: {
  data: DialogueData;
  runtimeBlocks: readonly DialogueBlockData[];
  project: AuthoringEditorProject;
  onChange: (next: DialogueData, description: string) => void;
}) {
  const { t } = useTranslation('workspace');
  const interrupts = data.interrupts ?? [];
  const layouts = Object.entries(project.layouts ?? {});
  const inputActions = Object.keys(project.inputActions ?? {});
  const imageAssets = Object.entries(project.assets ?? {}).filter(([, record]) => {
    const assetData = record?.data;
    return (
      !assetData ||
      typeof assetData !== 'object' ||
      !('kind' in assetData) ||
      assetData.kind === 'image'
    );
  });

  function setInterrupts(next: DialogueInterruptData[], description: string) {
    onChange({ ...data, interrupts: next }, description);
  }

  function addInterrupt() {
    const id = nextUniqueId(
      interrupts.map((item) => item.id),
      'interrupt',
    );
    setInterrupts(
      [
        ...interrupts,
        {
          id,
          payload: [],
          sources: [{ kind: 'dialogue-control' }],
          routes: [],
        },
      ],
      t('dialogueInterrupts.commands.add'),
    );
  }

  function updateInterrupt(index: number, patch: Partial<DialogueInterruptData>) {
    setInterrupts(
      interrupts.map((item, i) => (i === index ? { ...item, ...patch } : item)),
      t('dialogueInterrupts.commands.update'),
    );
  }

  return (
    <section
      className="space-y-3 rounded border p-3"
      data-workbench-anchor="dialogue.interrupts"
    >
      <div className="flex flex-wrap items-center justify-between gap-2">
        <h3 className="text-sm font-medium">{t('dialogueInterrupts.title')}</h3>
        <div className="flex items-center gap-3">
          <label className="flex items-center gap-2 text-xs">
            <Switch
              checked={data.manualAdvance ?? false}
              onCheckedChange={(checked) =>
                onChange(
                  { ...data, manualAdvance: checked },
                  t('dialogueInterrupts.commands.setManualAdvance'),
                )
              }
            />
            {t('dialogueInterrupts.manualAdvance')}
          </label>
          <Button type="button" size="sm" variant="outline" onClick={addInterrupt}>
            {t('dialogueInterrupts.addInterrupt')}
          </Button>
        </div>
      </div>
      {interrupts.map((interrupt, index) => (
        <div
          key={`${interrupt.id}-${index}`}
          className="space-y-3 rounded border p-3"
          data-workbench-anchor={`dialogue.interrupt.${interrupt.id}`}
        >
          <div className="grid gap-2 sm:grid-cols-2">
            <Label>
              {t('dialogueInterrupts.interruptId')}
              <Input
                value={interrupt.id}
                onChange={(event) => updateInterrupt(index, { id: event.currentTarget.value })}
              />
            </Label>
            <Label>
              {t('dialogueInterrupts.label')}
              <Input
                value={inlineText(interrupt.label)}
                placeholder={interrupt.id}
                onChange={(event) =>
                  updateInterrupt(index, {
                    label: updateText(interrupt.label, event.currentTarget.value),
                  })
                }
              />
            </Label>
            <Label>
              {t('dialogueInterrupts.icon')}
              <Select
                value={interrupt.icon?.$ref.id ?? '__none__'}
                onValueChange={(value) =>
                  updateInterrupt(index, {
                    icon:
                      String(value) === '__none__'
                        ? undefined
                        : { $ref: { collection: 'assets', id: String(value) } },
                  })
                }
              >
                <SelectItem value="__none__">{t('dialogueInterrupts.noIcon')}</SelectItem>
                {imageAssets.map(([assetId, asset]) => (
                  <SelectItem key={assetId} value={assetId}>
                    {asset.label || assetId}
                  </SelectItem>
                ))}
              </Select>
            </Label>
            <div className="flex items-end justify-between gap-2 pb-1">
              <label className="flex items-center gap-2 text-xs">
                <Switch
                  checked={interrupt.hideFromBuiltIn ?? false}
                  onCheckedChange={(checked) =>
                    updateInterrupt(index, { hideFromBuiltIn: checked ? true : undefined })
                  }
                />
                {t('dialogueInterrupts.hideFromBuiltIn')}
              </label>
              <Button
                type="button"
                size="sm"
                variant="ghost"
                onClick={() =>
                  setInterrupts(
                    interrupts.filter((_, i) => i !== index),
                    t('dialogueInterrupts.commands.remove'),
                  )
                }
              >
                {t('dialogueInterrupts.remove')}
              </Button>
            </div>
          </div>

          <div className="space-y-2">
            <div className="flex items-center justify-between gap-2">
              <span className="text-xs font-medium">{t('dialogueInterrupts.payloadFields')}</span>
              <Button
                type="button"
                size="sm"
                variant="outline"
                onClick={() =>
                  updateInterrupt(index, {
                    payload: [
                      ...interrupt.payload,
                      {
                        id: nextUniqueId(
                          interrupt.payload.map((field) => field.id),
                          'field',
                        ),
                        type: 'string',
                      },
                    ],
                  })
                }
              >
                {t('dialogueInterrupts.addPayloadField')}
              </Button>
            </div>
            {interrupt.payload.map((field, fieldIndex) => (
              <div key={`${field.id}-${fieldIndex}`} className="flex items-center gap-2">
                <Input
                  aria-label={t('dialogueInterrupts.payloadFieldId')}
                  value={field.id}
                  onChange={(event) =>
                    updateInterrupt(index, {
                      payload: interrupt.payload.map((candidate, i) =>
                        i === fieldIndex
                          ? { ...candidate, id: event.currentTarget.value }
                          : candidate,
                      ),
                    })
                  }
                />
                <Select
                  value={field.type}
                  onValueChange={(value) =>
                    updateInterrupt(index, {
                      payload: interrupt.payload.map((candidate, i) =>
                        i === fieldIndex
                          ? {
                              ...candidate,
                              type: String(value) as (typeof dialogueInterruptPayloadTypeValues)[number],
                            }
                          : candidate,
                      ),
                    })
                  }
                >
                  {dialogueInterruptPayloadTypeValues.map((payloadType) => (
                    <SelectItem key={payloadType} value={payloadType}>
                      {payloadType}
                    </SelectItem>
                  ))}
                </Select>
                <Button
                  type="button"
                  size="sm"
                  variant="ghost"
                  onClick={() =>
                    updateInterrupt(index, {
                      payload: interrupt.payload.filter((_, i) => i !== fieldIndex),
                    })
                  }
                >
                  {t('dialogueInterrupts.remove')}
                </Button>
              </div>
            ))}
          </div>

          <div className="space-y-2">
            <div className="flex items-center justify-between gap-2">
              <span className="text-xs font-medium">{t('dialogueInterrupts.sources')}</span>
              <Button
                type="button"
                size="sm"
                variant="outline"
                onClick={() =>
                  updateInterrupt(index, {
                    sources: [...interrupt.sources, { kind: 'dialogue-control' }],
                  })
                }
              >
                {t('dialogueInterrupts.addSource')}
              </Button>
            </div>
            {interrupt.sources.map((source, sourceIndex) => {
              const selectedLayoutId =
                source.kind === 'layout-signal' ? source.layout.$ref.id : (layouts[0]?.[0] ?? '');
              const layoutData =
                source.kind === 'layout-signal' && project.layouts?.[selectedLayoutId]
                  ? parseLayoutData(project.layouts[selectedLayoutId].data)
                  : null;
              const signalIds = Object.keys(layoutData?.contract.signals ?? {});
              return (
                <div key={sourceIndex} className="grid gap-2 sm:grid-cols-[1fr_1fr_auto]">
                  <Select
                    value={source.kind}
                    onValueChange={(value) => {
                      const kind = String(value);
                      const nextSource: DialogueInterruptData['sources'][number] =
                        kind === 'input-action'
                          ? { kind: 'input-action', action: inputActions[0] ?? 'interact' }
                          : kind === 'layout-signal'
                            ? {
                                kind: 'layout-signal',
                                layout: {
                                  $ref: { collection: 'layouts', id: layouts[0]?.[0] ?? '' },
                                },
                                signalId: 'submit',
                              }
                            : { kind: 'dialogue-control' };
                      updateInterrupt(index, {
                        sources: interrupt.sources.map((candidate, i) =>
                          i === sourceIndex ? nextSource : candidate,
                        ),
                      });
                    }}
                  >
                    <SelectItem value="dialogue-control">
                      {t('dialogueInterrupts.sourceControl')}
                    </SelectItem>
                    <SelectItem value="input-action">
                      {t('dialogueInterrupts.sourceInputAction')}
                    </SelectItem>
                    <SelectItem value="layout-signal">
                      {t('dialogueInterrupts.sourceLayoutSignal')}
                    </SelectItem>
                  </Select>
                  {source.kind === 'input-action' ? (
                    <Input
                      aria-label={t('dialogueInterrupts.inputAction')}
                      value={source.action}
                      onChange={(event) =>
                        updateInterrupt(index, {
                          sources: interrupt.sources.map((candidate, i) =>
                            i === sourceIndex
                              ? { kind: 'input-action', action: event.currentTarget.value }
                              : candidate,
                          ),
                        })
                      }
                    />
                  ) : source.kind === 'layout-signal' ? (
                    <div className="flex gap-1">
                      <Select
                        value={source.layout.$ref.id}
                        onValueChange={(value) =>
                          updateInterrupt(index, {
                            sources: interrupt.sources.map((candidate, i) =>
                              i === sourceIndex && candidate.kind === 'layout-signal'
                                ? {
                                    ...candidate,
                                    layout: {
                                      $ref: { collection: 'layouts', id: String(value) },
                                    },
                                  }
                                : candidate,
                            ),
                          })
                        }
                      >
                        {layouts.map(([layoutId, layoutRecord]) => (
                          <SelectItem key={layoutId} value={layoutId}>
                            {layoutRecord.label || layoutId}
                          </SelectItem>
                        ))}
                      </Select>
                      <Input
                        aria-label={t('dialogueInterrupts.signalId')}
                        list={`signal-options-${interrupt.id}-${sourceIndex}`}
                        value={source.signalId}
                        onChange={(event) =>
                          updateInterrupt(index, {
                            sources: interrupt.sources.map((candidate, i) =>
                              i === sourceIndex && candidate.kind === 'layout-signal'
                                ? { ...candidate, signalId: event.currentTarget.value }
                                : candidate,
                            ),
                          })
                        }
                      />
                      <datalist id={`signal-options-${interrupt.id}-${sourceIndex}`}>
                        {signalIds.map((signalId) => (
                          <option key={signalId} value={signalId} />
                        ))}
                      </datalist>
                    </div>
                  ) : (
                    <span className="self-center text-xs text-muted-foreground">
                      {t('dialogueInterrupts.builtInDialogueAction')}
                    </span>
                  )}
                  <Button
                    type="button"
                    size="sm"
                    variant="ghost"
                    onClick={() =>
                      updateInterrupt(index, {
                        sources: interrupt.sources.filter((_, i) => i !== sourceIndex),
                      })
                    }
                  >
                    {t('dialogueInterrupts.remove')}
                  </Button>
                </div>
              );
            })}
          </div>

          <InterruptRoutesEditor
            routes={interrupt.routes}
            data={data}
            runtimeBlocks={runtimeBlocks}
            project={project}
            onChange={(routes) => updateInterrupt(index, { routes })}
          />
        </div>
      ))}
    </section>
  );
}

export function DialogueInterruptOverridesSection({
  overrides,
  data,
  runtimeBlocks,
  project,
  onChange,
}: {
  overrides: readonly DialogueInterruptOverrideData[] | undefined;
  data: DialogueData;
  runtimeBlocks: readonly DialogueBlockData[];
  project: AuthoringEditorProject;
  onChange: (next: DialogueInterruptOverrideData[] | undefined) => void;
}) {
  const { t } = useTranslation('workspace');
  const declared = data.interrupts ?? [];
  const items = overrides ?? [];
  if (declared.length === 0 && items.length === 0) return null;

  function setItems(next: DialogueInterruptOverrideData[]) {
    onChange(next.length > 0 ? next : undefined);
  }

  const unused = declared.filter((item) => !items.some((ov) => ov.interruptId === item.id));

  return (
    <div className="space-y-2 rounded border p-2">
      <div className="flex items-center justify-between gap-2">
        <span className="text-xs font-medium">{t('dialogueInterrupts.overridesTitle')}</span>
        {unused.length > 0 ? (
          <Button
            type="button"
            size="sm"
            variant="outline"
            onClick={() =>
              setItems([
                ...items,
                { interruptId: unused[0]!.id, disabled: false, routes: [] },
              ])
            }
          >
            {t('dialogueInterrupts.addOverride')}
          </Button>
        ) : null}
      </div>
      {items.map((override, index) => (
        <div key={`${override.interruptId}-${index}`} className="space-y-2 rounded border p-2">
          <div className="flex items-center justify-between gap-2">
            <Select
              value={override.interruptId}
              onValueChange={(value) =>
                setItems(
                  items.map((candidate, i) =>
                    i === index ? { ...candidate, interruptId: String(value) } : candidate,
                  ),
                )
              }
            >
              {declared.map((item) => (
                <SelectItem key={item.id} value={item.id}>
                  {item.id}
                </SelectItem>
              ))}
            </Select>
            <label className="flex items-center gap-2 text-xs">
              <Switch
                checked={override.disabled ?? false}
                onCheckedChange={(checked) =>
                  setItems(
                    items.map((candidate, i) =>
                      i === index
                        ? {
                            ...candidate,
                            disabled: checked,
                            routes: checked ? undefined : candidate.routes,
                          }
                        : candidate,
                    ),
                  )
                }
              />
              {t('dialogueInterrupts.disabled')}
            </label>
            <Button
              type="button"
              size="sm"
              variant="ghost"
              onClick={() => setItems(items.filter((_, i) => i !== index))}
            >
              {t('dialogueInterrupts.remove')}
            </Button>
          </div>
          {!override.disabled ? (
            <InterruptRoutesEditor
              routes={override.routes ?? []}
              data={data}
              runtimeBlocks={runtimeBlocks}
              project={project}
              onChange={(routes) =>
                setItems(
                  items.map((candidate, i) =>
                    i === index
                      ? { ...candidate, routes: routes.length > 0 ? routes : undefined }
                      : candidate,
                  ),
                )
              }
            />
          ) : null}
        </div>
      ))}
    </div>
  );
}
