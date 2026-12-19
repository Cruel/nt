import { useEffect, useRef, useState } from 'react';
import { useDefaultLayout, usePanelRef } from 'react-resizable-panels';

export function useStageEditorLayout(trackCount: number, audition: boolean) {
  const shellLayout = useDefaultLayout({ id: 'stage-editor-shell-v1' });
  const timelineLayout = useDefaultLayout({ id: 'stage-editor-timeline-v1' });
  const treePanel = usePanelRef();
  const inspectorPanel = usePanelRef();
  const timelinePanel = usePanelRef();
  const [timelineCollapsed, setTimelineCollapsed] = useState(
    () => (timelineLayout.defaultLayout?.timeline ?? (trackCount ? 30 : 0)) === 0,
  );
  const previous = useRef({ trackCount, audition });
  useEffect(() => {
    if (trackCount > previous.current.trackCount || (audition && !previous.current.audition))
      timelinePanel.current?.expand();
    previous.current = { trackCount, audition };
  }, [trackCount, audition, timelinePanel]);
  return {
    shellLayout,
    timelineLayout,
    treePanel,
    inspectorPanel,
    timelinePanel,
    timelineCollapsed,
    setTimelineCollapsed,
  };
}
