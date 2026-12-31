import { useCallback, useMemo, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
import { Switch } from '@/components/ui/switch';
import { MaterialApplicationEditor } from '@/components/materials/MaterialApplicationEditor';
import { SpeechBlipEditor } from '@/components/speech-blip/SpeechBlipEditor';
import { defaultProjectFieldCommand, projectEdits } from '@/commands/project-editing';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import { jsonValuesEqual, toJsonValue } from '@/project/json-value';
import { SAVE_UNIT_IDS } from '@/project/save-unit-registry';
import { DerivedPreviewPane } from '@/preview/DerivedPreviewPane';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import type { WorkbenchEditorProps } from '@/workbench/editor-registry';
import type { AppliedPreviewDocumentResult } from '../../../shared/focused-preview-contracts';
import { entityIdSchema } from '../../../shared/project-schema/authoring-common';
import { parseAssetData } from '../../../shared/project-schema/authoring-assets';
import {
  authoringTypographySchema,
  type AuthoringTypography,
  type SpeechBlipConfig,
  type TextStyle,
} from '../../../shared/project-schema/authoring-typography';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { TypographyPreviewControls } from './TypographyPreviewControls';

const emptyTypography: AuthoringTypography = {
  fontFamilies: {},
  styles: {},
  fallbackFontStack: [],
};

export function eligibleStyleParents(styles: AuthoringTypography['styles'], id: string): string[] {
  return Object.keys(styles).filter((candidate) => {
    const visited = new Set([id]);
    let current: string | undefined = candidate;
    while (current) {
      if (visited.has(current)) return false;
      visited.add(current);
      current = styles[current]?.extends;
    }
    return true;
  });
}

function Choice({
  label,
  value,
  options,
  onChange,
  empty,
}: {
  label: string;
  value: string | undefined;
  options: readonly string[];
  onChange: (value: string | undefined) => void;
  empty?: string | null;
}) {
  const { t } = useTranslation('workspace');
  const emptyLabel = empty === undefined ? t('typographyEditor.inherit') : empty;
  const items = [
    ...(emptyLabel !== null ? [{ value: '', label: emptyLabel }] : []),
    ...options.map((id) => ({ value: id, label: id })),
  ];
  return (
    <div className="space-y-1">
      <span>{label}</span>
      <Select
        items={items}
        value={value ?? ''}
        onValueChange={(next) => onChange(next || undefined)}
      >
        <SelectTrigger aria-label={label} className="w-full">
          <SelectValue />
        </SelectTrigger>
        <SelectContent>
          {items.map((item) => (
            <SelectItem key={item.value} value={item.value}>
              {item.label}
            </SelectItem>
          ))}
        </SelectContent>
      </Select>
    </div>
  );
}

function Field({
  label,
  value,
  onChange,
  numeric = false,
}: {
  label: string;
  value: string | number | undefined;
  onChange: (value: string) => void;
  numeric?: boolean;
}) {
  return (
    <label className="block space-y-1">
      {label}
      <Input
        key={value ?? ''}
        type={numeric ? 'number' : 'text'}
        step={numeric ? 'any' : undefined}
        defaultValue={value ?? ''}
        onBlur={(event) => {
          if (event.currentTarget.value !== String(value ?? ''))
            onChange(event.currentTarget.value);
        }}
        onKeyDown={(event) => {
          if (event.key === 'Enter') event.currentTarget.blur();
        }}
      />
    </label>
  );
}

function AddRecord({
  label,
  disabled,
  onAdd,
}: {
  label: string;
  disabled?: boolean;
  onAdd: (id: string) => void;
}) {
  const { t } = useTranslation('workspace');
  const [id, setId] = useState('');
  return (
    <div className="flex items-center gap-2">
      <Input aria-label={label} value={id} onChange={(event) => setId(event.target.value)} />
      <Button
        size="sm"
        disabled={disabled || !entityIdSchema.safeParse(id).success}
        onClick={() => {
          onAdd(id);
          setId('');
        }}
      >
        {t('typographyEditor.add')}
      </Button>
    </div>
  );
}

function StyleFields({
  id,
  style,
  typography,
  project,
  disabled,
  onChange,
}: {
  id: string;
  style: TextStyle;
  typography: AuthoringTypography;
  project: AuthoringProject;
  disabled: boolean;
  onChange: (patch: Partial<TextStyle>) => void;
}) {
  const { t } = useTranslation('workspace');
  const families = ['sys', ...Object.keys(typography.fontFamilies)];
  const audioAssetIds = Object.entries(project.assets)
    .filter(([, asset]) => parseAssetData(asset.data)?.kind === 'audio')
    .map(([assetId]) => assetId);
  const [feature, setFeature] = useState('');
  const [locale, setLocale] = useState('');
  const numeric = (field: 'size' | 'lineHeight' | 'letterSpacing', value: string) =>
    onChange({ [field]: value === '' ? undefined : Number(value) });
  return (
    <div className="space-y-3">
      <Choice
        label={t('typographyEditor.extends')}
        value={style.extends}
        options={eligibleStyleParents(typography.styles, id)}
        onChange={(value) => onChange({ extends: value })}
      />
      <Choice
        label={t('typographyEditor.fontFamily')}
        value={style.fontFamily}
        options={families}
        onChange={(value) => onChange({ fontFamily: value })}
      />
      <div className="grid grid-cols-2 gap-2">
        <Field
          label={t('typographyEditor.size')}
          numeric
          value={style.size}
          onChange={(value) => numeric('size', value)}
        />
        <Field
          label={t('typographyEditor.color')}
          value={style.color}
          onChange={(value) => onChange({ color: value || undefined })}
        />
        <Field
          label={t('typographyEditor.lineHeight')}
          numeric
          value={style.lineHeight}
          onChange={(value) => numeric('lineHeight', value)}
        />
        <Field
          label={t('typographyEditor.letterSpacing')}
          numeric
          value={style.letterSpacing}
          onChange={(value) => numeric('letterSpacing', value)}
        />
      </div>
      <h3 className="font-medium">{t('typographyEditor.features')}</h3>
      {Object.entries(style.openTypeFeatures ?? {}).map(([tag, value]) => (
        <div className="flex items-end gap-2" key={tag}>
          <Field
            label={tag}
            numeric
            value={value}
            onChange={(next) =>
              onChange({ openTypeFeatures: { ...style.openTypeFeatures, [tag]: Number(next) } })
            }
          />
          <Button
            size="sm"
            variant="outline"
            onClick={() => {
              const next = { ...style.openTypeFeatures };
              delete next[tag];
              onChange({ openTypeFeatures: next });
            }}
          >
            {t('typographyEditor.remove')}
          </Button>
        </div>
      ))}
      <div className="flex gap-2">
        <Input
          aria-label={t('typographyEditor.tag')}
          maxLength={4}
          value={feature}
          onChange={(event) => setFeature(event.target.value)}
        />
        <Button
          size="sm"
          disabled={
            !/^[\x20-\x7e]{4}$/.test(feature) ||
            Object.hasOwn(style.openTypeFeatures ?? {}, feature)
          }
          onClick={() => {
            onChange({ openTypeFeatures: { ...style.openTypeFeatures, [feature]: 1 } });
            setFeature('');
          }}
        >
          {t('typographyEditor.add')}
        </Button>
      </div>
      {(['outline', 'shadow', 'glow'] as const).map((effect) => (
        <div key={effect} className="space-y-2">
          <label className="flex items-center gap-2">
            <Switch
              disabled={disabled}
              checked={!!style[effect]}
              onCheckedChange={(checked) => {
                if (!checked) onChange({ [effect]: undefined });
                else if (effect === 'outline') onChange({ outline: { color: '#000000', size: 1 } });
                else if (effect === 'shadow')
                  onChange({ shadow: { color: '#000000', offset: { x: 2, y: 2 }, softness: 1 } });
                else onChange({ glow: { color: '#ffffff', radius: 2, intensity: 1 } });
              }}
            />
            {t(`typographyEditor.${effect}`)}
          </label>
          {style[effect] && (
            <Field
              label={t(`typographyEditor.${effect}Color`)}
              value={style[effect].color}
              onChange={(color) => onChange({ [effect]: { ...style[effect], color } })}
            />
          )}
          {effect === 'outline' && style.outline && (
            <Field
              label={t('typographyEditor.outlineSize')}
              numeric
              value={style.outline.size}
              onChange={(size) => onChange({ outline: { ...style.outline!, size: Number(size) } })}
            />
          )}
          {effect === 'shadow' && style.shadow && (
            <>
              {(['x', 'y'] as const).map((axis) => (
                <Field
                  key={axis}
                  label={t(
                    axis === 'x'
                      ? 'typographyEditor.shadowOffsetX'
                      : 'typographyEditor.shadowOffsetY',
                  )}
                  numeric
                  value={style.shadow!.offset[axis]}
                  onChange={(value) =>
                    onChange({
                      shadow: {
                        ...style.shadow!,
                        offset: { ...style.shadow!.offset, [axis]: Number(value) },
                      },
                    })
                  }
                />
              ))}
              <Field
                label={t('typographyEditor.shadowSoftness')}
                numeric
                value={style.shadow.softness}
                onChange={(value) =>
                  onChange({ shadow: { ...style.shadow!, softness: Number(value) } })
                }
              />
            </>
          )}
          {effect === 'glow' && style.glow && (
            <>
              <Field
                label={t('typographyEditor.glowRadius')}
                numeric
                value={style.glow.radius}
                onChange={(value) => onChange({ glow: { ...style.glow!, radius: Number(value) } })}
              />
              <Field
                label={t('typographyEditor.glowIntensity')}
                numeric
                value={style.glow.intensity}
                onChange={(value) =>
                  onChange({ glow: { ...style.glow!, intensity: Number(value) } })
                }
              />
            </>
          )}
        </div>
      ))}
      <h3 className="font-medium">{t('typographyEditor.material')}</h3>
      <MaterialApplicationEditor
        project={project}
        value={style.material ?? null}
        expectedRole="active-text"
        onChange={(value) => onChange({ material: value ?? undefined })}
      />
      <h3 className="font-medium">{t('typographyEditor.speechBlip')}</h3>
      <SpeechBlipEditor
        value={style.speechBlip}
        audioAssetIds={audioAssetIds}
        onChange={(next) =>
          onChange({
            speechBlip:
              next && !('enabled' in next) ? (next as SpeechBlipConfig) : undefined,
          })
        }
      />
      <h3 className="font-medium">{t('typographyEditor.localeOverrides')}</h3>
      {Object.entries(style.localeOverrides ?? {}).map(([key, override]) => {
        const update = (patch: Partial<typeof override>) =>
          onChange({
            localeOverrides: { ...style.localeOverrides, [key]: { ...override, ...patch } },
          });
        return (
          <div key={key} className="space-y-2 border-t pt-2">
            <div className="flex items-center justify-between">
              {key}
              <Button
                size="sm"
                variant="outline"
                onClick={() => {
                  const next = { ...style.localeOverrides };
                  delete next[key];
                  onChange({ localeOverrides: next });
                }}
              >
                {t('typographyEditor.remove')}
              </Button>
            </div>
            <Choice
              label={t('typographyEditor.fontFamily')}
              value={override.fontFamily}
              options={families}
              onChange={(value) => update({ fontFamily: value })}
            />
            {(['sizeScale', 'lineHeight', 'letterSpacing'] as const).map((field) => (
              <Field
                key={field}
                label={t(`typographyEditor.${field}`)}
                numeric
                value={override[field]}
                onChange={(value) => update({ [field]: value === '' ? undefined : Number(value) })}
              />
            ))}
          </div>
        );
      })}
      <Choice
        label={t('typographyEditor.addLocaleOverride')}
        value={locale}
        empty={t('typographyEditor.chooseLocale')}
        options={Object.keys(project.localization.locales).filter(
          (key) => !Object.hasOwn(style.localeOverrides ?? {}, key),
        )}
        onChange={(value) => setLocale(value ?? '')}
      />
      <Button
        size="sm"
        disabled={!locale || Object.hasOwn(style.localeOverrides ?? {}, locale)}
        onClick={() => {
          onChange({ localeOverrides: { ...style.localeOverrides, [locale]: {} } });
          setLocale('');
        }}
      >
        {t('typographyEditor.addOverride')}
      </Button>
    </div>
  );
}

export function TypographyEditor({ tab }: WorkbenchEditorProps) {
  const { t } = useTranslation('workspace');
  const project = useProjectStore((state) => state.admittedProject);
  const revision = useProjectStore((state) => state.projectRevision);
  const instanceId = useProjectStore((state) => state.projectInstanceId);
  const failure = useCommandStore((state) => state.nativeMutationFailure);
  const pending = useCommandStore((state) => state.nativeMutationPending);
  const typography = project?.typography ?? emptyTypography;
  const [familyId, setFamilyId] = useState('');
  const [styleId, setStyleId] = useState('');
  const [sample, setSample] = useState('The quick brown fox jumps over the lazy dog.\n0123456789');
  const [locale, setLocale] = useState('');
  const [error, setError] = useState<string | null>(null);
  const [previewError, setPreviewError] = useState<string | null>(null);
  const [lease, setLease] = useState<PreviewHostLease | null>(null);
  const [proof, setProof] = useState<{
    revision: number;
    inputs: unknown;
    id: string;
    result: AppliedPreviewDocumentResult;
  } | null>(null);
  const families = Object.keys(typography.fontFamilies);
  const styles = Object.keys(typography.styles);
  const selectedFamily = typography.fontFamilies[familyId] ? familyId : families[0];
  const selectedStyle = typography.styles[styleId]
    ? styleId
    : (typography.defaultStyle ?? styles[0]);
  const root = useMemo(
    () => ({ kind: 'text-style-preview' as const, recordId: selectedStyle ?? '' }),
    [selectedStyle],
  );
  const inputs = useMemo(
    () => ({ sampleText: sample, sampleTimeMs: 0, playback: true, ...(locale ? { locale } : {}) }),
    [sample, locale],
  );
  const handleApplied = useCallback(
    (result: AppliedPreviewDocumentResult) => {
      if (result.disposition === 'superseded' || !selectedStyle) return;
      setProof((previous) =>
        previous?.revision === revision &&
        previous.inputs === inputs &&
        previous.id === selectedStyle &&
        previous.result.sampleGeneration === result.sampleGeneration &&
        previous.result.revision === result.revision &&
        previous.result.projectInstanceId === result.projectInstanceId
          ? previous
          : { revision, inputs, id: selectedStyle, result },
      );
      setPreviewError(null);
    },
    [revision, inputs, selectedStyle],
  );
  const generation =
    !pending &&
    !failure &&
    proof?.revision === revision &&
    proof.inputs === inputs &&
    proof.id === selectedStyle &&
    proof.result.projectInstanceId === instanceId
      ? proof.result.sampleGeneration
      : undefined;
  if (!project) return null;
  const fonts = Object.keys(project.assets).filter(
    (id) => project.assets[id]?.data.kind === 'font',
  );
  function commit(edit: (next: AuthoringTypography) => void) {
    if (failure || pending) return;
    const before = project?.typography;
    try {
      const next = structuredClone(before ?? emptyTypography);
      edit(next);
      const parsed = authoringTypographySchema.safeParse(JSON.parse(JSON.stringify(next)));
      if (!parsed.success) {
        setError(parsed.error.issues[0]?.message ?? t('typographyEditor.invalid'));
        return;
      }
      void projectEdits
        .execute(() => {
          const current = useProjectStore.getState();
          if (
            current.projectInstanceId !== instanceId ||
            !jsonValuesEqual(
              toJsonValue(current.admittedProject?.typography ?? null),
              toJsonValue(before ?? null),
            )
          )
            throw new Error(t('typographyEditor.changed'));
          return defaultProjectFieldCommand(
            {
              path: '/typography',
              saveUnitId: SAVE_UNIT_IDS.typography,
              label: t('typographyEditor.edit'),
            },
            toJsonValue(parsed.data),
          );
        })
        .then((result) =>
          setError(
            result.ok ? null : (result.diagnostics[0]?.message ?? t('typographyEditor.rejected')),
          ),
        )
        .catch((reason: unknown) =>
          setError(reason instanceof Error ? reason.message : String(reason)),
        );
    } catch (reason) {
      setError(reason instanceof Error ? reason.message : String(reason));
    }
  }
  const family = selectedFamily ? typography.fontFamilies[selectedFamily] : undefined;
  const style = selectedStyle ? typography.styles[selectedStyle] : undefined;
  return (
    <div className="flex h-full min-h-0 text-sm">
      <div className="w-1/2 min-w-64 overflow-auto p-4">
        <h2 className="mb-3 font-medium" data-workbench-anchor="typography">
          {t('typographyEditor.title')}
        </h2>
        {error && (
          <p role="alert" className="mb-2 text-destructive">
            {error}
          </p>
        )}
        <fieldset disabled={!!failure || pending} className="space-y-4">
          <Choice
            label={t('typographyEditor.defaultFamily')}
            value={typography.defaultFontFamily}
            options={['sys', ...families]}
            onChange={(value) =>
              commit((next) => {
                next.defaultFontFamily = value;
              })
            }
          />
          <Choice
            label={t('typographyEditor.defaultStyle')}
            value={typography.defaultStyle}
            options={styles}
            onChange={(value) =>
              commit((next) => {
                next.defaultStyle = value;
              })
            }
          />
          <h3 className="font-medium">{t('typographyEditor.fallbackStack')}</h3>
          {typography.fallbackFontStack.map((id, index) => (
            <div key={index} className="flex items-center gap-2">
              <span className="flex-1">{id}</span>
              <Button
                size="sm"
                variant="outline"
                disabled={index === 0}
                onClick={() =>
                  commit((next) => {
                    [next.fallbackFontStack[index - 1], next.fallbackFontStack[index]] = [
                      next.fallbackFontStack[index]!,
                      next.fallbackFontStack[index - 1]!,
                    ];
                  })
                }
              >
                {t('typographyEditor.up')}
              </Button>
              <Button
                size="sm"
                variant="outline"
                onClick={() =>
                  commit((next) => {
                    next.fallbackFontStack.splice(index, 1);
                  })
                }
              >
                {t('typographyEditor.remove')}
              </Button>
            </div>
          ))}
          <Choice
            label={t('typographyEditor.addFallback')}
            value={undefined}
            empty={t('typographyEditor.chooseFamily')}
            options={['sys', ...families].filter(
              (id) => !typography.fallbackFontStack.includes(id),
            )}
            onChange={(value) => {
              if (value)
                commit((next) => {
                  next.fallbackFontStack.push(value);
                });
            }}
          />
          <h3 className="font-medium">{t('typographyEditor.families')}</h3>
          <Choice
            label={t('typographyEditor.fontFamily')}
            value={selectedFamily}
            options={families}
            empty={null}
            onChange={(value) => setFamilyId(value ?? '')}
          />
          <AddRecord
            label={t('typographyEditor.newFamily')}
            disabled={!fonts.length}
            onAdd={(id) => {
              if (id === 'sys' || typography.fontFamilies[id]) {
                setError(t('typographyEditor.duplicateFamily'));
                return;
              }
              commit((next) => {
                next.fontFamilies[id] = {
                  regular: { $ref: { collection: 'assets', id: fonts[0]! } },
                  syntheticStyles: true,
                };
              });
              setFamilyId(id);
            }}
          />
          {family && selectedFamily && (
            <>
              {(['regular', 'bold', 'italic', 'boldItalic'] as const).map((face) => (
                <Choice
                  key={face}
                  label={t(`typographyEditor.${face}`)}
                  value={family[face]?.$ref.id}
                  options={fonts}
                  empty={face === 'regular' ? null : t('typographyEditor.unassigned')}
                  onChange={(value) =>
                    commit((next) => {
                      const entry = next.fontFamilies[selectedFamily]!;
                      if (value) entry[face] = { $ref: { collection: 'assets', id: value } };
                      else if (face !== 'regular') delete entry[face];
                    })
                  }
                />
              ))}
              <label className="flex items-center gap-2">
                <Switch
                  disabled={!!failure || pending}
                  checked={family.syntheticStyles}
                  onCheckedChange={(value) => {
                    commit((next) => {
                      next.fontFamilies[selectedFamily]!.syntheticStyles = value;
                    });
                  }}
                />
                {t('typographyEditor.synthetic')}
              </label>
              <Button
                variant="outline"
                size="sm"
                onClick={() =>
                  commit((next) => {
                    delete next.fontFamilies[selectedFamily];
                  })
                }
              >
                {t('typographyEditor.deleteFamily')}
              </Button>
            </>
          )}
          <h3 className="font-medium">{t('typographyEditor.styles')}</h3>
          <Choice
            label={t('typographyEditor.style')}
            value={selectedStyle}
            options={styles}
            empty={null}
            onChange={(value) => setStyleId(value ?? '')}
          />
          <AddRecord
            label={t('typographyEditor.newStyle')}
            onAdd={(id) => {
              if (typography.styles[id]) {
                setError(t('typographyEditor.duplicateStyle'));
                return;
              }
              commit((next) => {
                next.styles[id] = {};
              });
              setStyleId(id);
            }}
          />
          {style && selectedStyle && (
            <>
              <StyleFields
                key={selectedStyle}
                id={selectedStyle}
                style={style}
                typography={typography}
                project={project}
                disabled={!!failure || pending}
                onChange={(patch) =>
                  commit((next) => {
                    next.styles[selectedStyle] = { ...next.styles[selectedStyle], ...patch };
                  })
                }
              />
              <Button
                size="sm"
                variant="outline"
                onClick={() =>
                  commit((next) => {
                    delete next.styles[selectedStyle];
                  })
                }
              >
                {t('typographyEditor.deleteStyle')}
              </Button>
            </>
          )}
        </fieldset>
      </div>
      <div className="flex min-w-0 flex-1 flex-col border-l">
        <div className="space-y-2 p-3">
          <Choice
            label={t('typographyEditor.previewStyle')}
            value={styleId}
            options={styles}
            empty={t('typographyEditor.projectDefault')}
            onChange={(value) => setStyleId(value ?? '')}
          />
          <Choice
            label={t('typographyEditor.previewLocale')}
            value={locale}
            options={Object.keys(project.localization.locales)}
            empty={t('typographyEditor.projectLocale')}
            onChange={(value) => setLocale(value ?? '')}
          />
          <label className="block">
            {t('typographyEditor.sample')}
            <textarea
              className="block w-full rounded border bg-background p-2"
              maxLength={16384}
              value={sample}
              onChange={(event) => setSample(event.target.value)}
            />
          </label>
          {previewError && (
            <p role="alert" className="text-destructive">
              {previewError}
            </p>
          )}
        </div>
        {selectedStyle ? (
          <>
            <TypographyPreviewControls
              key={`${instanceId}:${proof?.result.sampleGeneration ?? 0}`}
              lease={lease}
              generation={generation}
              onError={setPreviewError}
            />
            <DerivedPreviewPane
              ownerTabId={tab.id}
              previewMode="stage"
              shortcutFrameMode="passive-preview"
              root={root}
              inputs={inputs}
              className="min-h-0 flex-1 bg-zinc-950"
              onLease={setLease}
              onFocusedDocumentFailure={setPreviewError}
              onFocusedDocumentApplied={handleApplied}
            />
          </>
        ) : (
          <p className="p-3 text-muted-foreground">{t('typographyEditor.addStyleToPreview')}</p>
        )}
      </div>
    </div>
  );
}
