import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { SemanticIdInput, SemanticNumberInput } from './scene-dialogue-fields';
import {
  audioFilterBounds,
  type AudioFilterFieldsData,
} from '../../shared/project-schema/authoring-audio';

type Target = AudioFilterFieldsData['target'];
type Kind = AudioFilterFieldsData['filterKind'];
interface Props {
  value: AudioFilterFieldsData;
  collection: 'scenes' | 'dialogues';
  recordId: string;
  pathParts: readonly string[];
  rooms: Readonly<Record<string, { label: string }>>;
  onChange: (value: AudioFilterFieldsData) => void;
  onCommit: (value: AudioFilterFieldsData) => boolean | Promise<boolean>;
}

/** Scene Events and Dialogue cues share the same closed filter vocabulary. */
export function AudioFilterFields({
  value,
  collection,
  recordId,
  pathParts,
  rooms,
  onChange,
  onCommit,
}: Props) {
  const base = { target: value.target, fadeMs: value.fadeMs };
  const selectKind = (kind: Kind, action: 'upsert' | 'remove') => {
    if (action === 'remove') {
      onChange({ ...base, action, filterKind: kind, params: null });
    } else if (kind === 'reverb') {
      onChange({
        ...base,
        action,
        filterKind: kind,
        params:
          value.action === 'upsert' && value.filterKind === 'reverb'
            ? value.params
            : { roomSize: 0.5, damping: 0.5, wet: 0.35, width: 1 },
      });
    } else {
      onChange({
        ...base,
        action,
        filterKind: kind === 'all' ? 'low-pass' : kind,
        params:
          value.action === 'upsert' && value.filterKind !== 'reverb'
            ? value.params
            : { cutoffHz: 1000, order: 2, wet: 1 },
      });
    }
  };
  const setTarget = (target: Target) => onChange({ ...value, target });
  const target = value.target;
  const number = (
    label: string,
    path: string[],
    current: number,
    min: number,
    max: number,
    changed: (next: number) => void,
    integer = false,
  ) => (
    <Label>
      {label}
      <SemanticNumberInput
        collection={collection}
        recordId={recordId}
        pathParts={[...pathParts, ...path]}
        value={current}
        min={min}
        max={max}
        mode={integer ? 'integer' : 'decimal'}
        onChange={(event) => changed(Number(event.currentTarget.value))}
      />
    </Label>
  );
  return (
    <div className="space-y-2">
      <div className="grid gap-2 @3xl:grid-cols-2">
        <Label>
          Action
          <Select
            value={value.action}
            onValueChange={(action) => {
              if (action === 'upsert' || action === 'remove') selectKind(value.filterKind, action);
            }}
          >
            <SelectItem value="upsert">Set / replace</SelectItem>
            <SelectItem value="remove">Clear</SelectItem>
          </Select>
        </Label>
        <Label>
          Filter
          <Select
            value={value.filterKind}
            onValueChange={(kind) => {
              if (kind) selectKind(kind, value.action);
            }}
          >
            <SelectItem value="high-pass">High pass</SelectItem>
            <SelectItem value="low-pass">Low pass</SelectItem>
            <SelectItem value="reverb">Reverb</SelectItem>
            {value.action === 'remove' && <SelectItem value="all">All filters</SelectItem>}
          </Select>
        </Label>
        <Label>
          Target
          <Select
            value={target.kind}
            onValueChange={(kind) => {
              if (kind === 'bus') setTarget({ kind, purpose: 'music' });
              if (kind === 'instance') setTarget({ kind, instanceId: 'background-music' });
            }}
          >
            <SelectItem value="bus">Audio purpose bus</SelectItem>
            <SelectItem value="instance">Desired loop instance</SelectItem>
          </Select>
        </Label>
        {target.kind === 'bus' ? (
          <Label>
            Purpose
            <Select
              value={target.purpose}
              onValueChange={(purpose) => {
                if (purpose) setTarget({ kind: 'bus', purpose });
              }}
            >
              <SelectItem value="music">Music</SelectItem>
              <SelectItem value="ambience">Ambience</SelectItem>
              <SelectItem value="voice">Voice</SelectItem>
              <SelectItem value="sound-effect">Sound effect</SelectItem>
            </Select>
          </Label>
        ) : (
          <>
            <Label>
              Instance ID
              <SemanticIdInput
                collection={collection}
                recordId={recordId}
                pathParts={[...pathParts, 'target', 'instanceId']}
                value={target.instanceId}
                onCommit={(instanceId) => onCommit({ ...value, target: { ...target, instanceId } })}
              />
            </Label>
            <Label>
              Instance owner
              <Select
                value={target.instanceOwner ?? 'default'}
                onValueChange={(owner) => {
                  if (!owner) return;
                  const common = { kind: 'instance' as const, instanceId: target.instanceId };
                  if (owner === 'room') {
                    const id = Object.keys(rooms)[0];
                    if (id)
                      setTarget({
                        ...common,
                        instanceOwner: 'room',
                        instanceRoom: { $ref: { collection: 'rooms', id } },
                      });
                  } else if (owner === 'default') setTarget(common);
                  else if (
                    owner === 'scene' ||
                    owner === 'dialogue' ||
                    owner === 'current-room' ||
                    owner === 'session'
                  )
                    setTarget({ ...common, instanceOwner: owner });
                }}
              >
                <SelectItem value="default">Default owner</SelectItem>
                <SelectItem value="scene">Scene</SelectItem>
                <SelectItem value="dialogue">Dialogue</SelectItem>
                <SelectItem value="current-room">Current Room</SelectItem>
                <SelectItem value="session">Session</SelectItem>
                <SelectItem value="room" disabled={Object.keys(rooms).length === 0}>
                  Named Room
                </SelectItem>
              </Select>
            </Label>
            {target.instanceOwner === 'room' && (
              <Label>
                Room
                <Select
                  value={target.instanceRoom.$ref.id}
                  onValueChange={(id) => {
                    if (id)
                      setTarget({ ...target, instanceRoom: { $ref: { collection: 'rooms', id } } });
                  }}
                >
                  {Object.entries(rooms).map(([id, room]) => (
                    <SelectItem key={id} value={id}>
                      {room.label}
                    </SelectItem>
                  ))}
                </Select>
              </Label>
            )}
          </>
        )}
        {number(
          'Fade (ms)',
          ['fadeMs'],
          value.fadeMs,
          ...audioFilterBounds.fadeMs,
          (fadeMs) => onChange({ ...value, fadeMs }),
          true,
        )}
        {value.action === 'upsert' && value.filterKind !== 'reverb' && (
          <>
            {number(
              'Cutoff (Hz)',
              ['params', 'cutoffHz'],
              value.params.cutoffHz,
              ...audioFilterBounds.cutoffHz,
              (cutoffHz) => onChange({ ...value, params: { ...value.params, cutoffHz } }),
            )}
            <Label>
              Order
              <Select
                value={String(value.params.order)}
                onValueChange={(order) => {
                  if (order === '2' || order === '4')
                    onChange({
                      ...value,
                      params: { ...value.params, order: order === '2' ? 2 : 4 },
                    });
                }}
              >
                <SelectItem value="2">2 (12 dB/oct)</SelectItem>
                <SelectItem value="4">4 (24 dB/oct)</SelectItem>
              </Select>
            </Label>
            {number('Wet', ['params', 'wet'], value.params.wet, ...audioFilterBounds.unit, (wet) =>
              onChange({ ...value, params: { ...value.params, wet } }),
            )}
          </>
        )}
        {value.action === 'upsert' && value.filterKind === 'reverb' && (
          <>
            {(['roomSize', 'damping', 'wet', 'width'] as const).map((field) => (
              <div key={field}>
                {number(
                  field === 'roomSize' ? 'Room size' : field[0]!.toUpperCase() + field.slice(1),
                  ['params', field],
                  value.params[field],
                  ...audioFilterBounds.unit,
                  (next) => onChange({ ...value, params: { ...value.params, [field]: next } }),
                )}
              </div>
            ))}
          </>
        )}
      </div>
    </div>
  );
}
