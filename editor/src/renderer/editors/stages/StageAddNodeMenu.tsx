import { useMemo, useState } from 'react';
import { useTranslation } from 'react-i18next';
import {
  Anchor,
  Box,
  Camera,
  ChevronDown,
  ChevronRight,
  Clapperboard,
  Component,
  Cuboid,
  Film,
  Folder,
  Hand,
  Image,
  Layers,
  LayoutGrid,
  Lightbulb,
  Monitor,
  Plus,
  Square,
  SquareDashedMousePointer,
  Sun,
  Type,
  Video,
} from 'lucide-react';
import { Button } from '@/components/ui/button';
import {
  ContextMenuItem,
  ContextMenuSub,
  ContextMenuSubContent,
  ContextMenuSubTrigger,
} from '@/components/ui/context-menu';
import {
  Dialog,
  DialogContent,
  DialogDescription,
  DialogHeader,
  DialogTitle,
} from '@/components/ui/dialog';
import { Popover, PopoverContent, PopoverTrigger } from '@/components/ui/popover';
import { SearchInput } from '@/components/ui/search-input';
import { cn } from '@/lib/utils';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  eligibleRecordsForPreset,
  getStageNodePreset,
  stageNodePresetCategoriesForSpace,
  type StageNodePickerKind,
  type StageNodePresetCategoryId,
  type StageNodePresetDefinition,
  type StageNodePresetId,
  type StageNodePrimaryType,
  type StageSpace,
} from './stage-node-presets';

const ICON_BY_PRIMARY_TYPE: Record<StageNodePrimaryType, { icon: typeof Box; className: string }> =
  {
    node: { icon: Folder, className: 'text-muted-foreground' },
    anchor: { icon: Anchor, className: 'text-amber-500' },
    composition: { icon: Component, className: 'text-violet-500' },
    image: { icon: Image, className: 'text-emerald-500' },
    animation: { icon: Film, className: 'text-emerald-500' },
    video: { icon: Video, className: 'text-emerald-500' },
    'color-rect': { icon: Square, className: 'text-teal-500' },
    text: { icon: Type, className: 'text-cyan-500' },
    'canvas-layout': { icon: LayoutGrid, className: 'text-indigo-500' },
    'layout-panel-3d': { icon: Monitor, className: 'text-indigo-500' },
    mesh: { icon: Box, className: 'text-indigo-500' },
    model: { icon: Cuboid, className: 'text-purple-500' },
    light: { icon: Sun, className: 'text-amber-400' },
    camera: { icon: Camera, className: 'text-sky-500' },
    'input-region': { icon: SquareDashedMousePointer, className: 'text-rose-500' },
    'drop-surface': { icon: Hand, className: 'text-orange-500' },
  };

const ICON_BY_PRESET_ID: Record<StageNodePresetId, { icon: typeof Box; className: string }> = {
  node: ICON_BY_PRIMARY_TYPE.node,
  anchor: ICON_BY_PRIMARY_TYPE.anchor,
  composition: ICON_BY_PRIMARY_TYPE.composition,
  image: ICON_BY_PRIMARY_TYPE.image,
  animation: { icon: Clapperboard, className: 'text-emerald-500' },
  video: ICON_BY_PRIMARY_TYPE.video,
  'color-rect': ICON_BY_PRIMARY_TYPE['color-rect'],
  text: ICON_BY_PRIMARY_TYPE.text,
  'canvas-layout': ICON_BY_PRIMARY_TYPE['canvas-layout'],
  model: ICON_BY_PRIMARY_TYPE.model,
  'box-mesh': ICON_BY_PRIMARY_TYPE.mesh,
  'plane-mesh': { icon: Layers, className: 'text-indigo-500' },
  'layout-panel-3d': ICON_BY_PRIMARY_TYPE['layout-panel-3d'],
  'light-directional': { icon: Sun, className: 'text-amber-400' },
  'light-point': { icon: Lightbulb, className: 'text-amber-400' },
  'light-spot': { icon: Lightbulb, className: 'text-amber-400' },
  'light-hemisphere': { icon: Sun, className: 'text-amber-400' },
  'camera-2d': ICON_BY_PRIMARY_TYPE.camera,
  'camera-perspective': ICON_BY_PRIMARY_TYPE.camera,
  'camera-orthographic': ICON_BY_PRIMARY_TYPE.camera,
  'input-region': ICON_BY_PRIMARY_TYPE['input-region'],
  'drop-surface': ICON_BY_PRIMARY_TYPE['drop-surface'],
};

export function StageNodeTypeIcon({
  type,
  className,
}: {
  type: StageNodePrimaryType;
  className?: string;
}) {
  const entry = ICON_BY_PRIMARY_TYPE[type];
  const Icon = entry.icon;
  return (
    <Icon className={cn('size-3.5 shrink-0', entry.className, className)} aria-hidden="true" />
  );
}

export function StagePresetIcon({
  presetId,
  className,
}: {
  presetId: StageNodePresetId;
  className?: string;
}) {
  const entry = ICON_BY_PRESET_ID[presetId];
  const Icon = entry.icon;
  return (
    <Icon className={cn('size-3.5 shrink-0', entry.className, className)} aria-hidden="true" />
  );
}

export function StageAddNodeDropdown({
  space,
  disabled,
  open,
  onOpenChange,
  onSelectPreset,
}: {
  space: StageSpace;
  disabled: boolean;
  open: boolean;
  onOpenChange: (open: boolean) => void;
  onSelectPreset: (preset: StageNodePresetDefinition) => void;
}) {
  const { t } = useTranslation('workspace');
  const [query, setQuery] = useState('');
  const [collapsedCategories, setCollapsedCategories] = useState<
    Partial<Record<StageNodePresetCategoryId, boolean>>
  >({});

  const categories = useMemo(() => stageNodePresetCategoriesForSpace(space), [space]);
  const normalizedQuery = query.trim().toLowerCase();
  const filteredCategories = useMemo(() => {
    if (!normalizedQuery) return categories;
    return categories
      .map((category) => ({
        ...category,
        presets: category.presets.filter(
          (preset) =>
            t(preset.labelKey).toLowerCase().includes(normalizedQuery) ||
            t(category.labelKey).toLowerCase().includes(normalizedQuery),
        ),
      }))
      .filter((category) => category.presets.length > 0);
  }, [categories, normalizedQuery, t]);

  return (
    <Popover
      open={open}
      onOpenChange={(next) => {
        onOpenChange(next);
        if (!next) setQuery('');
      }}
    >
      <PopoverTrigger
        render={
          <Button
            type="button"
            size="xs"
            variant="outline"
            disabled={disabled}
            aria-label={t('stageTree.addNode')}
            className="gap-1"
          />
        }
      >
        <Plus className="size-3.5" aria-hidden="true" />
        <span>{t('stageTree.addButton')}</span>
      </PopoverTrigger>
      <PopoverContent
        side="bottom"
        align="start"
        className="w-60 p-1.5"
        aria-label={t('stageTree.addMenuLabel')}
      >
        <SearchInput
          value={query}
          onValueChange={setQuery}
          placeholder={t('stageTree.searchPresets')}
          aria-label={t('stageTree.searchPresets')}
          inputClassName="h-7 text-xs"
          className="mb-1.5"
        />
        <div
          role="tree"
          aria-label={t('stageTree.addMenuLabel')}
          className="max-h-80 space-y-0.5 overflow-y-auto"
        >
          {filteredCategories.length === 0 ? (
            <p className="px-2 py-3 text-center text-xs text-muted-foreground">
              {t('stageTree.noMatchingPresets')}
            </p>
          ) : (
            filteredCategories.map((category) => {
              const collapsed = !normalizedQuery && Boolean(collapsedCategories[category.id]);
              return (
                <div key={category.id} role="treeitem" aria-expanded={!collapsed}>
                  <button
                    type="button"
                    className="flex w-full items-center gap-1 rounded px-1.5 py-1 text-left text-[11px] font-medium text-muted-foreground hover:bg-muted hover:text-foreground"
                    onClick={() =>
                      setCollapsedCategories((prev) => ({
                        ...prev,
                        [category.id]: !prev[category.id],
                      }))
                    }
                  >
                    {collapsed ? (
                      <ChevronRight className="size-3 shrink-0" aria-hidden="true" />
                    ) : (
                      <ChevronDown className="size-3 shrink-0" aria-hidden="true" />
                    )}
                    <span>{t(category.labelKey)}</span>
                  </button>
                  {!collapsed && (
                    <div role="group" className="space-y-0.5 pl-3">
                      {category.presets.map((preset) => (
                        <button
                          key={preset.id}
                          type="button"
                          role="menuitem"
                          className="flex w-full items-center gap-2 rounded px-2 py-1 text-left text-xs hover:bg-accent hover:text-accent-foreground"
                          onClick={() => {
                            onOpenChange(false);
                            setQuery('');
                            onSelectPreset(preset);
                          }}
                        >
                          <StagePresetIcon presetId={preset.id} />
                          <span className="flex-1 truncate">{t(preset.labelKey)}</span>
                          {preset.pickerKind ? (
                            <span aria-hidden="true" className="text-[10px] text-muted-foreground">
                              …
                            </span>
                          ) : null}
                        </button>
                      ))}
                    </div>
                  )}
                </div>
              );
            })
          )}
        </div>
      </PopoverContent>
    </Popover>
  );
}

export function StageAddNodeContextSubmenu({
  label,
  space,
  disabled,
  onSelectPreset,
}: {
  label: string;
  space: StageSpace;
  disabled?: boolean;
  onSelectPreset: (preset: StageNodePresetDefinition) => void;
}) {
  const { t } = useTranslation('workspace');
  const categories = useMemo(() => stageNodePresetCategoriesForSpace(space), [space]);
  return (
    <ContextMenuSub>
      <ContextMenuSubTrigger disabled={disabled}>
        <Plus className="size-3.5" aria-hidden="true" />
        <span>{label}</span>
      </ContextMenuSubTrigger>
      <ContextMenuSubContent className="max-h-80 w-52 overflow-y-auto">
        {categories.map((category) => (
          <div key={category.id} className="py-0.5">
            <div className="px-2 py-1 text-[11px] font-medium text-muted-foreground">
              {t(category.labelKey)}
            </div>
            {category.presets.map((preset) => (
              <ContextMenuItem key={preset.id} onClick={() => onSelectPreset(preset)}>
                <StagePresetIcon presetId={preset.id} />
                <span className="flex-1 truncate">{t(preset.labelKey)}</span>
              </ContextMenuItem>
            ))}
          </div>
        ))}
      </ContextMenuSubContent>
    </ContextMenuSub>
  );
}

const EMPTY_MESSAGE_KEY_BY_PICKER: Record<StageNodePickerKind, string> = {
  image: 'stageTree.pickerEmpty.image',
  animation: 'stageTree.pickerEmpty.animation',
  video: 'stageTree.pickerEmpty.video',
  model: 'stageTree.pickerEmpty.model',
  composition: 'stageTree.pickerEmpty.composition',
  layout: 'stageTree.pickerEmpty.layout',
};

export function StageNodeRecordPickerDialog({
  open,
  presetId,
  project,
  owner,
  onOpenChange,
  onPick,
}: {
  open: boolean;
  presetId: StageNodePresetId | null;
  project: AuthoringProject | null | undefined;
  owner: { collection: 'stages' | 'compositions'; recordId: string };
  onOpenChange: (open: boolean) => void;
  onPick: (recordId: string) => void;
}) {
  const { t } = useTranslation('workspace');
  const [query, setQuery] = useState('');
  const preset = presetId ? getStageNodePreset(presetId) : null;
  const pickerKind = preset?.pickerKind;

  const options = useMemo(
    () => (pickerKind ? eligibleRecordsForPreset(project, pickerKind, owner) : []),
    [project, pickerKind, owner],
  );

  const normalized = query.trim().toLowerCase();
  const filtered = useMemo(() => {
    if (!normalized) return options;
    return options.filter(
      (option) =>
        option.label.toLowerCase().includes(normalized) ||
        option.id.toLowerCase().includes(normalized),
    );
  }, [options, normalized]);

  return (
    <Dialog
      open={open && Boolean(preset && pickerKind)}
      onOpenChange={(next) => {
        onOpenChange(next);
        if (!next) setQuery('');
      }}
    >
      <DialogContent className="sm:max-w-md">
        <DialogHeader>
          <DialogTitle>
            {preset
              ? t('stageTree.pickerTitle', { preset: t(preset.labelKey) })
              : t('stageTree.addNode')}
          </DialogTitle>
          <DialogDescription>{t('stageTree.pickerDescription')}</DialogDescription>
        </DialogHeader>
        <SearchInput
          autoFocus
          value={query}
          onValueChange={setQuery}
          placeholder={t('stageTree.pickerSearch')}
          aria-label={t('stageTree.pickerSearch')}
        />
        <div className="max-h-64 space-y-1 overflow-y-auto rounded-md border p-1">
          {options.length === 0 && pickerKind ? (
            <p className="px-3 py-6 text-center text-xs text-muted-foreground">
              {t(EMPTY_MESSAGE_KEY_BY_PICKER[pickerKind])}
            </p>
          ) : filtered.length === 0 ? (
            <p className="px-3 py-6 text-center text-xs text-muted-foreground">
              {t('stageTree.pickerNoMatches')}
            </p>
          ) : (
            filtered.map((option) => (
              <button
                key={option.id}
                type="button"
                className="flex w-full items-center justify-between gap-2 rounded px-2.5 py-1.5 text-left text-xs hover:bg-accent hover:text-accent-foreground"
                onClick={() => {
                  onOpenChange(false);
                  setQuery('');
                  onPick(option.id);
                }}
              >
                <span className="min-w-0 flex-1">
                  <span className="block truncate font-medium">{option.label}</span>
                  {option.label !== option.id ? (
                    <span className="block truncate text-[11px] text-muted-foreground">
                      {option.id}
                    </span>
                  ) : null}
                </span>
                {option.detail ? (
                  <span className="shrink-0 text-[11px] text-muted-foreground">
                    {option.detail}
                  </span>
                ) : null}
              </button>
            ))
          )}
        </div>
      </DialogContent>
    </Dialog>
  );
}
