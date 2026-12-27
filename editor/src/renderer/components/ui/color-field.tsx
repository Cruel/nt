import { useEffect, useRef, useState } from 'react';
import { X } from 'lucide-react';
import { Button } from '@/components/ui/button';
import { Popover, PopoverContent, PopoverTrigger } from '@/components/ui/popover';
import {
  ColorPicker,
  isValidColor,
  parseColor,
  type OklchColor,
} from '@/components/ui/fill-picker/color-picker';

interface ColorFieldProps {
  value: string | null;
  /** Saves a value. A pointer drag saves once, on release. Resolve to `false` if it was rejected. */
  onValueChange: (value: string | null) => unknown;
  /** Shows a value during a pointer drag, without saving it. */
  onScrub?: (value: string) => void;
  /** Ends a drag that saves nothing. */
  onScrubCancel?: () => void;
  ariaLabel?: string;
  disabled?: boolean;
  clearable?: boolean;
  placeholder?: string;
  compact?: boolean;
}

export function ColorField({
  value,
  onValueChange,
  onScrub,
  onScrubCancel,
  ariaLabel = 'Color value',
  disabled = false,
  clearable = true,
  placeholder = 'Project default',
  compact = false,
}: ColorFieldProps) {
  const pickerValue = value && isValidColor(value) ? value : '#000000';
  const [pickerColor, setPickerColor] = useState<OklchColor>(
    () => parseColor(pickerValue) ?? { l: 0, c: 0, h: 0, alpha: 1 },
  );
  const lastPickerEmissionRef = useRef<string | null>(null);

  useEffect(() => {
    if (value === lastPickerEmissionRef.current) return;
    lastPickerEmissionRef.current = null;
    setPickerColor(parseColor(pickerValue) ?? { l: 0, c: 0, h: 0, alpha: 1 });
  }, [pickerValue, value]);

  // Shown until the saved value arrives.
  const [draft, setDraft] = useState<string | null>(null);
  const dragRef = useRef<{ last: string | null; stop: () => void } | null>(null);
  const latest = useRef({ value, pickerValue, onValueChange, onScrub, onScrubCancel });
  latest.current = { value, pickerValue, onValueChange, onScrub, onScrubCancel };

  const resetPicker = () => {
    lastPickerEmissionRef.current = null;
    setPickerColor(parseColor(latest.current.pickerValue) ?? { l: 0, c: 0, h: 0, alpha: 1 });
  };
  const commit = (next: string) => {
    lastPickerEmissionRef.current = next;
    setDraft(next);
    const settle = (rejected: boolean) => {
      if (dragRef.current || lastPickerEmissionRef.current !== next) return;
      setDraft(null);
      if (rejected) resetPicker();
    };
    void Promise.resolve(latest.current.onValueChange(next)).then(
      (result) => settle(result === false),
      () => settle(true),
    );
  };
  const endDrag = (save: boolean) => {
    const drag = dragRef.current;
    if (!drag) return;
    dragRef.current = null;
    drag.stop();
    if (drag.last === null) return;
    if (save && drag.last.toLowerCase() !== latest.current.value?.toLowerCase()) {
      commit(drag.last);
      return;
    }
    setDraft(null);
    resetPicker();
    latest.current.onScrubCancel?.();
  };
  const endDragRef = useRef(endDrag);
  endDragRef.current = endDrag;
  useEffect(() => () => endDragRef.current(false), []);

  const beginDrag = (button: number) => {
    if (disabled || button !== 0 || dragRef.current) return;
    const finish = () => endDragRef.current(true);
    const cancel = () => endDragRef.current(false);
    const cancelOnEscape = (event: KeyboardEvent) => {
      if (event.key !== 'Escape') return;
      event.preventDefault();
      event.stopPropagation();
      cancel();
    };
    window.addEventListener('pointerup', finish);
    window.addEventListener('pointercancel', cancel);
    window.addEventListener('blur', finish);
    window.addEventListener('keydown', cancelOnEscape, true);
    dragRef.current = {
      last: null,
      stop: () => {
        window.removeEventListener('pointerup', finish);
        window.removeEventListener('pointercancel', cancel);
        window.removeEventListener('blur', finish);
        window.removeEventListener('keydown', cancelOnEscape, true);
      },
    };
  };

  const triggerHeight = compact ? 'h-6 px-1.5 text-xs' : 'h-7 px-2';
  const swatchSize = compact ? 'size-3.5' : 'size-4';
  const clearSize = compact ? 'size-6' : 'size-7';

  return (
    <div className="flex items-center gap-1.5">
      <Popover>
        <PopoverTrigger
          disabled={disabled}
          aria-label={`Choose ${ariaLabel.toLowerCase()}`}
          className={`flex ${triggerHeight} min-w-0 flex-1 items-center gap-2 rounded-md border border-input bg-input/20 outline-none focus-visible:border-ring focus-visible:ring-2 focus-visible:ring-ring/30 disabled:pointer-events-none disabled:opacity-50`}
        >
          <span
            className={`block ${swatchSize} shrink-0 rounded-sm border border-black/20`}
            style={{ background: draft ?? pickerValue }}
          />
          <span className="min-w-0 truncate font-mono text-xs text-foreground">
            {draft ?? (value || placeholder)}
          </span>
        </PopoverTrigger>
        <PopoverContent side="bottom" align="start" className="w-[296px] p-2">
          <ColorPicker.Root
            value={pickerColor}
            format="hex"
            formats={['hex']}
            onValueChange={(color, __, formats) => {
              if (disabled) return;
              setPickerColor(color);
              const drag = dragRef.current;
              if (!drag) {
                commit(formats.hex);
                return;
              }
              drag.last = formats.hex;
              setDraft(formats.hex);
              onScrub?.(formats.hex);
            }}
            onPointerDownCapture={(event) => beginDrag(event.button)}
            className="max-w-none border-0 bg-transparent p-0 shadow-none"
          >
            <ColorPicker.Area gamut="srgb" showWarningLines={false} className="h-40" />
            <ColorPicker.Hue />
            <div className="flex items-center gap-2">
              <ColorPicker.Preview className="size-7" />
              <ColorPicker.CssInput />
              <ColorPicker.EyeDropper />
            </div>
          </ColorPicker.Root>
        </PopoverContent>
      </Popover>
      {clearable && value ? (
        <Button
          type="button"
          size="icon"
          variant="ghost"
          disabled={disabled}
          className={`${clearSize} shrink-0`}
          aria-label={`Clear ${ariaLabel.toLowerCase()}`}
          onClick={() => onValueChange(null)}
        >
          <X className="size-3.5" />
        </Button>
      ) : null}
    </div>
  );
}
