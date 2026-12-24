import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import { stageNodeGridMeshRules } from '../../../../shared/project-schema/stage-node-attachment-registry.generated';
import { ScrubNumberField } from './ScrubNumberField';

type GridMesh = NonNullable<StageNodeData['gridMesh']>;

const { maxCellsPerAxis, maxVertices, suggested } = stageNodeGridMeshRules;
const DEFAULT_GRID: GridMesh = suggested[1];

/** Largest subdivision of one axis that still fits beside the other axis. */
function axisMaximum(other: number): number {
  return Math.min(maxCellsPerAxis, Math.floor(maxVertices / (other + 1)) - 1);
}

export function StageGridMeshField({
  value,
  disabled,
  onScrub,
  onScrubCancel,
  onCommit,
}: {
  value: GridMesh | undefined;
  disabled: boolean;
  onScrub?: (next: GridMesh) => void;
  onScrubCancel?: () => void;
  onCommit: (next: GridMesh | undefined) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  const axis = (key: keyof GridMesh, label: string, grid: GridMesh) => {
    const maximum = axisMaximum(grid[key === 'columns' ? 'rows' : 'columns']);
    const next = (cells: number): GridMesh => ({
      ...grid,
      [key]: Math.min(maximum, Math.max(1, Math.trunc(cells))),
    });
    return (
      <ScrubNumberField
        label={label}
        ariaLabel={label}
        value={grid[key]}
        min={1}
        max={maximum}
        step={1}
        precision={0}
        disabled={disabled}
        onScrub={onScrub ? (cells) => onScrub(next(cells)) : undefined}
        onScrubCancel={onScrubCancel}
        onCommit={(cells) => onCommit(next(cells))}
      />
    );
  };

  return (
    <div className="space-y-1">
      <div className="flex items-center justify-between">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.layering2d.gridMesh')}
        </span>
        <Button
          type="button"
          size="xs"
          variant={value ? 'ghost' : 'outline'}
          disabled={disabled}
          onClick={() => void onCommit(value ? undefined : { ...DEFAULT_GRID })}
        >
          {value
            ? t('stageInspector.layering2d.clear')
            : t('stageInspector.layering2d.addGridMesh')}
        </Button>
      </div>
      {value ? (
        <>
          <div className="grid grid-cols-2 gap-1">
            {axis('columns', t('stageInspector.layering2d.gridCols'), value)}
            {axis('rows', t('stageInspector.layering2d.gridRows'), value)}
          </div>
          <div
            role="group"
            aria-label={t('stageInspector.layering2d.gridSuggested')}
            className="flex gap-1"
          >
            {suggested.map((grid) => (
              <Button
                key={`${grid.columns}x${grid.rows}`}
                type="button"
                size="xs"
                variant="outline"
                aria-pressed={grid.columns === value.columns && grid.rows === value.rows}
                disabled={disabled}
                onClick={() => void onCommit({ ...grid })}
              >
                {`${grid.columns} × ${grid.rows}`}
              </Button>
            ))}
          </div>
        </>
      ) : null}
    </div>
  );
}
