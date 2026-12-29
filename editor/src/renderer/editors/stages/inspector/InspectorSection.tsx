import { useEffect, useRef, useState, type ReactNode } from 'react';
import { ChevronDown, ChevronRight, X } from 'lucide-react';
import { cn } from '@/lib/utils';
import { useParameterReveal } from './StageParameterControl';

export interface InspectorSectionProps {
  title: string;
  icon?: ReactNode;
  badge?: ReactNode;
  /** Address prefixes of the bindable fields inside. Opening one of them opens the section. */
  parameters?: readonly string[];
  defaultOpen?: boolean;
  open?: boolean;
  onOpenChange?: (open: boolean) => void;
  onRemove?: () => void;
  removeLabel?: string;
  removeDisabled?: boolean;
  removeTitle?: string;
  headerAction?: ReactNode;
  children: ReactNode;
  className?: string;
  contentClassName?: string;
}

export function InspectorSection({
  title,
  icon,
  badge,
  parameters,
  defaultOpen = true,
  open,
  onOpenChange,
  onRemove,
  removeLabel,
  removeDisabled = false,
  removeTitle,
  headerAction,
  children,
  className,
  contentClassName,
}: InspectorSectionProps) {
  const [uncontrolledOpen, setUncontrolledOpen] = useState(defaultOpen);
  const isOpen = open ?? uncontrolledOpen;

  const revealed = useParameterReveal(parameters);
  const latest = useRef({ controlled: open !== undefined, onOpenChange });
  latest.current = { controlled: open !== undefined, onOpenChange };
  useEffect(() => {
    if (!revealed) return;
    if (!latest.current.controlled) setUncontrolledOpen(true);
    latest.current.onOpenChange?.(true);
  }, [revealed]);

  const toggle = () => {
    const next = !isOpen;
    if (open === undefined) setUncontrolledOpen(next);
    onOpenChange?.(next);
  };

  return (
    <section data-slot="inspector-section" className={cn('border-t border-border/70', className)}>
      <div className="flex items-center gap-1 py-0.5">
        <button
          type="button"
          aria-expanded={isOpen}
          onClick={toggle}
          className="flex min-w-0 flex-1 items-center gap-1.5 rounded px-0.5 py-0.5 text-left text-xs font-medium text-foreground transition-colors hover:bg-muted/60 focus-visible:outline-none focus-visible:ring-1 focus-visible:ring-ring"
        >
          {isOpen ? (
            <ChevronDown className="size-3.5 shrink-0 text-muted-foreground" aria-hidden="true" />
          ) : (
            <ChevronRight className="size-3.5 shrink-0 text-muted-foreground" aria-hidden="true" />
          )}
          {icon ? <span className="flex shrink-0 items-center">{icon}</span> : null}
          <span className="truncate">{title}</span>
          {badge ? <span className="ml-auto shrink-0">{badge}</span> : null}
        </button>
        {headerAction ? <div className="flex shrink-0 items-center">{headerAction}</div> : null}
        {onRemove ? (
          <button
            type="button"
            disabled={removeDisabled}
            aria-label={removeLabel ?? `Remove ${title}`}
            title={removeTitle ?? removeLabel ?? `Remove ${title}`}
            onClick={onRemove}
            className="flex size-5 shrink-0 items-center justify-center rounded text-muted-foreground transition-colors hover:bg-destructive/15 hover:text-destructive focus-visible:outline-none focus-visible:ring-1 focus-visible:ring-ring disabled:pointer-events-none disabled:opacity-40"
          >
            <X className="size-3" aria-hidden="true" />
          </button>
        ) : null}
      </div>
      {isOpen ? (
        <div className={cn('space-y-1.5 pb-1 text-xs', contentClassName)}>{children}</div>
      ) : null}
    </section>
  );
}
