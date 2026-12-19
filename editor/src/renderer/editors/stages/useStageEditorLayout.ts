import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { useDefaultLayout, usePanelRef, type Layout } from 'react-resizable-panels';

const TIMELINE_STORAGE_KEY = 'react-resizable-panels:stage-editor-timeline-v1';
const DEFAULT_TIMELINE_PERCENT = 30;
const MIN_TIMELINE_PERCENT = 15;
const MAX_TIMELINE_PERCENT = 65;

function clampTimelinePercent(value: number): number {
  return Math.min(MAX_TIMELINE_PERCENT, Math.max(MIN_TIMELINE_PERCENT, value));
}

function readSavedTimelinePercent(): number | null {
  try {
    const raw = localStorage.getItem(TIMELINE_STORAGE_KEY);
    if (!raw) return null;
    const parsed = JSON.parse(raw) as Record<string, unknown>;
    return typeof parsed.timeline === 'number' && Number.isFinite(parsed.timeline)
      ? parsed.timeline
      : null;
  } catch {
    return null;
  }
}

function writeSavedTimelinePercent(timeline: number): void {
  try {
    localStorage.setItem(
      TIMELINE_STORAGE_KEY,
      JSON.stringify({ canvas: Math.max(0, 100 - timeline), timeline }),
    );
  } catch {
    // Ignore storage quota or sandbox failures.
  }
}

export function useStageEditorLayout(trackCount: number, audition: boolean) {
  const shellLayout = useDefaultLayout({ id: 'stage-editor-shell-v1' });
  const treePanel = usePanelRef();
  const inspectorPanel = usePanelRef();
  const timelinePanel = usePanelRef();

  const [savedTimelineAtMount] = useState<number | null>(() => readSavedTimelinePercent());
  const preferredTimelineSizeRef = useRef<number>(
    savedTimelineAtMount !== null && savedTimelineAtMount > 0
      ? clampTimelinePercent(savedTimelineAtMount)
      : DEFAULT_TIMELINE_PERCENT,
  );

  const initialTimelinePercent = useMemo(() => {
    if (savedTimelineAtMount === 0) return 0;
    if (trackCount === 0 && !audition) return 0;
    return preferredTimelineSizeRef.current;
  }, [savedTimelineAtMount, trackCount, audition]);

  const [timelineDefaultLayout] = useState<Layout>(() => ({
    canvas: 100 - initialTimelinePercent,
    timeline: initialTimelinePercent,
  }));

  const [treeCollapsed, setTreeCollapsed] = useState(
    () => (shellLayout.defaultLayout?.tree ?? 1) === 0,
  );
  const [inspectorCollapsed, setInspectorCollapsed] = useState(
    () => (shellLayout.defaultLayout?.inspector ?? 1) === 0,
  );
  const [timelineCollapsed, setTimelineCollapsed] = useState(() => initialTimelinePercent === 0);

  const previous = useRef({ trackCount, audition });
  useEffect(() => {
    if (trackCount > previous.current.trackCount || (audition && !previous.current.audition)) {
      timelinePanel.current?.resize(`${preferredTimelineSizeRef.current}%`);
    }
    previous.current = { trackCount, audition };
  }, [trackCount, audition, timelinePanel]);

  const onTimelineLayoutChanged = useCallback(
    (layout: Layout, meta?: { isUserInteraction?: boolean }) => {
      const timelineSize = layout.timeline;
      if (typeof timelineSize !== 'number' || !Number.isFinite(timelineSize)) return;
      if (timelineSize > 0) preferredTimelineSizeRef.current = clampTimelinePercent(timelineSize);
      if (meta?.isUserInteraction) writeSavedTimelinePercent(timelineSize);
    },
    [],
  );

  const toggleTree = useCallback(() => {
    if (treePanel.current?.isCollapsed()) treePanel.current.expand();
    else treePanel.current?.collapse();
  }, [treePanel]);

  const toggleInspector = useCallback(() => {
    if (inspectorPanel.current?.isCollapsed()) inspectorPanel.current.expand();
    else inspectorPanel.current?.collapse();
  }, [inspectorPanel]);

  const toggleTimeline = useCallback(() => {
    if (timelinePanel.current?.isCollapsed() || timelineCollapsed) {
      const target = preferredTimelineSizeRef.current;
      timelinePanel.current?.resize(`${target}%`);
      writeSavedTimelinePercent(target);
    } else {
      timelinePanel.current?.collapse();
      writeSavedTimelinePercent(0);
    }
  }, [timelinePanel, timelineCollapsed]);

  return {
    shellLayout,
    timelineDefaultLayout,
    onTimelineLayoutChanged,
    treePanel,
    inspectorPanel,
    timelinePanel,
    treeCollapsed,
    setTreeCollapsed,
    inspectorCollapsed,
    setInspectorCollapsed,
    timelineCollapsed,
    setTimelineCollapsed,
    toggleTree,
    toggleInspector,
    toggleTimeline,
  };
}
