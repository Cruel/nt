import { useTranslation } from 'react-i18next';
import { buildRoomDetailTabForRecord } from '@/workbench/editor-registry';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import type { StageRoomContext } from './stage-room-contexts';

const contextKey = (context: Pick<StageRoomContext, 'room' | 'slot'>) =>
  `${context.room}/${context.slot}`;

/** Names surfaces this preview cannot show and offers the Rooms that provide them. */
export function StageRoomContextBar({
  missing,
  contexts,
  selected,
  rooms = [],
  onSelect,
}: {
  missing: readonly NonNullable<StageNodeData['visualOutput']>[];
  contexts: readonly StageRoomContext[];
  selected: StageRoomContext | null;
  // Rooms to open instead, for a Composition that has no mount of its own.
  rooms?: readonly { id: string; label: string }[];
  onSelect: (context: StageRoomContext | null) => void;
}) {
  const { t } = useTranslation('workspace');
  const openTab = useWorkbenchStore((state) => state.openTab);
  if (missing.length === 0 && !selected) return null;
  return (
    <div className="flex flex-wrap items-center gap-x-3 gap-y-1 border-b px-3 py-1 text-xs">
      {missing.length > 0 ? (
        <span role="status" className="text-amber-600 dark:text-amber-400">
          {t('stageRoomContext.missing', {
            outputs: missing
              .map(({ mount, surface }) => (mount ? `${mount} / ${surface}` : surface))
              .join(', '),
          })}
        </span>
      ) : null}
      {contexts.length > 0 ? (
        <label className="flex items-center gap-1.5">
          <span className="text-muted-foreground">{t('stageRoomContext.preview')}</span>
          <select
            aria-label={t('stageRoomContext.preview')}
            value={selected ? contextKey(selected) : ''}
            onChange={(event) => {
              const key = event.currentTarget.value;
              onSelect(contexts.find((context) => contextKey(context) === key) ?? null);
            }}
            className="h-6 rounded border border-input bg-background px-1.5 text-xs"
          >
            <option value="">{t('stageRoomContext.standalone')}</option>
            {contexts.map((context) => (
              <option key={contextKey(context)} value={contextKey(context)}>
                {`${context.label} / ${context.slot}`}
              </option>
            ))}
          </select>
        </label>
      ) : null}
      {rooms.map((room) => (
        <button
          key={room.id}
          type="button"
          className="text-primary hover:underline"
          onClick={() => openTab(buildRoomDetailTabForRecord(room.id, room.label))}
        >
          {t('stageRoomContext.open', { room: room.label })}
        </button>
      ))}
    </div>
  );
}
