import { useState, type ReactNode } from 'react';
import { ChevronDown, ChevronRight, X } from 'lucide-react';
import { cn } from '@/lib/utils';

export interface InspectorSectionProps {
  title: string;
  icon?: ReactNode;
  badge?: ReactNode;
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

  const toggle = () => {
    const next = !isOpen;
    if (open === undefined) setUncontrolledOpen(next);
    onOpenChange?.(next);
  };

  return (
    <section
      data-slot="inspector-section"
      className={cn('rounded-md border border-border/70 bg-card/40', className)}
    >
      <div className="flex items-center gap-1 px-1.5 py-1">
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
        <div
          className={cn('space-y-2 border-t border-border/50 px-2 py-2 text-xs', contentClassName)}
        >
          {children}
        </div>
      ) : null}
    </section>
  );
}
