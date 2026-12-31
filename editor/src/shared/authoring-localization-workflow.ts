import type { AuthoringProject } from './project-schema/authoring-project';
import {
  messagePlaceholderNames,
  type AuthoringMessage,
  type DialogueCuePlacement,
  type LocalizationTranslation,
} from './project-schema/authoring-localization';
import {
  dialogueMessageCueContracts,
  structuredMessages,
  type DialogueCueContract,
} from './authoring-structured-messages';
import { collectManagedLuaLocalizationSources } from './managed-lua-localization-sources';
import type { AuthoringLuaSourceDescriptor } from './authoring-source-contracts';
import { collectRmlLocalizationSources } from './managed-rml-localization-sources';
import {
  cuePlacementFingerprint,
  projectActiveText,
  type DisplayedTextMarkup,
} from './project-schema/displayed-text';
import {
  localizationTrackingFingerprint,
  resolveLocalizationSourceIdentity,
} from './localization-source-tracking';

export type LocalizationFreshness = 'missing' | 'current' | 'outdated';
export type LocalizationAttention = 'presentation' | 'guidance';

export interface LocalizationMessageSourceView {
  readonly id: string;
  readonly kind: 'local' | 'named';
  readonly key?: string;
  readonly source: string;
  readonly arguments?: AuthoringMessage['arguments'];
  readonly pattern?: AuthoringMessage['pattern'];
  readonly context?: string;
  readonly translatorNote?: string;
  readonly sourcePath: string | null;
  readonly sourceEditPath: string | null;
  readonly usedIn: string | null;
  readonly usageNote: string | null;
  readonly dialogueCues?: readonly DialogueCueContract[];
  readonly dialogueMarkup?: DisplayedTextMarkup;
}

export interface LocalizationMessageWorkflowView extends LocalizationMessageSourceView {
  readonly sourceFingerprint: string;
  readonly presentationFingerprint: string;
  readonly guidanceFingerprint: string;
}

export interface LocalizationTargetWorkflowView extends LocalizationMessageWorkflowView {
  readonly locale: string;
  readonly translation: LocalizationTranslation | null;
  readonly freshness: LocalizationFreshness;
  readonly attention: readonly LocalizationAttention[];
}

export interface EffectiveLocalizationTarget {
  readonly target: LocalizationTranslation | null;
  readonly locale: string | null;
  readonly inherited: boolean;
}

function normalizeWhitespace(value: string): string {
  return value.replace(/\s+/gu, ' ').trim();
}

function activeTextObjectId(token: string): string | null {
  const match = /^\[obj=([^\]]+)\]$/u.exec(token);
  return match?.[1]?.trim() || null;
}

function normalizeLinguisticText(value: string): string {
  const objectIds: string[] = [];
  const parsed = projectActiveText(value);
  for (const token of parsed.tags) {
    const objectId = activeTextObjectId(token);
    if (objectId) objectIds.push(objectId);
  }
  const text = normalizeWhitespace(parsed.text.replace(/<[^>]*>/gu, ''));
  return objectIds.length > 0 ? `${text}\u0000objects:${objectIds.join('|')}` : text;
}

function normalizePlainLinguisticText(value: string): string {
  return normalizeWhitespace(value);
}

function normalizeRmlLinguisticText(value: string): string {
  return normalizeWhitespace(value.replace(/<[^>]*>/gu, ''));
}

function fingerprint(prefix: string, value: string): string {
  return localizationTrackingFingerprint(`${prefix}\u0000${value}`);
}

function patternFingerprintValue(
  pattern: AuthoringMessage['pattern'],
  normalizeText: (value: string) => string = (value) => value,
): string {
  if (!pattern) return '';
  if (pattern.kind === 'text') return JSON.stringify(['text', normalizeText(pattern.text)]);
  return JSON.stringify([
    pattern.kind,
    pattern.argument,
    Object.entries(pattern.cases)
      .sort(([left], [right]) => left.localeCompare(right))
      .map(([key, branch]) => [key, patternFingerprintValue(branch, normalizeText)]),
  ]);
}

function guidanceFingerprint(
  message: Pick<AuthoringMessage, 'context' | 'translatorNote'>,
): string {
  return fingerprint('guidance', `${message.context ?? ''}\u0000${message.translatorNote ?? ''}`);
}

interface DialogueCueView {
  readonly cues: readonly DialogueCueContract[];
  readonly markup: DisplayedTextMarkup;
}

/** Translations own placements only; every other cue field stays with the source. */
export function dialogueCuePlacements(
  cues: readonly DialogueCuePlacement[],
): DialogueCuePlacement[] {
  return cues.map(({ id, position }) => ({ id, position: { ...position } }));
}

function simpleView(
  id: string,
  message: AuthoringMessage,
  sourcePath: string | null,
  usedIn: string | null,
  usageNote: string | null,
  dialogue: DialogueCueView | undefined,
  workflow: boolean,
): LocalizationMessageSourceView {
  const sourceView: LocalizationMessageSourceView = {
    id,
    kind: message.kind,
    ...(message.kind === 'named' ? { key: message.key } : {}),
    source: message.source,
    ...(message.arguments === undefined ? {} : { arguments: message.arguments }),
    ...(message.pattern === undefined ? {} : { pattern: message.pattern }),
    ...(message.context === undefined ? {} : { context: message.context }),
    ...(message.translatorNote === undefined ? {} : { translatorNote: message.translatorNote }),
    sourcePath,
    sourceEditPath: sourcePath,
    usedIn,
    usageNote,
    ...(dialogue === undefined
      ? {}
      : { dialogueCues: dialogue.cues, dialogueMarkup: dialogue.markup }),
  };
  if (!workflow) return sourceView;
  const argumentContract = Object.entries(message.arguments ?? {})
    .sort(([left], [right]) => left.localeCompare(right))
    .map(([name, type]) => `${name}:${type}`)
    .join('|');
  const semanticPatternContract = patternFingerprintValue(message.pattern, normalizeLinguisticText);
  const presentationPatternContract = patternFingerprintValue(message.pattern);
  const dialogueCues = dialogue?.cues ?? [];
  const cueContract = dialogueCues.map((cue) => cue.id).join('|');
  const cuePresentation = dialogueCues.map(cuePlacementFingerprint).join('|');
  const sourceFingerprint = fingerprint(
    'semantic',
    `${normalizeLinguisticText(message.source)}\u0000${argumentContract}\u0000${semanticPatternContract}\u0000${cueContract}`,
  );
  const view: LocalizationMessageWorkflowView = {
    ...sourceView,
    sourceFingerprint,
    presentationFingerprint: fingerprint(
      'presentation',
      `${message.source}\u0000${presentationPatternContract}\u0000${cuePresentation}`,
    ),
    guidanceFingerprint: guidanceFingerprint(message),
  };
  return view;
}

export function localizationMessageWorkflowViews(
  project: AuthoringProject,
): readonly LocalizationMessageWorkflowView[] {
  return localizationMessageViews(project, true);
}

/** Source contracts used by validation, without workflow freshness fingerprinting. */
export function localizationMessageSourceViews(
  project: AuthoringProject,
  sourceDescriptors?: readonly AuthoringLuaSourceDescriptor[],
): readonly LocalizationMessageSourceView[] {
  return localizationMessageViews(project, false, sourceDescriptors);
}

/**
 * Exact source-view projection for an i18n/messages record-only edit. The
 * workspace must prove that other authored and external source inputs did
 * not change before using this function. Conflicting or new Message
 * identities always fall back to the full source extractor.
 */
export function updateLocalizationMessageSourceViews(
  before: AuthoringProject,
  after: AuthoringProject,
  prior: readonly LocalizationMessageSourceView[],
): readonly LocalizationMessageSourceView[] | null {
  const previousMessages = before.localization.messages;
  const currentMessages = after.localization.messages;
  const ids = Object.keys(previousMessages);
  if (
    ids.length !== Object.keys(currentMessages).length ||
    ids.some((id) => !Object.hasOwn(currentMessages, id)) ||
    JSON.stringify(before.localization.structuredMessageIds) !==
      JSON.stringify(after.localization.structuredMessageIds)
  )
    return null;
  const previousViews = new Map(prior.map((view) => [view.id, view]));
  const replacement = new Map<string, LocalizationMessageSourceView>();
  for (const id of ids) {
    const old = previousMessages[id]!;
    const updated = currentMessages[id]!;
    if (JSON.stringify(old) === JSON.stringify(updated)) continue;
    const oldView = previousViews.get(id);
    const sourcePath = `/localization/messages/${id.replaceAll('~', '~0').replaceAll('/', '~1')}/source`;
    if (
      !oldView ||
      oldView.sourcePath !== sourcePath ||
      oldView.sourceEditPath !== sourcePath ||
      oldView.usedIn !== null
    )
      return null;
    replacement.set(
      id,
      simpleView(
        id,
        updated,
        sourcePath,
        null,
        after.localization.usageNotes[id] ?? null,
        oldView.dialogueCues && oldView.dialogueMarkup
          ? { cues: oldView.dialogueCues, markup: oldView.dialogueMarkup }
          : undefined,
        false,
      ),
    );
  }
  return replacement.size === 0 ? prior : prior.map((view) => replacement.get(view.id) ?? view);
}

function localizationMessageViews(
  project: AuthoringProject,
  workflow: true,
): readonly LocalizationMessageWorkflowView[];
function localizationMessageViews(
  project: AuthoringProject,
  workflow: false,
  sourceDescriptors?: readonly AuthoringLuaSourceDescriptor[],
): readonly LocalizationMessageSourceView[];
function localizationMessageViews(
  project: AuthoringProject,
  workflow: boolean,
  sourceDescriptors?: readonly AuthoringLuaSourceDescriptor[],
): readonly LocalizationMessageSourceView[] {
  const views = new Map<string, LocalizationMessageSourceView>();
  const dialogueCueContracts = dialogueMessageCueContracts(project);
  for (const [id, message] of Object.entries(project.localization.messages))
    views.set(
      id,
      simpleView(
        id,
        message,
        `/localization/messages/${id.replaceAll('~', '~0').replaceAll('/', '~1')}/source`,
        null,
        project.localization.usageNotes[id] ?? null,
        dialogueCueContracts.get(id),
        workflow,
      ),
    );

  for (const occurrence of structuredMessages(project)) {
    const message: AuthoringMessage = { kind: 'local', source: occurrence.source };
    const view = simpleView(
      occurrence.id,
      message,
      occurrence.sourcePath,
      occurrence.usedIn,
      project.localization.usageNotes[occurrence.id] ?? null,
      occurrence.dialogueCues && occurrence.text
        ? { cues: occurrence.dialogueCues, markup: occurrence.text.markup }
        : undefined,
      workflow && !occurrence.text,
    );
    const structuredView =
      workflow && occurrence.text
        ? {
            ...view,
            guidanceFingerprint: guidanceFingerprint(message),
            sourceFingerprint: fingerprint(
              'semantic',
              `${
                occurrence.text.markup === 'active-text'
                  ? normalizeLinguisticText(occurrence.source)
                  : normalizePlainLinguisticText(occurrence.source)
              }\u0000${(occurrence.dialogueCues ?? []).map((cue) => cue.id).join('|')}`,
            ),
            presentationFingerprint: fingerprint(
              'presentation',
              `${occurrence.text.markup}\u0000${occurrence.source}\u0000${(
                occurrence.dialogueCues ?? []
              )
                .map(cuePlacementFingerprint)
                .join('|')}`,
            ),
          }
        : view;
    views.set(occurrence.id, structuredView);
  }

  for (const source of collectManagedLuaLocalizationSources(project, sourceDescriptors, false)) {
    source.occurrences.forEach((occurrence, ordinal) => {
      if (occurrence.kind === 'named') return;
      const candidate = source.source.occurrences[ordinal];
      if (!candidate) return;
      const id = resolveLocalizationSourceIdentity(
        project.localization,
        source.source,
        candidate,
      ).messageId;
      const selectorKind =
        occurrence.kind === 'plural' || occurrence.kind === 'select' ? occurrence.kind : null;
      const placeholderArguments = Object.fromEntries(
        messagePlaceholderNames(occurrence.source).map((name) => [name, 'printable' as const]),
      );
      const message: AuthoringMessage = {
        kind: 'local',
        source: occurrence.source,
        ...(selectorKind
          ? {
              arguments: {
                value: selectorKind === 'plural' ? ('plural-number' as const) : ('string' as const),
              },
              pattern: {
                kind: selectorKind,
                argument: 'value',
                cases: Object.fromEntries(
                  Object.entries(occurrence.cases ?? {}).map(([key, text]) => [
                    key,
                    { kind: 'text' as const, text },
                  ]),
                ),
              },
            }
          : Object.keys(placeholderArguments).length > 0
            ? { arguments: placeholderArguments }
            : {}),
        ...(occurrence.context === undefined ? {} : { context: occurrence.context }),
        ...(occurrence.translatorNote === undefined
          ? {}
          : { translatorNote: occurrence.translatorNote }),
      };
      views.set(id, {
        ...simpleView(
          id,
          message,
          source.source.sourcePath,
          source.source.sourcePath,
          project.localization.usageNotes[id] ?? null,
          undefined,
          workflow,
        ),
        sourceEditPath: null,
      });
    });
  }

  for (const source of collectRmlLocalizationSources(project)) {
    source.localNodes.forEach((node, ordinal) => {
      const candidate = source.source.occurrences[ordinal];
      if (!candidate) return;
      const id = resolveLocalizationSourceIdentity(
        project.localization,
        source.source,
        candidate,
      ).messageId;
      const argumentsContract = Object.fromEntries(
        messagePlaceholderNames(node.content).map((name) => [name, 'printable' as const]),
      );
      const argumentFingerprint = workflow
        ? Object.entries(argumentsContract)
            .sort(([left], [right]) => left.localeCompare(right))
            .map(([name, type]) => `${name}:${type}`)
            .join('|')
        : '';
      const semantic = workflow ? normalizeRmlLinguisticText(node.content) : '';
      views.set(id, {
        id,
        kind: 'local',
        source: node.content,
        ...(Object.keys(argumentsContract).length > 0 ? { arguments: argumentsContract } : {}),
        sourcePath: source.source.sourcePath,
        sourceEditPath: null,
        usedIn: source.source.sourcePath,
        usageNote: project.localization.usageNotes[id] ?? null,
        ...(workflow
          ? {
              sourceFingerprint: fingerprint('semantic', `${semantic}\u0000${argumentFingerprint}`),
              presentationFingerprint: fingerprint('presentation', node.content),
              guidanceFingerprint: fingerprint('guidance', ''),
            }
          : {}),
      });
    });
  }

  return Object.freeze([...views.values()].sort((left, right) => left.id.localeCompare(right.id)));
}

export function localizationMessageWorkflowView(
  project: AuthoringProject,
  messageId: string,
): LocalizationMessageWorkflowView | null {
  return (
    localizationMessageWorkflowViews(project).find((message) => message.id === messageId) ?? null
  );
}

export function effectiveLocalizationTarget(
  project: AuthoringProject,
  locale: string,
  messageId: string,
): EffectiveLocalizationTarget {
  const visited = new Set<string>();
  let current: string | null = locale;
  while (current && current !== project.localization.sourceLocale && !visited.has(current)) {
    visited.add(current);
    const target = project.localization.translations[current]?.[messageId];
    if (target) return { target, locale: current, inherited: current !== locale };
    current = project.localization.locales[current]?.parentLocale ?? null;
  }
  return { target: null, locale: null, inherited: false };
}

export function localizationTargetWorkflowView(
  project: AuthoringProject,
  locale: string,
  message: LocalizationMessageWorkflowView,
): LocalizationTargetWorkflowView {
  const effective = effectiveLocalizationTarget(project, locale, message.id);
  const translation = effective.target;
  const freshness: LocalizationFreshness = !translation
    ? 'missing'
    : translation.useSource || translation.sourceFingerprint === message.sourceFingerprint
      ? 'current'
      : 'outdated';
  const attention: LocalizationAttention[] = [];
  if (translation && !translation.useSource) {
    if (
      translation.acknowledgedPresentationFingerprint !== undefined &&
      translation.acknowledgedPresentationFingerprint !== message.presentationFingerprint
    )
      attention.push('presentation');
    if (
      translation.acknowledgedGuidanceFingerprint !== undefined &&
      translation.acknowledgedGuidanceFingerprint !== message.guidanceFingerprint
    )
      attention.push('guidance');
  }
  return { ...message, locale, translation, freshness, attention: Object.freeze(attention) };
}

export function createLocalizationTranslation(
  message: LocalizationMessageWorkflowView,
  text: string,
  origin: LocalizationTranslation['origin'] = 'human',
  options: Readonly<{
    provider?: string;
    model?: string;
    review?: LocalizationTranslation['review'];
  }> = {},
): LocalizationTranslation {
  return {
    text,
    sourceFingerprint: message.sourceFingerprint,
    origin,
    review: options.review ?? 'needs-review',
    acknowledgedPresentationFingerprint: message.presentationFingerprint,
    acknowledgedGuidanceFingerprint: message.guidanceFingerprint,
    ...(message.dialogueCues === undefined
      ? {}
      : { dialogueCues: dialogueCuePlacements(message.dialogueCues) }),
    ...(options.provider === undefined ? {} : { provider: options.provider }),
    ...(options.model === undefined ? {} : { model: options.model }),
  };
}

export function createUseSourceLocalizationTarget(
  message: LocalizationMessageWorkflowView,
): LocalizationTranslation {
  return {
    text: '',
    sourceFingerprint: message.sourceFingerprint,
    origin: 'unknown',
    review: 'reviewed',
    acknowledgedPresentationFingerprint: message.presentationFingerprint,
    acknowledgedGuidanceFingerprint: message.guidanceFingerprint,
    useSource: true,
  };
}
