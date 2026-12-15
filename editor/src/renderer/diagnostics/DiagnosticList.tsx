import { useVirtualizer } from '@tanstack/react-virtual';
import { useLayoutEffect, useMemo, useRef, useState } from 'react';
import { ChevronDown, ChevronRight } from 'lucide-react';
import { Badge } from '@/components/ui/badge';
import {
  ContextMenu,
  ContextMenuContent,
  ContextMenuItem,
  ContextMenuSeparator,
  ContextMenuTrigger,
} from '@/components/ui/context-menu';
import { visualForCollection, visualForEditorType } from '@/workspace/collection-visuals';
import type { AuthoringCollectionKey } from '../../shared/project-schema/authoring-collections';
import { useTranslation } from 'react-i18next';
import type { TFunction } from 'i18next';
import {
  navigateToWorkbenchTarget,
  type WorkbenchNavigationRequest,
} from '@/workbench/workbench-navigation';
import { localizedDiagnosticMessage } from './diagnostic-i18n';
import type { DiagnosticObservedAgainst } from '../../shared/editor-tooling';

export interface EditorDiagnosticItem {
  code?: string;
  severity: 'error' | 'warning' | 'info';
  message: string;
  path?: string;
  category?: string;
  sourcePath?: string;
  line?: number;
  column?: number;
  target?: WorkbenchNavigationRequest | null;
  observedAgainst?: DiagnosticObservedAgainst;
  dirtyOwner?: boolean;
  context?: { sessionId?: string; previewTarget?: string; source?: string; timestamp?: number };
}

export interface DiagnosticRecordGroup {
  key: string;
  label: string;
  collection: AuthoringCollectionKey;
}

interface DiagnosticListProps {
  items: EditorDiagnosticItem[];
  emptyMessage?: string;
  showPath?: boolean;
  compact?: boolean;
  /** Compact Problems lists participate in the surrounding panel scroll viewport.
   * Large card lists use their own bounded viewport automatically. */
  virtualize?: boolean;
  /** Opt-in for active Project Problems, using stable record ownership.
   * Return null for diagnostics without an attributable record. */
  groupByRecord?: (item: EditorDiagnosticItem, index: number) => DiagnosticRecordGroup | null;
  prepareItem?: (item: EditorDiagnosticItem, index: number) => EditorDiagnosticItem;
  onFix?: (item: EditorDiagnosticItem, index: number) => void;
  onExplain?: (item: EditorDiagnosticItem, index: number) => void;
}

function severityVariant(severity: EditorDiagnosticItem['severity']) {
  return severity === 'error' ? 'destructive' : severity === 'warning' ? 'secondary' : 'outline';
}

function compactSeverityBorder(severity: EditorDiagnosticItem['severity']) {
  return severity === 'error'
    ? 'border-l-destructive'
    : severity === 'warning'
      ? 'border-l-amber-500'
      : 'border-l-sky-500';
}

export function DiagnosticCard({
  item,
  showPath = true,
  compact = false,
  grouped = false,
}: {
  item: EditorDiagnosticItem;
  showPath?: boolean;
  compact?: boolean;
  grouped?: boolean;
}) {
  const { t } = useTranslation('workspace');
  const message = localizedDiagnosticMessage(item, t);
  const sourceLocation = item.sourcePath
    ? [
        item.observedAgainst === 'working-file'
          ? `.noveltea/editor/working/files/${item.sourcePath}`
          : item.sourcePath,
        item.line,
        item.column,
      ]
        .filter((part) => part !== undefined)
        .join(':')
    : null;
  const observation =
    item.observedAgainst === 'working'
      ? t('diagnostics.observedWorking')
      : item.observedAgainst === 'disk'
        ? t('diagnostics.observedDisk')
        : item.observedAgainst === 'working-file'
          ? t('diagnostics.observedWorkingFile')
          : null;
  const originText = [observation, item.dirtyOwner ? t('diagnostics.unsavedOwner') : null]
    .filter(Boolean)
    .join(' · ');
  if (compact) {
    const targetTab = item.target?.tab;
    const targetVisual = targetTab
      ? visualForEditorType(targetTab.editorType, targetTab.resource?.collection)
      : null;
    const TargetIcon = targetVisual?.icon;
    // Native validation always observes the acknowledged working Project, even when
    // it equals disk. Only independently detected unsaved edits merit an inline marker.
    const targetLabel = targetTab?.title ?? item.category;
    const displayLabel =
      targetLabel ??
      (item.observedAgainst === 'working-file' ? t('diagnostics.observedWorkingFile') : null);
    const content = (
      <div className="col-span-full grid min-w-0 grid-cols-subgrid items-center gap-x-2">
        {grouped ? (
          <span className="flex min-w-0 items-center gap-1.5 pl-8" aria-hidden={!item.dirtyOwner}>
            <span className="h-3 w-2 shrink-0 border-b border-l border-muted-foreground/40" />
            {item.dirtyOwner ? (
              <span
                role="img"
                aria-label={t('diagnostics.unsavedOwner')}
                title={t('diagnostics.unsavedOwner')}
                className="size-1.5 shrink-0 rounded-full bg-amber-500"
              />
            ) : null}
          </span>
        ) : displayLabel ? (
          <span
            className="flex min-w-0 items-center gap-1.5 overflow-hidden text-xs font-medium text-muted-foreground"
            title={displayLabel}
          >
            {TargetIcon ? (
              <TargetIcon
                className={`size-3.5 shrink-0 ${targetVisual?.colorClassName ?? ''}`}
                aria-hidden="true"
              />
            ) : null}
            <span className="min-w-0 flex-1 truncate">{displayLabel}</span>
            {item.dirtyOwner ? (
              <span
                role="img"
                aria-label={t('diagnostics.unsavedOwner')}
                title={t('diagnostics.unsavedOwner')}
                className="size-1.5 shrink-0 rounded-full bg-amber-500"
              />
            ) : null}
          </span>
        ) : null}
        <span
          className={`${displayLabel || grouped ? '' : 'col-span-2'} min-w-0 truncate`}
          title={message}
        >
          {message}
          {showPath && sourceLocation ? (
            <span className="ml-1 font-mono text-[10px] text-muted-foreground">
              {sourceLocation}
            </span>
          ) : null}
        </span>
        {showPath ? (
          <span className="min-w-0 truncate font-mono text-[10px] text-muted-foreground">
            {item.path ?? ''}
          </span>
        ) : null}
      </div>
    );
    const className = `col-span-full grid w-full grid-cols-subgrid border-l-2 px-1.5 py-0.5 text-left text-xs leading-5 ${compactSeverityBorder(
      item.severity,
    )}`;

    const diagnostic = !item.target ? (
      <div className={className}>{content}</div>
    ) : (
      <button
        type="button"
        className={`${className} cursor-pointer transition-colors hover:bg-muted/40 focus-visible:outline-none focus-visible:ring-2 focus-visible:ring-ring/30`}
        onClick={() => item.target && navigateToWorkbenchTarget(item.target)}
      >
        {content}
      </button>
    );
    return diagnostic;
  }

  const content = (
    <>
      <div className="mb-1 flex min-w-0 items-center gap-2">
        <Badge variant={severityVariant(item.severity)}>{item.severity}</Badge>
        {item.category ? <Badge variant="outline">{item.category}</Badge> : null}
        {originText ? (
          <span className="text-[10px] text-muted-foreground">{originText}</span>
        ) : null}
        {showPath && item.path ? (
          <span className="truncate font-mono text-[10px] text-muted-foreground">{item.path}</span>
        ) : null}
      </div>
      <div>{message}</div>
      {sourceLocation ? (
        <div className="font-mono text-[10px] text-muted-foreground">{sourceLocation}</div>
      ) : null}
    </>
  );

  if (!item.target) {
    return <div className="rounded border p-2">{content}</div>;
  }

  return (
    <button
      type="button"
      className="w-full rounded border p-2 text-left transition-colors hover:bg-muted/50 focus-visible:outline-none focus-visible:ring-2 focus-visible:ring-ring/30"
      onClick={() => item.target && navigateToWorkbenchTarget(item.target)}
    >
      {content}
    </button>
  );
}

export function diagnosticDetailsText(item: EditorDiagnosticItem, message = item.message): string {
  return [
    `Severity: ${item.severity}`,
    ...(item.code ? [`Code: ${item.code}`] : []),
    ...(item.category ? [`Category: ${item.category}`] : []),
    ...(item.context?.source ? [`Source: ${item.context.source}`] : []),
    ...(item.context?.sessionId ? [`Preview session: ${item.context.sessionId}`] : []),
    ...(item.context?.previewTarget ? [`Preview target: ${item.context.previewTarget}`] : []),
    ...(item.context?.timestamp
      ? [`Observed: ${new Date(item.context.timestamp).toISOString()}`]
      : []),
    ...(item.path ? [`Path: ${item.path}`] : []),
    ...(item.sourcePath
      ? [
          `File: ${item.sourcePath}${item.line ? `:${item.line}${item.column ? `:${item.column}` : ''}` : ''}`,
        ]
      : []),
    ...(item.observedAgainst ? [`Observed against: ${item.observedAgainst}`] : []),
    `Message: ${message}`,
  ].join('\n');
}

function DiagnosticRow({
  item,
  index,
  showPath = true,
  compact = false,
  onFix,
  onExplain,
  grouped = false,
}: Pick<DiagnosticListProps, 'showPath' | 'compact' | 'onFix' | 'onExplain'> & {
  item: EditorDiagnosticItem;
  index: number;
  grouped?: boolean;
}) {
  const { t } = useTranslation('workspace');
  return (
    <ContextMenu>
      <ContextMenuTrigger
        className={compact ? 'col-span-full grid min-w-0 grid-cols-subgrid' : 'block min-w-0'}
      >
        <DiagnosticCard item={item} showPath={showPath} compact={compact} grouped={grouped} />
      </ContextMenuTrigger>
      <ContextMenuContent className="min-w-48">
        <ContextMenuItem
          onClick={() => void navigator.clipboard.writeText(localizedDiagnosticMessage(item, t))}
        >
          {t('diagnostics.copyMessage')}
        </ContextMenuItem>
        <ContextMenuItem
          onClick={() =>
            void navigator.clipboard.writeText(
              diagnosticDetailsText(item, localizedDiagnosticMessage(item, t)),
            )
          }
        >
          {t('diagnostics.copyDetails')}
        </ContextMenuItem>
        {onExplain || (onFix && item.severity !== 'info') ? <ContextMenuSeparator /> : null}
        {onExplain ? (
          <ContextMenuItem onClick={() => onExplain(item, index)}>
            {t('diagnostics.explainWithAi')}
          </ContextMenuItem>
        ) : null}
        {onFix && item.severity !== 'info' ? (
          <ContextMenuItem onClick={() => onFix(item, index)}>
            {t('diagnostics.fixWithAi')}
          </ContextMenuItem>
        ) : null}
        {item.target ? (
          <>
            <ContextMenuSeparator />
            <ContextMenuItem onClick={() => navigateToWorkbenchTarget(item.target!)}>
              {t('diagnostics.goToSource')}
            </ContextMenuItem>
          </>
        ) : null}
      </ContextMenuContent>
    </ContextMenu>
  );
}

const compactColumns = (showPath: boolean) =>
  showPath
    ? 'grid grid-cols-[minmax(0,11rem)_minmax(0,1fr)_minmax(0,13rem)]'
    : 'grid grid-cols-[minmax(0,11rem)_minmax(0,1fr)]';

function VirtualDiagnosticList({
  count,
  rowKey,
  renderRow,
  showPath = true,
}: {
  count: number;
  rowKey: (index: number) => string | number;
  renderRow: (index: number) => React.ReactNode;
  showPath?: boolean;
}) {
  const listRef = useRef<HTMLDivElement>(null);
  const [scrollMargin, setScrollMargin] = useState(0);
  const scrollElement = () =>
    listRef.current?.closest<HTMLElement>('[data-bottom-panel-scroll]') ?? null;
  const virtualizer = useVirtualizer({
    count,
    getItemKey: rowKey,
    getScrollElement: scrollElement,
    estimateSize: () => 25,
    overscan: 8,
    // Electron supports scrollend; avoid a deferred fallback notification after unmount.
    useScrollendEvent: true,
    scrollMargin,
    initialRect: { width: 900, height: 250 },
  });

  // The filters, repair controls and other diagnostic sections share one
  // panel scroll container; compensate for the list's offset inside it.
  useLayoutEffect(() => {
    const list = listRef.current;
    const viewport = scrollElement();
    if (!list || !viewport) return;
    const update = () => {
      setScrollMargin(
        list.getBoundingClientRect().top -
          viewport.getBoundingClientRect().top +
          viewport.scrollTop -
          viewport.clientTop,
      );
    };
    update();
    const observer = new ResizeObserver(update);
    observer.observe(viewport);
    if (list.parentElement) observer.observe(list.parentElement);
    return () => observer.disconnect();
  }, []);

  return (
    <div
      ref={listRef}
      className="relative w-full"
      style={{ height: virtualizer.getTotalSize() }}
      data-diagnostic-viewport
    >
      {virtualizer.getVirtualItems().map((row) => (
        <div
          key={row.key}
          className={`absolute left-0 top-0 w-full h-[25px] border-b ${compactColumns(showPath)}`}
          style={{ transform: `translateY(${row.start - scrollMargin}px)` }}
          data-diagnostic-index={row.index}
        >
          {renderRow(row.index)}
        </div>
      ))}
    </div>
  );
}

// Inspector cards have wrapping messages and variable heights. Give large
// lists their own bounded scroll viewport and measure only mounted cards.
function VirtualDiagnosticCards({
  items,
  showPath = true,
  prepareItem,
  onFix,
  onExplain,
}: DiagnosticListProps) {
  const viewportRef = useRef<HTMLDivElement>(null);
  const virtualizer = useVirtualizer({
    count: items.length,
    getScrollElement: () => viewportRef.current,
    estimateSize: () => 128,
    overscan: 5,
    // Electron supports scrollend; avoid a deferred fallback notification after unmount.
    useScrollendEvent: true,
    gap: 4,
    initialRect: { width: 320, height: 320 },
  });
  return (
    <div ref={viewportRef} className="max-h-80 min-w-0 overflow-auto" data-diagnostic-card-scroll>
      <div
        className="relative w-full"
        style={{ height: virtualizer.getTotalSize() }}
        data-diagnostic-viewport
      >
        {virtualizer.getVirtualItems().map((row) => (
          <div
            key={row.key}
            ref={virtualizer.measureElement}
            data-index={row.index}
            data-diagnostic-index={row.index}
            className="absolute left-0 top-0 w-full min-w-0"
            style={{ transform: `translateY(${row.start}px)` }}
          >
            <DiagnosticRow
              item={prepareItem?.(items[row.index]!, row.index) ?? items[row.index]!}
              index={row.index}
              showPath={showPath}
              onFix={onFix}
              onExplain={onExplain}
            />
          </div>
        ))}
      </div>
    </div>
  );
}

const GROUP_THRESHOLD = 5;

type SeverityCounts = Record<EditorDiagnosticItem['severity'], number>;
type CompactRow =
  | { kind: 'diagnostic'; index: number; grouped: boolean }
  | {
      kind: 'group';
      key: string;
      label: string;
      counts: SeverityCounts;
      collection?: AuthoringCollectionKey;
      code?: string;
      groupCodes?: string[];
    };

interface RecordBucket {
  owner: DiagnosticRecordGroup;
  indices: number[];
  counts: SeverityCounts;
  codes: Map<string, { indices: number[]; counts: SeverityCounts }>;
}

const emptyCounts = (): SeverityCounts => ({ error: 0, warning: 0, info: 0 });

function buildRecordGroups(
  items: EditorDiagnosticItem[],
  groupByRecord: NonNullable<DiagnosticListProps['groupByRecord']>,
) {
  const owners: (RecordBucket | null)[] = [];
  const buckets = new Map<string, RecordBucket>();
  items.forEach((item, index) => {
    const owner = groupByRecord(item, index);
    if (!owner) {
      owners.push(null);
      return;
    }
    let bucket = buckets.get(owner.key);
    if (!bucket) {
      bucket = { owner, indices: [], counts: emptyCounts(), codes: new Map() };
      buckets.set(owner.key, bucket);
    }
    owners.push(bucket);
    bucket.indices.push(index);
    bucket.counts[item.severity]++;
    if (item.code) {
      let code = bucket.codes.get(item.code);
      if (!code) {
        code = { indices: [], counts: emptyCounts() };
        bucket.codes.set(item.code, code);
      }
      code.indices.push(index);
      code.counts[item.severity]++;
    }
  });
  return { owners };
}

function visibleCompactRows(
  items: EditorDiagnosticItem[],
  { owners }: ReturnType<typeof buildRecordGroups>,
  expanded: ReadonlySet<string>,
): CompactRow[] {
  const rows: CompactRow[] = [];
  const leaf = (index: number, grouped = false) =>
    rows.push({ kind: 'diagnostic', index, grouped });
  owners.forEach((bucket, index) => {
    if (!bucket || bucket.indices.length < GROUP_THRESHOLD) {
      leaf(index);
      return;
    }
    if (index !== bucket.indices[0]) return;
    const { owner } = bucket;
    const key = JSON.stringify(['record', owner.key]);
    const groupCodes = [...bucket.codes]
      .filter(([, group]) => group.indices.length >= GROUP_THRESHOLD)
      .map(([code]) => code);
    rows.push({
      kind: 'group',
      key,
      label: owner.label,
      collection: owner.collection,
      counts: bucket.counts,
      groupCodes,
    });
    if (!expanded.has(key)) return;
    // A single code group adds no useful navigation level. Keep the
    // original leaf order, including any other ungrouped findings.
    if (groupCodes.length <= 1) {
      for (const childIndex of bucket.indices) leaf(childIndex, true);
      return;
    }
    for (const childIndex of bucket.indices) {
      const code = items[childIndex]!.code;
      const subgroup = code ? bucket.codes.get(code) : undefined;
      if (!code || !subgroup || subgroup.indices.length < GROUP_THRESHOLD) {
        leaf(childIndex, true);
        continue;
      }
      if (childIndex !== subgroup.indices[0]) continue;
      const codeKey = JSON.stringify(['code', owner.key, code]);
      rows.push({ kind: 'group', key: codeKey, label: code, code, counts: subgroup.counts });
      if (expanded.has(codeKey)) for (const child of subgroup.indices) leaf(child, true);
    }
  });
  return rows;
}

function diagnosticGroupLabel(code: string, t: TFunction<'workspace'>) {
  return code === 'localization.font_coverage' ? t('diagnostics.fontCoverageGroup') : code;
}

function CompactGroupRow({
  row,
  expanded,
  onToggle,
}: {
  row: Extract<CompactRow, { kind: 'group' }>;
  expanded: boolean;
  onToggle: () => void;
}) {
  const { t } = useTranslation('workspace');
  const visual = row.collection ? visualForCollection(row.collection) : null;
  const Icon = visual?.icon;
  const Chevron = expanded ? ChevronDown : ChevronRight;
  const severity = row.counts.error ? 'error' : row.counts.warning ? 'warning' : 'info';
  const label = row.code ? diagnosticGroupLabel(row.code, t) : row.label;
  const summary = row.groupCodes?.map((code) => diagnosticGroupLabel(code, t)).join(', ');
  const counts = [
    row.counts.error ? t('diagnostics.groupErrors', { count: row.counts.error }) : '',
    row.counts.warning ? t('diagnostics.groupWarnings', { count: row.counts.warning }) : '',
    row.counts.info ? t('diagnostics.groupInfo', { count: row.counts.info }) : '',
  ].filter(Boolean);
  return (
    <button
      type="button"
      aria-expanded={expanded}
      aria-label={[label, ...counts, summary].filter(Boolean).join(' ')}
      data-diagnostic-group={row.collection ? 'record' : 'code'}
      onClick={onToggle}
      className={`relative col-span-full grid w-full min-w-0 grid-cols-subgrid items-center border-l-2 px-1.5 py-0.5 text-left text-xs leading-5 hover:bg-muted/40 focus-visible:outline-none focus-visible:ring-2 focus-visible:ring-ring/30 ${compactSeverityBorder(severity)} ${row.collection ? 'bg-muted/20' : ''}`}
    >
      <Chevron
        className="absolute -left-3.5 top-1/2 size-3 -translate-y-1/2 text-muted-foreground"
        aria-hidden="true"
      />
      <span
        className={`flex min-w-0 items-center gap-1.5 ${row.code ? 'pl-4' : ''}`}
        title={row.label}
      >
        {Icon ? (
          <Icon
            className={`size-3.5 shrink-0 ${visual?.colorClassName ?? ''}`}
            aria-hidden="true"
          />
        ) : null}
        <span className="truncate font-medium">{label}</span>
      </span>
      <span className="flex min-w-0 items-center gap-3 overflow-hidden whitespace-nowrap tabular-nums">
        {row.counts.error ? (
          <span className="text-destructive">
            {t('diagnostics.groupErrors', { count: row.counts.error })}
          </span>
        ) : null}
        {row.counts.warning ? (
          <span className="text-amber-600 dark:text-amber-400">
            {t('diagnostics.groupWarnings', { count: row.counts.warning })}
          </span>
        ) : null}
        {row.counts.info ? (
          <span className="text-muted-foreground">
            {t('diagnostics.groupInfo', { count: row.counts.info })}
          </span>
        ) : null}
        {summary ? (
          <span
            className="min-w-0 truncate text-muted-foreground"
            title={summary}
            data-diagnostic-group-summary
          >
            {summary}
          </span>
        ) : null}
      </span>
    </button>
  );
}

function GroupedCompactDiagnostics({
  items,
  groupByRecord,
  showPath = true,
  virtualize,
  prepareItem,
  onFix,
  onExplain,
}: DiagnosticListProps) {
  const [expanded, setExpanded] = useState<Set<string>>(() => new Set());
  const tree = useMemo(() => buildRecordGroups(items, groupByRecord!), [items, groupByRecord]);
  const rows = useMemo(() => visibleCompactRows(items, tree, expanded), [items, tree, expanded]);
  const rowKey = (index: number) => {
    const row = rows[index]!;
    return row.kind === 'group' ? row.key : `diagnostic:${row.index}`;
  };
  const renderRow = (index: number) => {
    const row = rows[index]!;
    if (row.kind === 'group') {
      return (
        <CompactGroupRow
          row={row}
          expanded={expanded.has(row.key)}
          onToggle={() =>
            setExpanded((previous) => {
              const next = new Set(previous);
              if (!next.delete(row.key)) next.add(row.key);
              return next;
            })
          }
        />
      );
    }
    return (
      <DiagnosticRow
        item={prepareItem?.(items[row.index]!, row.index) ?? items[row.index]!}
        index={row.index}
        showPath={showPath}
        compact
        grouped={row.grouped}
        onFix={onFix}
        onExplain={onExplain}
      />
    );
  };
  // Keep a stable viewport component for large underlying batches, even while
  // collapsed. Expansion only changes its visible row count.
  if (rows.length === 0) return null;
  // Use the Problems panel's existing 12px inset for disclosure arrows.
  // Grouped and ordinary rows retain the original aligned severity stripes.
  return (
    <>
      {virtualize && items.length > 100 ? (
        <VirtualDiagnosticList
          count={rows.length}
          rowKey={rowKey}
          renderRow={renderRow}
          showPath={showPath}
        />
      ) : (
        <div className={compactColumns(showPath) + ' divide-y'}>
          {rows.map((_row, index) => (
            <div key={rowKey(index)} className="col-span-full grid min-w-0 grid-cols-subgrid">
              {renderRow(index)}
            </div>
          ))}
        </div>
      )}
    </>
  );
}

export function DiagnosticList(props: DiagnosticListProps) {
  const {
    items,
    emptyMessage,
    showPath = true,
    compact = false,
    virtualize = false,
    prepareItem,
    onFix,
    onExplain,
  } = props;
  if (compact && props.groupByRecord) return <GroupedCompactDiagnostics {...props} />;
  if (items.length === 0) {
    return emptyMessage ? <p className="text-muted-foreground">{emptyMessage}</p> : null;
  }
  if (items.length > 100) {
    if (!compact) return <VirtualDiagnosticCards {...props} />;
    if (virtualize)
      return (
        <VirtualDiagnosticList
          count={items.length}
          rowKey={(index) => index}
          showPath={showPath}
          renderRow={(index) => (
            <DiagnosticRow
              item={prepareItem?.(items[index]!, index) ?? items[index]!}
              index={index}
              showPath={showPath}
              compact
              onFix={onFix}
              onExplain={onExplain}
            />
          )}
        />
      );
  }
  return (
    <div className={compact ? compactColumns(showPath) + ' divide-y' : 'space-y-1'}>
      {items.map((item, index) => (
        <DiagnosticRow
          key={`${item.path ?? ''}:${item.message}:${index}`}
          item={prepareItem?.(item, index) ?? item}
          index={index}
          showPath={showPath}
          compact={compact}
          onFix={onFix}
          onExplain={onExplain}
        />
      ))}
    </div>
  );
}
