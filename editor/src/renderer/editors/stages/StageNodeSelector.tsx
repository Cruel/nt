import { createContext, useContext, useEffect, useId, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Crosshair, ChevronDown } from 'lucide-react';
import { Popover, PopoverContent, PopoverTrigger } from '@/components/ui/popover';

export type StageNodeAddress = { compositionInstances: string[][]; terminal: string[] };
export function addressFromPath(path: string[]): StageNodeAddress {
  const parts: string[][] = [[]];
  for (const part of path) {
    if (part === 'composition:') parts.push([]);
    else parts.at(-1)!.push(part);
  }
  return { compositionInstances: parts.slice(0, -1), terminal: parts.at(-1)! };
}
export function addressLabel(address: StageNodeAddress) {
  return [...address.compositionInstances, address.terminal]
    .map((part) => part.join('/'))
    .join(':');
}
export const StageNodePickerContext = createContext<{
  nodes: readonly { key: string; depth: number; node: { id: string } }[];
  picking: string | null;
  begin: (id: string, callback: (address: StageNodeAddress) => void) => void;
  cancel: (id: string) => void;
} | null>(null);

export function StageNodeSelector({
  value,
  onChange,
}: {
  value: StageNodeAddress;
  onChange: (address: StageNodeAddress) => void;
}) {
  const { t } = useTranslation('workspace');
  const context = useContext(StageNodePickerContext);
  const id = useId();
  const [open, setOpen] = useState(false);
  const [query, setQuery] = useState('');
  const latest = useRef(onChange);
  latest.current = onChange;
  const cancel = context?.cancel;
  useEffect(() => () => cancel?.(id), [cancel, id]);
  const label = addressLabel(value);
  if (!context)
    return (
      <label className="block text-xs">
        {t('humanoidModel.nodeAddress')}
        <input
          className="block w-full rounded border bg-background px-2 py-1 text-xs"
          value={label}
          onChange={(event) => {
            const parts = event.currentTarget.value.split(':').map((part) => part.split('/'));
            onChange({ compositionInstances: parts.slice(0, -1), terminal: parts.at(-1)! });
          }}
        />
      </label>
    );
  const options = context.nodes.map((node) => ({
    ...node,
    address: addressFromPath(JSON.parse(node.key) as string[]),
  }));
  const resolved = options.some((option) => addressLabel(option.address) === label);
  return (
    <div className="space-y-1 text-xs">
      <div>{t('stageNodePicker.label')}</div>
      <div className="flex gap-1">
        <Popover
          open={open}
          onOpenChange={(next) => {
            setOpen(next);
            setQuery('');
          }}
        >
          <PopoverTrigger
            className="flex min-w-0 flex-1 items-center gap-1 rounded border px-2 py-1 text-left"
            aria-label={t('stageNodePicker.select')}
            title={label}
          >
            <span className="flex-1 truncate">{label || t('stageNodePicker.select')}</span>
            <ChevronDown size={12} />
          </PopoverTrigger>
          <PopoverContent side="bottom" className="p-2">
            <input
              autoFocus
              className="mb-1 w-full rounded border px-2 py-1 text-xs"
              aria-label={t('stageNodePicker.search')}
              placeholder={t('stageNodePicker.search')}
              value={query}
              onChange={(event) => setQuery(event.currentTarget.value)}
            />
            <div className="max-h-64 overflow-auto">
              {options
                .filter((option) =>
                  addressLabel(option.address).toLowerCase().includes(query.toLowerCase()),
                )
                .map((option) => (
                  <button
                    type="button"
                    key={option.key}
                    aria-pressed={addressLabel(option.address) === label}
                    className="block w-full truncate rounded py-1 text-left text-xs hover:bg-accent aria-pressed:bg-accent"
                    style={{ paddingLeft: query ? 4 : 4 + option.depth * 12 }}
                    title={addressLabel(option.address)}
                    onClick={() => {
                      context.cancel(id);
                      onChange(option.address);
                      setOpen(false);
                    }}
                  >
                    {query ? addressLabel(option.address) : option.node.id}
                  </button>
                ))}
            </div>
            <button
              type="button"
              className="mt-1 text-xs"
              onClick={() => {
                context.cancel(id);
                onChange({ compositionInstances: [], terminal: [] });
                setOpen(false);
              }}
            >
              {t('stageNodePicker.clear')}
            </button>
          </PopoverContent>
        </Popover>
        <button
          type="button"
          className="rounded border px-2 aria-pressed:bg-accent"
          title={t('stageNodePicker.pick')}
          aria-label={t('stageNodePicker.pick')}
          aria-pressed={context.picking === id}
          onClick={() => {
            if (context.picking === id) context.cancel(id);
            else context.begin(id, (address) => latest.current(address));
          }}
        >
          <Crosshair size={14} />
        </button>
      </div>
      {label && !resolved && (
        <div className="text-destructive">{t('stageNodePicker.unresolved')}</div>
      )}
    </div>
  );
}
