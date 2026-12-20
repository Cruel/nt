import { useEffect, useMemo, useState, type ReactNode } from 'react';
import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { CategorizedEditorLayout } from '@/components/CategorizedEditorLayout';
import {
  Dialog,
  DialogDescription,
  DialogFooter,
  DialogHeader,
  DialogPopup,
  DialogTitle,
} from '@/components/ui/dialog';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { Separator } from '@/components/ui/separator';
import { TagInput } from '@/components/tags/TagInput';
import { projectEdits } from '@/commands/project-editing';
import type { CommandRequest } from '@/commands/command-types';
import { MUTATION_SURFACE_ATTRIBUTIONS } from '@/project/save-unit-registry';
import { buildDefaultRecordTab } from '@/workbench/editor-registry';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { collectProjectTags } from '../../../shared/project-schema/authoring-tags';
import {
  authoringCollectionMetadata,
  type AuthoringCollectionKey,
} from '../../../shared/project-schema/authoring-collections';
import {
  isValidEntityId,
  type AuthoringProject,
} from '../../../shared/project-schema/authoring-project';
import { resolveArchetypeConfiguration } from '../../../shared/project-schema/authoring-archetypes';
import { parseInteractableData } from '../../../shared/project-schema/authoring-interactables';
import {
  defaultNewEntityWizardCollection,
  isNewEntityWizardCollection,
  newEntityWizardDefinition,
  newEntityWizardDefinitions,
} from './registry';
import type { NewEntityWizardDraft } from './types/common';

export interface NewEntityWizardDialogProps {
  open: boolean;
  project: AuthoringProject | null;
  initialCollection?: AuthoringCollectionKey | null;
  onOpenChange: (open: boolean) => void;
  onCreated?: (target: { collection: AuthoringCollectionKey; entityId: string }) => void;
}

function kebabIdFromLabel(label: string, fallback: string) {
  const normalized = label
    .normalize('NFKD')
    .replace(/[\u0300-\u036f]/g, '')
    .toLowerCase()
    .replace(/[^a-z0-9]+/g, '-')
    .replace(/^-+|-+$/g, '')
    .replace(/-{2,}/g, '-');
  const candidate = /^[a-z]/.test(normalized)
    ? normalized
    : normalized
      ? `${fallback}-${normalized}`
      : fallback;
  return candidate || fallback;
}

function defaultLabel(collection: AuthoringCollectionKey) {
  return `New ${authoringCollectionMetadata[collection].singularLabel}`;
}

const categories = newEntityWizardDefinitions.map(({ collection, icon: Icon, iconClassName }) => ({
  id: collection,
  label: authoringCollectionMetadata[collection].singularLabel,
  icon: ({ className }: { className?: string }) => (
    <Icon className={`${className} ${iconClassName}`} />
  ),
}));

function initialDraft(
  project: AuthoringProject,
  collection: AuthoringCollectionKey,
): NewEntityWizardDraft {
  const definition = newEntityWizardDefinition(collection);
  const label = defaultLabel(collection);
  return {
    basics: {
      collection,
      entityId: kebabIdFromLabel(label, authoringCollectionMetadata[collection].nodeType),
      label,
      description: '',
      tags: [],
      color: '',
    },
    options: definition.defaultOptions?.(project) ?? {},
  };
}

function FieldRow({ children }: { children: ReactNode }) {
  return <div className="space-y-1.5">{children}</div>;
}

function FieldLabel({ children }: { children: ReactNode }) {
  return (
    <Label className="text-[11px] font-medium uppercase tracking-wide text-muted-foreground">
      {children}
    </Label>
  );
}

export function NewEntityWizardDialog({
  open,
  project,
  initialCollection,
  onOpenChange,
  onCreated,
}: NewEntityWizardDialogProps) {
  const { t } = useTranslation('workspace');
  const openTab = useWorkbenchStore((store) => store.openTab);
  const [submitting, setSubmitting] = useState(false);
  const [collection, setCollection] = useState<AuthoringCollectionKey>(() => {
    if (initialCollection && isNewEntityWizardCollection(initialCollection))
      return initialCollection;
    return defaultNewEntityWizardCollection();
  });
  const [draft, setDraft] = useState<NewEntityWizardDraft | null>(null);
  const [idManuallyEdited, setIdManuallyEdited] = useState(false);
  const [error, setError] = useState<string | null>(null);

  useEffect(() => {
    if (!open || !project) return;
    const nextCollection =
      initialCollection && isNewEntityWizardCollection(initialCollection)
        ? initialCollection
        : defaultNewEntityWizardCollection();
    setCollection(nextCollection);
    setDraft(initialDraft(project, nextCollection));
    setIdManuallyEdited(false);
    setError(null);
  }, [initialCollection, open, project]);

  const definition = newEntityWizardDefinition(collection);
  const metadata = authoringCollectionMetadata[collection];
  const tagSuggestions = useMemo(
    () => (project && draft ? collectProjectTags(project, draft.basics.tags) : []),
    [draft, project],
  );

  if (!project || !draft) return null;

  function replaceDraft(next: NewEntityWizardDraft) {
    setDraft(next);
    setError(null);
  }

  function changeCollection(nextCollection: AuthoringCollectionKey) {
    if (nextCollection === collection) return;
    setCollection(nextCollection);
    replaceDraft(initialDraft(project!, nextCollection));
    setIdManuallyEdited(false);
  }

  function updateBasics(values: Partial<NewEntityWizardDraft['basics']>) {
    replaceDraft({ ...draft!, basics: { ...draft!.basics, ...values } });
  }

  function updateLabel(label: string) {
    const nextBasics = { ...draft!.basics, label };
    if (!idManuallyEdited) nextBasics.entityId = kebabIdFromLabel(label, metadata.nodeType);
    replaceDraft({ ...draft!, basics: nextBasics });
  }

  function setOption(key: string, value: string | boolean | number | null) {
    setDraft((current) =>
      current ? { ...current, options: { ...current.options, [key]: value } } : current,
    );
    setError(null);
  }

  async function submit() {
    if (!project || submitting) return;
    const activeProject = project;
    const activeDraft = draft!;
    const entityId = activeDraft.basics.entityId.trim();
    const label = activeDraft.basics.label.trim();
    if (!isValidEntityId(entityId)) {
      setError(
        'ID must be lowercase kebab-case, start with a letter, and contain only letters, numbers, and hyphens.',
      );
      return;
    }
    const extra = definition.buildPayload({ project: activeProject, draft: activeDraft });
    const setEntrypoint = collection === 'rooms' && activeDraft.options.setEntrypoint;
    const interactableArchetypeId =
      collection === 'interactables' &&
      typeof activeDraft.options.archetypeId === 'string' &&
      activeDraft.options.archetypeId !== '__none__'
        ? activeDraft.options.archetypeId
        : null;
    const inheritInteractableSprite =
      collection === 'interactables' && activeDraft.options.spriteId === '__inherit__';
    let effectiveInteractableData = null;
    if (interactableArchetypeId) {
      const createdData = parseInteractableData(extra.data);
      const archetype = resolveArchetypeConfiguration(activeProject, interactableArchetypeId);
      const inheritedData = createdData && archetype ? parseInteractableData(archetype.data) : null;
      if (!createdData || !inheritedData) {
        setError('Selected Interactable Archetype does not resolve to a valid configuration.');
        return;
      }
      effectiveInteractableData = {
        ...inheritedData,
        presentation: inheritInteractableSprite
          ? inheritedData.presentation
          : {
              ...inheritedData.presentation,
              visual: createdData.presentation.visual,
            },
      };
    }
    const useTransaction = Boolean(setEntrypoint || interactableArchetypeId);
    const requests: CommandRequest[] = [
      {
        type: 'entity.createRecord',
        label: `Create ${metadata.singularLabel}`,
        payload: {
          collection,
          entityId,
          label: label || undefined,
          description: activeDraft.basics.description.trim() || undefined,
          tags: activeDraft.basics.tags,
          color: activeDraft.basics.color.trim() || null,
          ...extra,
        },
        ...MUTATION_SURFACE_ATTRIBUTIONS.newEntity,
      },
    ];
    if (interactableArchetypeId && effectiveInteractableData) {
      requests.push({
        type: 'gameplay-instance.setArchetype',
        label: 'Set Interactable archetype',
        payload: {
          collection: 'interactables',
          entityId,
          archetypeId: interactableArchetypeId,
        },
        ...MUTATION_SURFACE_ATTRIBUTIONS.newEntity,
      });
      requests.push({
        type: 'interactable.replaceData',
        label: 'Set Interactable creation presentation',
        payload: { interactableId: entityId, data: effectiveInteractableData },
        ...MUTATION_SURFACE_ATTRIBUTIONS.newEntity,
      });
    }
    if (setEntrypoint) {
      requests.push({
        type: 'project.setEntrypoint',
        label: 'Set project entrypoint',
        payload: { target: { kind: 'room', id: entityId } },
        ...MUTATION_SURFACE_ATTRIBUTIONS.newEntity,
      });
    }
    setSubmitting(true);
    try {
      const result = useTransaction
        ? await projectEdits.batch(
            {
              label: `Create ${metadata.singularLabel}`,
              ...MUTATION_SURFACE_ATTRIBUTIONS.newEntity,
            },
            requests,
          )
        : await projectEdits.execute(requests[0]!);
      const failure = result.diagnostics.find((diagnostic) => diagnostic.severity === 'error');
      if (!result.ok || failure) {
        setError(failure?.message ?? 'Create command failed.');
        return;
      }
      const tab = buildDefaultRecordTab({
        id: `${collection}:${entityId}`,
        label: label || entityId,
        type: metadata.nodeType,
        collection,
        entityId,
      });
      if (tab) openTab(tab);
      onCreated?.({ collection, entityId });
      onOpenChange(false);
    } catch (error) {
      setError(error instanceof Error ? error.message : 'Create command failed.');
    } finally {
      setSubmitting(false);
    }
  }

  return (
    <Dialog
      open={open}
      onOpenChange={(next) => {
        if (!submitting) onOpenChange(next);
      }}
    >
      <DialogPopup className="!flex h-[min(42rem,calc(100vh-3rem))] !w-[calc(100vw-3rem)] !max-w-4xl flex-col gap-0 overflow-hidden p-0">
        <DialogHeader className="border-b px-5 py-3 pr-12">
          <DialogTitle className="text-sm font-semibold">{t('newRecord.title')}</DialogTitle>
          <DialogDescription className="sr-only">{metadata.singularLabel}</DialogDescription>
        </DialogHeader>
        <CategorizedEditorLayout
          className="min-h-0 flex-1"
          categories={categories}
          navigationLabel={t('newRecord.type')}
          activeCategory={collection}
          onCategoryChange={changeCollection}
          header={<h2 className="text-sm font-semibold">{metadata.singularLabel}</h2>}
        >
          <div key={collection} className="@container space-y-4">
            <p className="text-xs text-muted-foreground">
              {collection === 'animations' ? t('newRecord.animation') : definition.summary}
            </p>
            {error ? (
              <div className="rounded-lg border border-destructive/40 bg-destructive/10 p-3 text-xs text-destructive">
                {error}
              </div>
            ) : null}
            <div className="grid gap-3 @md:grid-cols-2">
              <FieldRow>
                <FieldLabel>Label</FieldLabel>
                <Input
                  aria-label="Entity label"
                  value={draft.basics.label}
                  onChange={(event) => updateLabel(event.currentTarget.value)}
                />
              </FieldRow>
              <FieldRow>
                <FieldLabel>ID</FieldLabel>
                <Input
                  aria-label="Entity ID"
                  value={draft.basics.entityId}
                  onChange={(event) => {
                    setIdManuallyEdited(true);
                    updateBasics({ entityId: event.currentTarget.value });
                  }}
                  placeholder="lowercase-kebab-id"
                />
              </FieldRow>
              {definition.basicFields !== 'identity-only' ? (
                <>
                  <FieldRow>
                    <FieldLabel>Tags</FieldLabel>
                    <TagInput
                      value={draft.basics.tags}
                      onChange={(tags) => updateBasics({ tags })}
                      suggestions={tagSuggestions}
                      placeholder="Add tag"
                    />
                  </FieldRow>
                  <FieldRow>
                    <FieldLabel>Color</FieldLabel>
                    <Input
                      aria-label="Entity color"
                      value={draft.basics.color}
                      onChange={(event) => updateBasics({ color: event.currentTarget.value })}
                      placeholder="#64748b or empty"
                    />
                  </FieldRow>
                  <div className="col-span-full space-y-1.5">
                    <FieldLabel>Description</FieldLabel>
                    <Input
                      aria-label="Entity description"
                      value={draft.basics.description}
                      onChange={(event) => updateBasics({ description: event.currentTarget.value })}
                      placeholder="Optional description"
                    />
                  </div>
                </>
              ) : null}
            </div>
            {definition.renderOptions ? (
              <>
                <Separator />
                {definition.renderOptions({ project, draft, setOption })}
              </>
            ) : null}
          </div>
        </CategorizedEditorLayout>
        <DialogFooter className="border-t px-5 py-3">
          <Button variant="ghost" disabled={submitting} onClick={() => onOpenChange(false)}>
            Cancel
          </Button>
          <Button
            onClick={submit}
            disabled={submitting || definition.supportLevel === 'external-flow'}
          >
            {definition.supportLevel === 'external-flow'
              ? 'Use asset import flow'
              : `Create ${metadata.singularLabel}`}
          </Button>
        </DialogFooter>
      </DialogPopup>
    </Dialog>
  );
}
