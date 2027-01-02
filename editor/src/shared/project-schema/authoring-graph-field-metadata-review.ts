import type {
  AuthoringFieldGraphEffect,
  AuthoringGraphInputClassification,
} from '../authoring-dependency-contracts';
import { parseJsonPointer, type JsonPointer } from '../json-pointer';
import { authoringProjectSchema } from './authoring-project';

interface ZodDefinition {
  type?: string;
  shape?: Record<string, unknown>;
  element?: unknown;
  valueType?: unknown;
  options?: readonly unknown[];
  items?: readonly unknown[];
  innerType?: unknown;
  left?: unknown;
  right?: unknown;
  getter?: () => unknown;
}
export interface AuthoringGraphFieldMetadata extends AuthoringGraphInputClassification {
  schemaRoot: string;
}

const NONE = Object.freeze({ kind: 'none' } as const);
const OWNER = Object.freeze({ kind: 'owner-contribution' } as const);
const SOURCE = Object.freeze({ kind: 'source-analysis' } as const);
const SYMBOL = Object.freeze({ kind: 'symbol-definition' } as const);

function valueDependent(classify: string): AuthoringFieldGraphEffect {
  return Object.freeze({ kind: 'value-dependent', classify });
}

function schemaDefinition(schema: unknown): ZodDefinition | undefined {
  return (schema as { _zod?: { def?: ZodDefinition } })._zod?.def;
}

function collectSchemaLeafPaths(schema: unknown, output: Set<JsonPointer>): void {
  // Keep this iterative so deeply composed schema graphs do not depend on host recursion depth.
  const pending: Array<{
    schema: unknown;
    path: readonly string[];
    ancestors: ReadonlySet<unknown>;
  }> = [{ schema, path: [], ancestors: new Set() }];

  while (pending.length > 0) {
    const current = pending.pop();
    if (!current) continue;

    if (current.ancestors.has(current.schema)) {
      output.add(`/${current.path.join('/')}`);
      continue;
    }

    const nextAncestors = new Set(current.ancestors);
    nextAncestors.add(current.schema);
    const definition = schemaDefinition(current.schema);
    if (!definition) {
      output.add(`/${current.path.join('/')}`);
      continue;
    }

    if (definition.type === 'object' && definition.shape) {
      for (const key of Object.keys(definition.shape)) {
        if (current.path.length === 0 && key === 'editor') continue;
        pending.push({
          schema: definition.shape[key],
          path: [...current.path, key],
          ancestors: nextAncestors,
        });
      }
      continue;
    }
    if (definition.type === 'array' && definition.element) {
      pending.push({
        schema: definition.element,
        path: [...current.path, '*'],
        ancestors: nextAncestors,
      });
      continue;
    }
    if (definition.type === 'record' && definition.valueType) {
      pending.push({
        schema: definition.valueType,
        path: [...current.path, '*'],
        ancestors: nextAncestors,
      });
      continue;
    }
    if (definition.type === 'union' && definition.options) {
      for (const option of definition.options) {
        pending.push({ schema: option, path: current.path, ancestors: nextAncestors });
      }
      continue;
    }
    if (definition.type === 'tuple' && definition.items) {
      for (const item of definition.items) {
        pending.push({ schema: item, path: [...current.path, '*'], ancestors: nextAncestors });
      }
      continue;
    }
    if (definition.type === 'intersection' && definition.left && definition.right) {
      pending.push({ schema: definition.left, path: current.path, ancestors: nextAncestors });
      pending.push({ schema: definition.right, path: current.path, ancestors: nextAncestors });
      continue;
    }
    if (definition.innerType) {
      pending.push({ schema: definition.innerType, path: current.path, ancestors: nextAncestors });
      continue;
    }
    if (definition.getter) {
      pending.push({ schema: definition.getter(), path: current.path, ancestors: nextAncestors });
      continue;
    }
    output.add(`/${current.path.join('/')}`);
  }
}

function schemaRootForPath(path: JsonPointer): string {
  return parseJsonPointer(path)[0] ?? '';
}

type ReviewedFieldEffectCode = 'n' | 'o' | 's' | 'y' | 't' | 'a' | 'l' | 'p' | 'v';

// One explicitly reviewed effect code for every sorted schema leaf. The shape fingerprints below
// pin the leaf ordering. There is deliberately no inferred leaf-name rule and no implicit `none`.
// n=none, o=owner, s=source, y=symbol, t=structural, a=asset reverse impact,
// l=localization reverse impact, p=property assignment, v=structural variant.
const REVIEWED_FIELD_EFFECT_CODES =
  'nnaanannnnnnannyonnnnnnnnonoonoonnonnnnvoonnnnonoonnnoonoyopooonnsssssssssvnsnoonsnooonnnsoonnssssss' +
  'sssovsnnonnoooonnsssssssssvnsnoonsnoooonnsssssssssovsnnoonnnnoyopoonnnnoooonoyopnsssssssssvnsnoonooo' +
  'oonoooonoooonsnoonooonnsssssssssovsnoonoonnoonoyopoooooooooooonnnoonsnnnoonnoonsnnnnsssssssssnnnnyol' +
  'yyooooononsssssssssovsnnnoonnnnoonoonsssssssssovsnnoyoponnnnnnnoonnoonnnnnnnnnnyonnnnnnnnyonnnoonno' +
  'ooosssssssssvnsnoononnonnsssssssssoonsssssssssovsnnoonnnnnsssssssssvnsnooooonnnnnnsssssssssvnsnoonon' +
  'oonnnnsssssssssvnsnoonooononnnsnoonsnoonsnoonsnoosssssssssnnsnoosssssssssnnsnoosssssssssvnsnooooonnn' +
  'nnnonnsssssssssovsnoooosssssssssvnsnooooononnoyopoooonnoooonnnoonsssssssssvnsnoooonoonoooonnnooooonn' +
  'nnnnnnnnnsssssssssvnsnoooonnnnononoonoonnnsssssssssvnsnoonsnooonsssssssssovsnonnnsssssssssovsnnnnnnn' +
  'soonnnsssssssssovsnnnnnoonnnnnoyopnnnoovsnyonnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnn' +
  'nnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnoonnnnnnoooooooooooooooooonnoonoonnnnnnoonnnnnnnnnnnnnnnyossnoonsnn' +
  'nnoonoonnonnnnoosnnnosnnnnnnoooooonoooooonoonnnnnyonnnnnnyonsssssssssovsnnsssssssssnnsnoooooonsnoono' +
  'oonnsssssssssovssnoonoonnnnnnoyop';

const EXPLICIT_FIELD_EFFECTS: readonly [RegExp, AuthoringFieldGraphEffect][] = Object.freeze([
  // Speech synchronization changes executable cue content, including reference edges.
  [/^\/(?:scenes|dialogues)\/\*\/data\/.*\/speechSync$/, OWNER],
  // Reveal policy decides which timing tracks are required and which are prepared.
  [/^\/dialogues\/\*\/data\/.*\/revealSync(?:\/|$)/, OWNER],
  // Character Expression intensity beside each expressionId selection.
  [
    /^\/dialogues\/\*\/data\/blocks\/\*\/segments\/\*\/cues\/\*\/mutation\/(?:content\/)?weight$/,
    OWNER,
  ],
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/children\/\*\/weight$/, OWNER],
  // Spatial record identity and all descendants contribute to the immutable
  // Stage/Composition dependency graph; changing a Room mount changes its roots.
  [/^\/(?:stages|compositions|motion-tracks)\/\*\/id$/, SYMBOL],
  [/^\/(?:stages|compositions|motion-tracks)\/\*\/(?:label|description)$/, NONE],
  [/^\/(?:stages|compositions|motion-tracks)\/\*\//, OWNER],
  [/^\/rooms\/\*\/data\/stages\//, OWNER],
  [/^\/rooms\/\*\/data\/dropSurfaces(?:\/|$)/, OWNER],
  // Explicit Drop selection is executable Gameplay Command content.
  [
    /\/(?:effects|instructions|beforeEnter|afterEnter|beforeLeave|afterLeave|onEnterRejected|onLeaveRejected|onRejected)\/\*\/drop(?:\/|$)/,
    OWNER,
  ],
  [/^\/rooms\/\*\/data\/reachability\//, OWNER],
  [/^\/rooms\/\*\/data\/regionBindings\//, OWNER],
  [/^\/rooms\/\*\/data\/exits\/\*\/transition\/resetContinuous$/, OWNER],
  [/^\/settings\/presentation\/roomNavigationTransition\/resetContinuous$/, OWNER],
  [/^\/rooms\/\*\/data\/exits\/\*\/transition\/(?:material|stage|track|easing)(?:\/|$)/, OWNER],
  [
    /^\/settings\/presentation\/roomNavigationTransition\/(?:material|stage|track|easing)(?:\/|$)/,
    OWNER,
  ],
  // #197 replaces detached localization catalogs with canonical Message identity, locale policy,
  // and sparse target storage. Default locale preserves its prior reviewed slot; the replacement
  // leaves all participate in localization reverse impact without shifting unrelated legacy effects.
  [
    /^\/localization\/locales\/\*\/(?:displayName|parentLocale|supported)$/,
    valueDependent('localization-catalog-entry'),
  ],
  [
    /^\/localization\/messages\/\*\/(?:key|kind|source)$/,
    valueDependent('localization-catalog-entry'),
  ],
  [/^\/localization\/messages\/\*\/arguments\/\*$/, valueDependent('localization-catalog-entry')],
  // #209 adds recursive plural/select Message grammar. Every selector/case/text leaf changes the
  // compiled localization catalog and therefore participates in the same reverse-impact family.
  [/^\/localization\/messages\/\*\/pattern(?:\/|$)/, valueDependent('localization-catalog-entry')],
  [/^\/localization\/messages\/\*\/(?:context|translatorNote)$/, NONE],
  [/^\/localization\/structuredMessageIds\/\*$/, valueDependent('localization-catalog-entry')],
  [/^\/localization\/usageNotes\/\*$/, NONE],
  [/^\/localization\/sourceLocaleLock$/, NONE],
  [/^\/localization\/audioLocales(?:\/.*)?$/, NONE],
  [
    /^\/localization\/sourceMessageTracking\/\*\/(?:anchorFingerprint|family|occurrences\/\*\/(?:anchorFingerprint|contextSnapshot|messageId|ordinal|sourceFingerprint|sourceSnapshot|structuralFingerprint|translatorNoteSnapshot)|ownerKey|sourcePath|sourceSnapshotFingerprint)$/,
    valueDependent('localization-catalog-entry'),
  ],
  [/^\/localization\/orphanedMessages(?:\/|$)/, NONE],
  [/^\/localization\/sourceLocale$/, valueDependent('localization-catalog-entry')],
  [/^\/localization\/translations\/\*\/\*$/, valueDependent('localization-catalog-entry')],
  [
    /^\/localization\/translations\/\*\/\*\/(?:acknowledgedGuidanceFingerprint|acknowledgedPresentationFingerprint|model|origin|provider|review|sourceFingerprint|text|useSource)$/,
    valueDependent('localization-catalog-entry'),
  ],
  [
    /^\/localization\/translations\/\*\/\*\/pattern(?:\/|$)/,
    valueDependent('localization-catalog-entry'),
  ],
  // #214 stores target-locale Dialogue Cue placements alongside translated Message text. Cue IDs
  // preserve semantic identity/order while positions and tie-break order affect locale realization.
  [
    /^\/localization\/translations\/\*\/\*\/dialogueCues(?:\/|$)/,
    valueDependent('localization-catalog-entry'),
  ],
  // #215 localized physical realizations affect resource resolution while semantic Asset refs stay stable.
  // Treat every mapping/status leaf as localization-driven Asset resolution input so graph invalidation
  // follows the existing Project graph rather than introducing a second localization-only asset graph.
  [/^\/localization\/assets(?:\/|$)/, valueDependent('localization-asset-realization')],
  // #157 adds persisted supplemental prefetch intent. Every hint leaf changes the generated Flow
  // Prediction Index and therefore the owning Project tooling/runtime optimization projection.
  [/^\/prefetchHints(?:\/|$)/, OWNER],
  // #122 replaces the Interaction-only instruction union and Dialogue-only effect union with the
  // shared recursive Gameplay Command vocabulary. Legacy-equivalent leaves are path-mapped below;
  // genuinely new typed operands, result bindings, quantity/configuration forms, and recursive
  // branch structure contribute to the owning host. Lua command source remains source-analyzed.
  [
    /^(?:\/undefinedInteractionProgram\/instructions\/\*|\/verbs\/\*\/data\/defaultProgram\/instructions\/\*|\/interactions\/\*\/data\/rules\/\*\/program\/instructions\/\*|\/dialogues\/\*\/data\/(?:blocks\/\*\/segments\/\*|edges\/\*)\/effects\/\*)(?:\/(?:then|else)\/\*)+\/source$/,
    SOURCE,
  ],
  [
    /^(?:\/undefinedInteractionProgram\/instructions\/\*|\/verbs\/\*\/data\/defaultProgram\/instructions\/\*|\/interactions\/\*\/data\/rules\/\*\/program\/instructions\/\*|\/dialogues\/\*\/data\/(?:blocks\/\*\/segments\/\*|edges\/\*)\/effects\/\*)\/condition\/source$/,
    SOURCE,
  ],
  [
    /^(?:\/undefinedInteractionProgram\/instructions\/\*|\/verbs\/\*\/data\/defaultProgram\/instructions\/\*|\/interactions\/\*\/data\/rules\/\*\/program\/instructions\/\*|\/dialogues\/\*\/data\/(?:blocks\/\*\/segments\/\*|edges\/\*)\/effects\/\*)\/condition(?:\/|$)/,
    OWNER,
  ],
  [
    /^(?:\/undefinedInteractionProgram\/instructions\/\*|\/verbs\/\*\/data\/defaultProgram\/instructions\/\*|\/interactions\/\*\/data\/rules\/\*\/program\/instructions\/\*|\/dialogues\/\*\/data\/(?:blocks\/\*\/segments\/\*|edges\/\*)\/effects\/\*)(?=.*\/(?:then|else)\/\*)/,
    OWNER,
  ],
  [
    /^(?:\/undefinedInteractionProgram\/instructions\/\*|\/verbs\/\*\/data\/defaultProgram\/instructions\/\*|\/interactions\/\*\/data\/rules\/\*\/program\/instructions\/\*|\/dialogues\/\*\/data\/(?:blocks\/\*\/segments\/\*|edges\/\*)\/effects\/\*)\/(?:owner|trait|subject|location|result|matcher|sourceInventory|definition|receiver|donor|instance)(?:\/|$)/,
    OWNER,
  ],
  [
    /^(?:\/undefinedInteractionProgram\/instructions\/\*|\/verbs\/\*\/data\/defaultProgram\/instructions\/\*|\/interactions\/\*\/data\/rules\/\*\/program\/instructions\/\*|\/dialogues\/\*\/data\/(?:blocks\/\*\/segments\/\*|edges\/\*)\/effects\/\*)\/(?:propertyId|mode|quantity|result)$/,
    OWNER,
  ],
  // #115 alignment completes the shared Gameplay Command surface with explicit Room-presentation
  // policy, contextual Inventory lifetime controls, and the distinct Navigate Exit / Change Room
  // commands. These fields are all owner-local execution shape at every shared-command host.
  [
    /^(?:\/undefinedInteractionProgram\/instructions\/\*|\/verbs\/\*\/data\/defaultProgram\/instructions\/\*|\/interactions\/\*\/data\/rules\/\*\/program\/instructions\/\*|\/dialogues\/\*\/data\/(?:blocks\/\*\/segments\/\*|edges\/\*)\/effects\/\*)\/(?:roomPresentation|useTriggerAnchor|parentToTriggeringLayout|coexist|exitId)$/,
    OWNER,
  ],
  [
    /^(?:\/undefinedInteractionProgram\/instructions\/\*|\/verbs\/\*\/data\/defaultProgram\/instructions\/\*|\/interactions\/\*\/data\/rules\/\*\/program\/instructions\/\*|\/dialogues\/\*\/data\/(?:blocks\/\*\/segments\/\*|edges\/\*)\/effects\/\*)\/room(?:\/|$)/,
    OWNER,
  ],
  [
    /^\/dialogues\/\*\/data\/(?:blocks\/\*\/segments\/\*|edges\/\*)\/effects\/\*\/(?:id|enabled|visible|message|scene|dialogue)(?:\/|$)/,
    OWNER,
  ],
  [
    /^(?:\/undefinedInteractionProgram\/instructions\/\*|\/verbs\/\*\/data\/defaultProgram\/instructions\/\*|\/interactions\/\*\/data\/rules\/\*\/program\/instructions\/\*|\/dialogues\/\*\/data\/(?:blocks\/\*\/segments\/\*|edges\/\*)\/effects\/\*)\/source\//,
    OWNER,
  ],
  // #123 adopts the same Gameplay Command vocabulary for Scene mutation batches and choice
  // effects. Scene command operands/results remain part of the owning Scene contribution, while
  // Lua command/predicate source stays source-analyzed just like the other Gameplay Command hosts.
  [
    /^\/scenes\/\*\/data\/events\/\*\/(?:operations\/\*|options\/\*\/effects\/\*)(?:\/(?:then|else)\/\*)*\/source$/,
    SOURCE,
  ],
  [
    /^\/scenes\/\*\/data\/events\/\*\/(?:operations\/\*|options\/\*\/effects\/\*)(?:\/(?:then|else)\/\*)*\/condition\/source$/,
    SOURCE,
  ],
  [/^\/scenes\/\*\/data\/events\/\*\/options\/\*\/effects\/\*/, OWNER],
  // #121 expands every existing Condition host into the same recursive typed Condition contract.
  // These are genuinely new leaves relative to the prior Always/Variable/Lua union. Keep the
  // previously reviewed legacy leaves aligned while classifying recursive structure and typed
  // operand/matcher leaves as owner contributions. Lua `source` leaves retain their existing
  // source-analysis classifications below/through preserved review slots.
  [
    /^(?!.*\/additionalDependencies\/).*\/(?:condition|guard|availability|visibility|canEnter|canLeave|waitCondition)(?=\/|$)(?=.*(?:\/conditions\/\*|\/condition$|\/owner\/|\/propertyId$|\/trait\/|\/present$|\/subject\/|\/location\/|\/inventory\/|\/matcher\/|\/quantity$|\/bindingId$|\/slotId$))/,
    OWNER,
  ],
  [/^\/bootstrapModule\//, OWNER],
  [/^\/assets\/\*\/data\/imageMetadata\//, OWNER],
  [/^\/assets\/\*\/data\/audioLoop\//, OWNER],
  [/^\/assets\/\*\/data\/speechSidecar$/, OWNER],
  // Timing names Dialogues but adds no graph edge; Speech Sidecar diagnostics check those names.
  [/^\/speech\//, NONE],
  [/^\/assets\/\*\/data\/videoEncoding(?:\/|$)/, OWNER],
  [/^\/assets\/\*\/data\/videoSubtitles(?:\/|$)/, OWNER],
  [/^\/assets\/\*\/data\/videoMarkers(?:\/|$)/, OWNER],
  [/^\/assets\/\*\/data\/videoMarkerOverrides(?:\/|$)/, OWNER],
  // Model bindings and declared physical dependencies change the owning
  // Asset's preparation contract and its typed Image reference edges.
  [/^\/assets\/\*\/data\/(?:modelBindings|modelDependencies)(?:\/|$)/, OWNER],
  [/\/inventor(?:y|ies)\//, OWNER],
  // #116 introduces the canonical project-level declared Interactable Instance registry. Every
  // registry field contributes directly to the runtime world projection; definition records remain
  // reusable immutable configuration and no longer own initial state.
  [/^\/interactableInstances\//, OWNER],
  // #117 adds intrinsic stackability and an optional quantity ceiling to reusable Interactable
  // definitions. Both alter the owning definition's compiled/runtime quantity contract.
  [/^\/interactables\/\*\/data\/(?:stackable|stackLimit)$/, OWNER],
  [/^\/interactables\/\*\/data\/features\//, OWNER],
  // #139 makes Feature Property declarations owner-local. Interactable-definition Features
  // contribute reusable schemas/Defaults; Room Features contribute concrete local Values.
  [
    /^\/interactables\/\*\/data\/features\/\*\/(?:defaultProperties|localProperties)(?:\/|$)/,
    OWNER,
  ],
  [/^\/interactables\/\*\/data\/presentation\/(?:inputRegions|mesh)(?:\/|$)/, OWNER],
  [/\/feature\//, OWNER],
  [/\/featureId$/, OWNER],
  [/^\/rooms\/\*\/data\/features\//, OWNER],
  [/^\/rooms\/\*\/data\/features\/\*\/(?:defaultProperties|localProperties)(?:\/|$)/, OWNER],
  // #74 adds direct Room Hook Registry mappings at the preserved authoring schema version.
  // Hook kind, stable module reference, and named export all contribute runtime dependencies.
  [/^\/rooms\/\*\/data\/scriptHooks\//, OWNER],
  // #80/#81 add the reusable Layout Mount contract at the preserved authoring schema version.
  // Inputs, signals, recursive State Shapes, and HUD contracts (#1101) change the Layout runtime/save contribution and preview.
  [/^\/layouts\/\*\/data\/contract\//, OWNER],
  // #86 adds the replaceable Command Builder System Layout at the preserved authoring schema
  // version. Its Layout reference contributes to runtime/UI dependency and preview invalidation.
  [/^\/settings\/ui\/systemLayouts\/command-builder\//, OWNER],
  [/^\/settings\/ui\/systemLayouts\/scene-text\//, OWNER],
  [/^\/settings\/ui\/systemLayouts\/scene-choice\//, OWNER],
  [/^\/settings\/ui\/systemLayouts\/dialogue\//, OWNER],
  [/^\/settings\/dialogueLineMetaShape(?:\/|$)/, OWNER],
  [/^\/settings\/rollback(?:\/|$)/, OWNER],
  [/^\/settings\/video(?:\/|$)/, OWNER],
  [/^\/export\/profiles\/\*\/video(?:\/|$)/, OWNER],
  // #417 adds the Licenses shell Layout as a new authoring dependency at the same schema version.
  [/^\/settings\/ui\/systemLayouts\/licenses\//, OWNER],
  // Inventory presentation settings contribute to runtime dependency and preview invalidation.
  // The Project Inventory itself is canonical rather than selected through settings.
  [/^\/settings\/inventory(?:\/|$)/, OWNER],
  // #126 adds the reusable Verb Menu Layout override. Its Layout reference contributes to the
  // Project runtime/UI dependency and preview invalidation just like the Inventory defaults.
  [/^\/settings\/interaction(?:\/|$)/, OWNER],
  // #96 replaces provisional Scene steps/default presentation with ordered Events and an
  // invocation-local Stage at the preserved authoring schema version. Timeline/dependency leaves
  // and the Stage discriminator/staged-Room reference are genuinely new owner contributions;
  // equivalent Event operation and blank-Stage presentation leaves are path-mapped below to their
  // previously reviewed step/default presentation effects.
  [/^\/scenes\/\*\/data\/stage\/kind$/, OWNER],
  [/^\/scenes\/\*\/data\/stage\/room\//, OWNER],
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/timeline\//, OWNER],
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/completionDependencies\//, OWNER],
  // #97 replaces the generic Scene continuation target with explicit typed Scene inputs,
  // Outcomes, Scene call/detached-start bindings, and terminal control. These are all owner-local
  // execution contract fields and therefore directly affect the Scene dependency contribution.
  [/^\/scenes\/\*\/data\/(?:inputs|outcomes|terminal)\//, OWNER],
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/(?:scene|inputs)(?:\/|$)/, OWNER],
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/owner$/, OWNER],
  // #99 adds explicit Scene presentation ownership plus typed semantic waits at the preserved
  // authoring schema version. Wait targets and pure-condition structure contribute to the owning
  // Scene program; Lua predicate source keeps source-analysis semantics.
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/waitCondition\/source$/, SOURCE],
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/waitCondition(?:\/|$)/, OWNER],
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/(?:eventId|signalId)$/, OWNER],
  // #100 adds typed Scene gameplay/runtime-world transactions plus Room/Interaction orchestration
  // at the preserved authoring schema version. Every new field is part of the owning Scene runtime
  // program and therefore contributes to that Scene's dependency and preview invalidation surface.
  [
    /^\/scenes\/\*\/data\/(?:steps|events)\/\*\/(?:operations|bindings|verb|room|exitId)(?:\/|$)/,
    OWNER,
  ],
  // #89 adds Project audio mixing policy and expands Scene audio cues at the preserved authoring
  // schema version. Project mix fields and the genuinely new cue dimensions all contribute to
  // runtime projection; purpose/lifetime/gain replace the retired channel/loop/volume leaves and
  // are path-mapped below so the pre-#89 reviewed sequence remains aligned.
  [/^\/settings\/audio\//, OWNER],
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/duck$/, OWNER],
  // #769: authored filter parameters and kind change the owning Scene program.
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/(?:filterKind|params)(?:\/|$)/, OWNER],
  [
    /^\/scenes\/\*\/data\/(?:steps|events)\/\*\/(?:pausePolicy|pan|spatialBinding|causality|synchronized|skipBehavior|instanceId|replacementGroup|startMs|loopRange|playing)(?:\/|$)/,
    OWNER,
  ],
  // #90 adds occurrence-local Material Parameters and bounded postprocess effects without changing
  // the preserved authoring schema version. Every field in those Scene step variants affects the
  // owning Scene's compiled presentation program and preview invalidation.
  [
    /^\/scenes\/\*\/data\/(?:steps|events)\/\*\/(?:target|parameters)(?:\/|$)|^\/scenes\/\*\/data\/(?:steps|events)\/\*\/(?:parameter|easing|clock|scope|order)$|^\/scenes\/\*\/data\/(?:steps|events)\/\*\/value\/(?:\*|r|g|b|a)$/,
    OWNER,
  ],
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/(?:impulse|emitting|count)(?:\/|$)/, OWNER],
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/command\//, OWNER],
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/wait\//, OWNER],
  // #679 adds the canonical `stage-motion` Scene cue (`ambient` / `once`) at the preserved
  // authoring schema version. Entry, mode, persistence, playback rate, await, and track ref leaves
  // all affect the owning Scene's compiled presentation program and dependency graph.
  [
    /^\/scenes\/\*\/data\/(?:steps|events)\/\*\/(?:entry|mode|persistence|playbackRate|await)$|^\/scenes\/\*\/data\/(?:steps|events)\/\*\/track(?:\/|$)/,
    OWNER,
  ],
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/(?:set|clear|resetAll|patch)(?:\/|$)/, OWNER],
  // The chosen Camera and the owner of the choice in `set-stage-camera`.
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/(?:camera|selectionOwner)(?:\/|$)/, OWNER],
  // #780 adds the canonical `model-playback` Scene step. Each leaf changes the owning Scene program.
  [
    /^\/scenes\/\*\/data\/(?:steps|events)\/\*\/(?:clip|clipAsset|loopMode|rate|paused|replace|seconds|node|transform|additive|layer|weight|mask|morphTarget|morphWeight|gaze|ik|expression|expressionWeight)(?:\/|$)/,
    OWNER,
  ],
  // #886 adds the canonical `play-video` Scene step referencing a Video Asset;
  // #887 adds framing, background, skipPolicy, and allowPlayerControls leaves;
  // #888 adds cinematic audio source, external dub, volume, mute, and background mix policy.
  [
    /^\/scenes\/\*\/data\/(?:steps|events)\/\*\/(?:video|targetRect|background|skipPolicy|allowPlayerControls)(?:\/|$)/,
    OWNER,
  ],
  [
    /^\/scenes\/\*\/data\/(?:steps|events)\/\*\/(?:audioAsset(?:\/|$)|audioSource$|muted$|backgroundAudioMix$)|^\/scenes\/\*\/data\/events\/\*\/volume$/,
    OWNER,
  ],
  [
    /^\/(?:stages|compositions|rooms)\/\*\/data\/(?:.*\/)?nodes\/\*\/model\/(?:clips\/\*\/(?:layer|mode|weight|mask)|morphWeights|nodeVisibility|sceneOrdinal|gazeBinding)(?:\/|$)/,
    OWNER,
  ],
  // #750: Stage mount options affect the owning Scene or Project projection.
  [/^\/sessionStages(?:\/|$)/, OWNER],
  [/^\/(?:profiles|unlocks|profileProperties|inputActions)(?:\/|$)/, OWNER],
  // #759 adds Unlock references and persistable profile-value leaves to the
  // shared Condition and Gameplay Command hosts. All 136 new leaves contribute
  // to the owning record; retain the reviewed effects of existing paths.
  [
    /\/(?:condition|guard|availability|visibility|canEnter|canLeave|waitCondition|effects\/\*|instructions\/\*|operations\/\*|beforeEnter\/\*|afterEnter\/\*|beforeLeave\/\*|afterLeave\/\*|onEnterRejected\/\*|onLeaveRejected\/\*|onRejected\/\*)\/(?:unlockId|unlocked|value\/\*)$/,
    OWNER,
  ],
  [/^\/scripts\/\*\/data\/additionalDependencies(?:\/|$)/, OWNER],
  [
    /^\/(?:scenes|dialogues|interactions|verbs)\/\*\/data\/(?:.*\/)?(?:steps|events|segments|operations|effects|instructions|then|else)\/\*\/additionalDependencies(?:\/|$)/,
    OWNER,
  ],
  [/^\/undefinedInteractionProgram\/.*\/\*\/additionalDependencies(?:\/|$)/, OWNER],
  [
    /^\/rooms\/\*\/data\/(?:lifecycle\/[^/]+|exits\/\*\/onRejected)\/\*(?:(?:\/then|\/else)\/\*)*\/additionalDependencies(?:\/|$)/,
    OWNER,
  ],
  [
    /^\/scenes\/\*\/data\/(?:steps|events)\/\*\/(?:stage|bounds|visible|admitsInput|duringModalActivity|showHud|feeds)(?:\/|$)/,
    OWNER,
  ],
  // #754: activity branches and payload bindings belong to the owning Scene program.
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/(?:outcomes|onCancel|onFault)(?:\/|$)/, OWNER],
  // #91 replaces the provisional Character pose/expression sprite pair with named Presentation
  // Profiles, ordered Layers, profile-local Poses, semantic Expression overrides, and optional
  // Appearance at the preserved authoring schema version. These fields all contribute to the
  // Character's compiled presentation definition and focused-preview dependency surface.
  [/^\/characters\/\*\/data\/defaults\/(?:profileId|appearanceId)$/, OWNER],
  [/^\/characters\/\*\/data\/profiles\//, OWNER],
  [/^\/characters\/\*\/data\/expressions\/\*\/profiles\//, OWNER],
  [/^\/characters\/\*\/data\/appearances\//, OWNER],
  // #92 adds transient Gesture definitions and restricted cue events at the preserved authoring
  // schema version. Gesture profile mappings, clip references, and presentation/audio cue fields
  // contribute to the Character's compiled presentation and asset dependency surface.
  [/^\/characters\/\*\/data\/gestures\//, OWNER],
  // #808: Model clip idles are occurrence-local Character presentation inputs.
  [/^\/characters\/\*\/data\/idles\/\*\/profiles\//, OWNER],
  // #1056: Character dialogue speech blip override or disablement belongs to the Character.
  [/^\/characters\/\*\/data\/dialogue\/speechBlip(?:\/|$)/, OWNER],
  [/^\/rooms\/\*\/data\/cast\/\*\/(?:profileId|appearanceId)$/, OWNER],
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/(?:profileId|appearanceId)$/, OWNER],
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/children\/\*\/(?:profileId|appearanceId)$/, OWNER],
  // #83 atomically replaces positional Verb arity/operand contracts with named slots, stable
  // binding order, completed-command text, and reusable Subject Selectors at the preserved authoring
  // schema version. These leaves all contribute to the owning Verb or Interaction projection.
  [/^\/verbs\/\*\/data\/completedCommandText(?:\/|$)/, OWNER],
  [/^\/verbs\/\*\/data\/slots\/\*\/(?:label|prompt|selectors)(?:\/|$)/, OWNER],
  [/^\/interactions\/\*\/data\/rules\/\*\/slots\/\*\/slotId$/, OWNER],
  [
    /^\/interactions\/\*\/data\/rules\/\*\/slots\/\*\/selectors\/\*\/(?:family|trait|interactableDefinition|interactableFeature|pattern)(?:\/|$)/,
    OWNER,
  ],
  [/^\/tests\/\*\/data\/steps\/\*\/runInteraction\/bindings\/\*\/slotId$/, OWNER],
  [/^\/tests\/\*\/data\/steps\/\*\/subjectAction\//, OWNER],
  // #84 adds explicit Verb Offers and opt-in rule-derived Offers at the preserved authoring schema
  // version. Discovery selectors, optional pure conditions, starting slots, rank, and primary intent
  // all contribute to the owning Verb/Interaction runtime projection.
  [/^\/verbs\/\*\/data\/offers\//, OWNER],
  [/^\/interactions\/\*\/data\/rules\/\*\/offer(?:\/|$)/, OWNER],
  // #85 replaces semantic Interaction contexts with pure Guards and explicit priority, and adds an
  // optional Project undefined-interaction behavior at the preserved authoring schema version.
  // Guard/program Lua source remains source-analyzed; all other leaves contribute to runtime shape.
  [/^\/interactions\/\*\/data\/rules\/\*\/guard\/source$/, SOURCE],
  [/^\/interactions\/\*\/data\/rules\/\*\/(?:guard|priority)(?:\/|$)/, OWNER],
  [/^\/undefinedInteractionProgram\/instructions\/\*\/effect\/source$/, SOURCE],
  [/^\/undefinedInteractionProgram(?:\/|$)/, OWNER],
  // #125 adds Present Inventory to the shared Interaction-program Gameplay Command vocabulary.
  // Inventory/Layout operands and compact-layout dismissal policy remain owner-local runtime shape.
  [
    /^(?:\/undefinedInteractionProgram\/instructions\/\*|\/verbs\/\*\/data\/defaultProgram\/instructions\/\*|\/interactions\/\*\/data\/rules\/\*\/program\/instructions\/\*)\/(?:inventory|layout)(?:\/|$)/,
    OWNER,
  ],
  [
    /^\/scenes\/\*\/data\/(?:steps|events)\/\*\/operations\/\*\/(?:inventory|layout)(?:\/|$)/,
    OWNER,
  ],
  [
    /^\/dialogues\/\*\/data\/(?:blocks\/\*\/segments\/\*|edges\/\*)\/effects\/\*\/(?:inventory|layout)(?:\/|$)/,
    OWNER,
  ],
  // #82 atomically replaces provisional Map point/shape and authored endpoint fields at the preserved
  // authoring schema version. New geometry, visibility, presentation, ordering, and exit-pair leaves
  // all contribute to the owning Map runtime projection.
  [
    /^\/maps\/\*\/data\/locations\/\*\/(?:regions|icon|style|labelAnchor|connectionAnchor|visibility|pickOrder|logicalOrder)(?:\/|$)/,
    OWNER,
  ],
  [
    /^\/maps\/\*\/data\/connections\/\*\/(?:exits|label|icon|style|visibility|logicalOrder|path|hitRegions)(?:\/|$)/,
    OWNER,
  ],
  // #93 adds Dialogue-owned Stage/Media Slot declarations. #94 atomically replaces the retained
  // per-Line presentation blob with typed inline cues at the preserved authoring schema version.
  // Every field changes the owning Dialogue's compiled/runtime projection; none creates an
  // independent dependency-graph identity.
  [/^\/dialogues\/\*\/data\/(?:stageSlots|mediaSlots)(?:\/|$)/, OWNER],
  [
    /^\/dialogues\/\*\/data\/(?:layout|presentationMode|windowPolicy|meta|includeChoicesInWindow|maxWindowEntries)(?:\/|$)/,
    OWNER,
  ],
  [/^\/dialogues\/\*\/data\/blocks\/\*\/(?:presentationMode|windowPolicy|meta)(?:\/|$)/, OWNER],
  [
    /^\/dialogues\/\*\/data\/blocks\/\*\/segments\/\*\/(?:presentationMode|windowPolicy|meta|clearWindow|seenTracking|seenKey|blockRollback)(?:\/|$)/,
    OWNER,
  ],
  [/^\/dialogues\/\*\/data\/edges\/\*\/(?:seenTracking|seenKey)(?:\/|$)/, OWNER],
  // The Line Interrupt payload operand is shared by every Condition and Gameplay Command host.
  [/\/fieldId$/, OWNER],
  [/\/value\/(?:kind|interactable\/\$ref\/(?:registry|id))$/, OWNER],
  [/^\/dialogues\/\*\/data\/(?:.*\/)?interrupts\/.*\/source$/, SOURCE],
  // Line Interrupts, Statement Navigation and Interrupt Continuations change the owning Dialogue's
  // program. Layout and gameplay references inside them keep their reference metadata.
  [
    /^\/dialogues\/\*\/data\/(?:blocks\/\*\/(?:segments\/\*\/)?)?(?:interrupts|manualAdvance|statementNavigation|interruptContinuations|position)(?:\/|$)/,
    OWNER,
  ],
  [/^\/dialogues\/\*\/data\/edges\/\*\/interruptContinuations$/, OWNER],
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/(?:options\/\*\/)?(?:seenTracking|seenKey)$/, OWNER],
  [/^\/scenes\/\*\/data\/(?:steps|events)\/\*\/blockRollback$/, OWNER],
  [/^\/dialogues\/\*\/data\/blocks\/\*\/segments\/\*\/cues(?:\/|$)/, OWNER],
  // #98 adds Dialogue child-Scene bindings/UI policy and Handoff payload at the preserved authoring
  // schema version. These leaves alter the owning Dialogue runtime program but do not introduce a
  // separately addressable dependency-graph node.
  [
    /^\/dialogues\/\*\/data\/blocks\/\*\/segments\/\*\/(?:scene|inputs|uiPolicy|payload)(?:\/|$)/,
    OWNER,
  ],
  // #102 cuts editor-authored Tests over to semantic runtime identities. These editor-only fields
  // select an already-compiled runtime input and do not alter the Authoring dependency graph.
  [
    /^\/tests\/\*\/data\/steps\/\*\/(?:dialogueChoice\/edgeId|sceneChoice\/optionId|navigate\/exitId|saveSlot\/slotId)$/,
    NONE,
  ],
  // #243 adds typed semantic expectations to Tests. Expectations observe the already-compiled live
  // runtime and therefore do not contribute new Authoring dependency-graph edges or projections.
  [/^\/tests\/\*\/data\/(?:steps\/\*\/expectations|finalExpectations)(?:\/|$)/, NONE],
  // #751 adds a test-only pre-action assertion; it has no runtime compilation effect.
  [/^\/tests\/\*\/data\/steps\/\*\/verifyClickable$/, NONE],
  // #754 mocks assert evaluated inputs and outcomes but do not contribute runtime dependencies.
  [/^\/tests\/\*\/data\/steps\/\*\/stageActivityOutcome(?:\/|$)/, NONE],
  // Semantic Dialogue inputs address the running Dialogue and add no Project dependency.
  [/^\/tests\/\*\/data\/steps\/\*\/(?:lineInterrupt|statementNavigation)(?:\/|$)/, NONE],
  // Phase 5A Test inputs exercise the admitted runtime and isolated Profile;
  // they do not change the Project dependency graph.
  [
    /^\/tests\/\*\/data\/steps\/\*\/(?:rollback|rollforward|setProfileState|setVoiceLocale|setTextLocale)(?:\/|$)/,
    NONE,
  ],
  // Semantic custom-Mount UI-test addressing is tooling-only and contributes no Project graph edge.
  [/^\/tests\/\*\/data\/steps\/\*\/uiClick\/mountInstanceId$/, NONE],
  [/^\/shaders\/\*\/data\/samplers\/\*\/binding$/, OWNER],
  // #294 replaces authored Shader records and positional Material shader/value fields with
  // preset-rooted sparse Material overrides plus physical project shader/script paths. These are
  // genuinely new canonical leaves, so classify them explicitly instead of shifting the preserved
  // pre-cutover review sequence.
  [/^\/materials\/\*\/data\/base(?:\/|$)/, OWNER],
  // #797: Engine3D pipeline overrides and scene shaderOutput change the owning Material's runtime projection.
  [/^\/materials\/\*\/data\/(?:alphaMode|alphaCutoff|doubleSided|shaderOutput)$/, OWNER],
  [/^\/materials\/\*\/data\/parameters(?:\/|$)/, OWNER],
  [/^\/materials\/\*\/data\/shader\/(?:vertex|fragment|varying)(?:\/|$)/, OWNER],
  [/^\/materials\/\*\/data\/textures\/\*\/(?:address|binding|editor)(?:\/|$)/, OWNER],
  [/^\/scripts\/\*\/data\/source\/path$/, SOURCE],
  [/^\/layouts\/\*\/data\/dependencies\/scripts\/\*$/, SOURCE],
  // #136 introduces ordered owner-local Property declarations on migrated Room/Character owners.
  // Every declaration field contributes directly to that exact owner's compiled/runtime state.
  [/^\/(?:rooms|characters)\/\*\/localProperties(?:\/|$)/, OWNER],
  // #138 adds reusable Interactable-definition Property contracts and exact Instance-local
  // Properties at the preserved authoring version. Both change the owning semantic object's
  // compiled/runtime Property projection rather than creating an independent graph identity.
  [/^\/interactables\/\*\/defaultProperties(?:\/|$)/, OWNER],
  [/^\/interactableInstances\/\*\/localProperties(?:\/|$)/, OWNER],
  // #120 gives each Room one optional catchall placement for semantically present Interactable
  // Instances that have no exact authored occurrence. It changes only the owning Room projection.
  // #366 removes stacking from RoomPlacement geometry. A placement-attached Layout instead owns its
  // WorldOverlay order inside presentation metadata, which changes only the owning Room projection.
  [/^\/rooms\/\*\/data\/placements\/\*\/presentation\/layoutOrder$/, OWNER],
  // Nullable is a new Variable runtime semantic in #136. The renamed authored `value` leaf is
  // preserved against the previous `defaultValue` review slot below. #205 adds the nested
  // `$message` leaf for the typed Message value alternative; it changes the owning global
  // Property's compiled default and localization dependency.
  [/^\/variables\/\*\/data\/nullable$/, OWNER],
  [/^\/variables\/\*\/data\/value\/\$message$/, OWNER],
  // #212 adds ordered Project and locale-specific font fallback references at the preserved
  // authoring schema version. They change the compiled text/localization projection and resource
  // dependency surface, so classify the new leaves explicitly instead of shifting legacy review slots.
  [/^\/layouts\/\*\/data\/dependencies\/data(?:\/|$)/, OWNER],
  [/^\/typography(?:\/|$)/, OWNER],
  [/^\/localization\/locales\/\*\/fontStack(?:\/|$)/, OWNER],
  // #265 adds Project-global cursor defaults and named cursor definitions. Every cursor field
  // changes the compiled Project cursor registry or one of its eager Asset dependencies.
  [/^\/settings\/cursors(?:\/|$)/, OWNER],
  // #267 adds cursor presentation to Room Hotspots, Interactable presentation fallback, and custom
  // Interactable Hotspot overrides. These fields change only the owning compiled presentation.
  [/^\/interactables\/\*\/data\/presentation\/cursor(?:\/|$)/, OWNER],
  // #342 replaces the Definition-level Material reference with the shared sparse Material
  // Application contract. Selection, parameter sources, and author-owned texture sources all
  // contribute only to the owning Interactable's compiled presentation.
  [
    /^\/interactables\/\*\/data\/presentation\/materialApplication\/(?:parameters|textures)(?:\/|$)/,
    OWNER,
  ],
  // #346 applies the same Material Application contract to the remaining Engine2D hosts. Sparse
  // parameter and texture specialization changes only the owning compiled presentation.
  [
    /^\/rooms\/\*\/data\/(?:props\/\*|environments\/\*)\/materialApplication\/(?:parameters|textures)(?:\/|$)/,
    OWNER,
  ],
  [
    /^\/characters\/\*\/data\/(?:profiles\/\*\/(?:poses\/\*\/layers\/\*|animationClips\/\*\/frames\/\*\/layers\/\*)|(?:expressions|appearances)\/\*\/profiles\/\*\/layers\/\*)\/materialApplication\/(?:parameters|textures)(?:\/|$)/,
    OWNER,
  ],
  [
    /^\/scenes\/\*\/data\/(?:stage\/background|events\/\*(?:\/children\/\*)?|defaultBackground|steps\/\*(?:\/children\/\*)?)\/materialApplication\/(?:parameters|textures)(?:\/|$)/,
    OWNER,
  ],
  // #347 migrates the remaining author-owned Material hosts to the same Material Application
  // contract. These new nested selection/parameter/texture leaves all affect only their owning
  // Layout, Hotspot, or postprocess occurrence and must not shift the pre-existing reviewed slots.
  [/^\/layouts\/\*\/data\/dependencies\/materials\/\*\/(?:parameters|textures)(?:\/|$)/, OWNER],
  [
    /^\/interactables\/\*\/data\/presentation\/inputRegions\/\*\/highlight\/materialApplication(?:\/|$)/,
    OWNER,
  ],
  [/^\/scenes\/\*\/data\/(?:events|steps)\/\*\/materialApplication(?:\/|$)/, OWNER],
  // Transition-group background children postdate the reviewed direct Scene Material leaf set, so
  // their replacement Material selection is an explicit owner contribution rather than a legacy slot.
  [
    /^\/scenes\/\*\/data\/(?:events|steps)\/\*\/children\/\*\/(?:material|materialApplication\/material)\/\$ref\/(?:collection|id)$/,
    OWNER,
  ],
  [/^\/interactables\/\*\/data\/presentation\/inputRegions\/\*\/cursor(?:\/|$)/, OWNER],
  // #394 introduces first-class raster Animation resources and the initial closed Image/Animation
  // Visual selection on Room Environments. Animation metadata and frame timing change the owning
  // Animation projection; Visual selection changes the owning Environment projection. Typed `$ref`
  // leaves still contribute their normal dependency edges through the dependency-graph walker.
  [/^\/animations\/\*\/import(?:\/|$)/, NONE],
  [/^\/animations\/\*\/data(?:\/|$)/, OWNER],
  [/^\/animations\/\*\/id$/, SYMBOL],
  [/^\/animations\/\*\/(?:label|description)$/, OWNER],
  [/^\/rooms\/\*\/data\/environments\/\*\/visual(?:\/|$)/, OWNER],
  [/^\/interactables\/\*\/data\/presentation\/visual(?:\/|$)/, OWNER],
  // #529 Story IDs are authoring traceability only; never infer engine graph
  // dependencies, compilation work or runtime effects from these links.
  [/\/narrativeRefs\/\*$/, NONE],
  // Attachment relationships are authoring-only Project file metadata, not gameplay dependencies.
  // #729: region geometry, priorities and named attachments change their owning Stage/Composition.
  [
    /^\/(?:stages|compositions)\/\*\/data\/nodes\/\*\/inputRegion\/(?:polygon|hitTolerance|inputOrder|maskMode|maskIndex|highlight|cursor)(?:\/|$)/,
    OWNER,
  ],
  [/^\/(?:stages|compositions)\/\*\/data\/nodes\/\*\/inputRegions(?:\/|$)/, OWNER],
  // #907: texture interpretation changes only its owning Material.
  [/^\/materials\/\*\/data\/textures\/\*\/(?:colorSpace|alphaInterpretation)$/, OWNER],
  // #908-#911, #913, #915, #917, #918, #919: Compositing, deformation and group bounds change only the drawing of their owning Stage,
  // Composition or Room.
  [
    /^\/(?:(?:stages|compositions)\/\*\/data|rooms\/\*\/data\/stages\/\*\/inline)\/nodes\/\*\/(?:compositing|deformation|flattenBounds)\/.+$/,
    OWNER,
  ],
  // #1125, #1126: a Model Socket places Nodes of its owning Stage, Composition or Room.
  [
    /^\/(?:(?:stages|compositions)\/\*\/data|rooms\/\*\/data\/stages\/\*\/inline)\/nodes\/\*\/modelSocket\/(?:binding|bone|cast)$/,
    OWNER,
  ],
  // #996: an Audio Source changes only its owning Stage, Composition or Room.
  [
    /^\/(?:(?:stages|compositions)\/\*\/data|rooms\/\*\/data\/stages\/\*\/inline)\/nodes\/\*\/audioSource\/.+$/,
    OWNER,
  ],
  // #1093: Colliders change only queries of their owning Stage, Composition or Room.
  [
    /^\/(?:(?:stages|compositions)\/\*\/data|rooms\/\*\/data\/stages\/\*\/inline)\/nodes\/\*\/colliders\/.+$/,
    OWNER,
  ],
  // #1003: so does the soundtrack of a direct Stage video.
  [
    /^\/(?:(?:stages|compositions)\/\*\/data|rooms\/\*\/data\/stages\/\*\/inline)\/nodes\/\*\/visual\/audio(?:\/|$)/,
    OWNER,
  ],
  [/^\/settings\/distributionNotices(?:\/|$)/, NONE],
  [
    /^\/assets\/\*\/data\/attachments\/\*\/(?:path|purpose|displayName|sourceBaselineHash|assetBaselineHash)$/,
    NONE,
  ],
]);

// A field is classified repeatedly while preserving reviewed legacy slots. Each
// path has the same explicit effect throughout one schema generation, including
// paths with no explicit match. Avoid repeatedly testing every expression.
const explicitFieldEffectsByPath = new Map<JsonPointer, AuthoringFieldGraphEffect | undefined>();
function explicitFieldEffect(path: JsonPointer): AuthoringFieldGraphEffect | undefined {
  if (explicitFieldEffectsByPath.has(path)) return explicitFieldEffectsByPath.get(path);
  const effect = EXPLICIT_FIELD_EFFECTS.find(([pattern]) => pattern.test(path))?.[1];
  explicitFieldEffectsByPath.set(path, effect);
  return effect;
}

function reviewedFieldEffect(
  code: string | undefined,
  path: JsonPointer,
): AuthoringFieldGraphEffect {
  switch (code as ReviewedFieldEffectCode | undefined) {
    case 'n':
      return NONE;
    case 'o':
      return OWNER;
    case 's':
      return SOURCE;
    case 'y':
      return SYMBOL;
    case 't':
      return Object.freeze({ kind: 'structural' });
    case 'a':
      return valueDependent('asset-source-impact');
    case 'l':
      return valueDependent('localization-catalog-entry');
    case 'p':
      return valueDependent('property-assignment');
    case 'v':
      return valueDependent('structural-variant');
    default:
      throw new Error(`Authoring graph field '${path}' has no reviewed effect declaration.`);
  }
}

function fnv1a(value: string): string {
  let hash = 0x811c9dc5;
  for (let index = 0; index < value.length; index += 1) {
    hash ^= value.charCodeAt(index);
    hash = Math.imul(hash, 0x01000193);
  }
  return (hash >>> 0).toString(16).padStart(8, '0');
}

const schemaLeafPaths = new Set<JsonPointer>();
collectSchemaLeafPaths(authoringProjectSchema, schemaLeafPaths);
const sortedSchemaLeafPaths = [...schemaLeafPaths].sort();

// Export configuration moved from /settings/{export,platformExport} to /export. It has no
// dependency-graph effect, but the reviewed code sequence predates that top-level reclassification.
// Relocate the old export-config code block to the new schema position and normalize it to `none` so
// unrelated field classifications retain their reviewed alignment.
// Explicitly classified leaves consume no positional code, so they must not size this block.
const exportLeafCount = sortedSchemaLeafPaths.filter(
  (path) => path.startsWith('/export/') && !explicitFieldEffect(path),
).length;
const retiredExportLeafCount = 3; // capabilityOverrides, signingProfileId, and formatVersion
// Asset-memory policy reuse replaces the old six-leaf embedded Custom selection with a three-leaf
// built-in/named-policy selector and adds a named policy definition. The canonical definition admits
// three graph-inert absolute Warm ceilings and no percentage Warm leaf, for a net +7 current export
// leaves. #218 adds three graph-inert localization-policy leaves to Runtime Package and three to
// platform profiles, bringing the current export-contract delta to +13. The optional playerVariant
// selector adds one further graph-inert export leaf (+14 total). Export remains graph-inert,
// so preserve the reviewed pre-change export block size and synthesize `none` for the additional
// current leaves below.
const assetMemoryPolicyContractLeafDelta = 14;
const legacyExportLeafCount =
  exportLeafCount - assetMemoryPolicyContractLeafDelta + retiredExportLeafCount;
const exportFirstLeafIndex = sortedSchemaLeafPaths.findIndex((path) => path.startsWith('/export/'));
const settingsPresentationLeafIndex = sortedSchemaLeafPaths.findIndex((path) =>
  path.startsWith('/settings/presentation/'),
);
const reviewedCountBefore = (leafIndex: number) =>
  sortedSchemaLeafPaths
    .slice(0, leafIndex)
    .filter(
      (path) =>
        !explicitFieldEffect(path) && roomLifecycleGameplayCommandEffect(path) === undefined,
    ).length;
const exportInsertReviewedIndex = reviewedCountBefore(exportFirstLeafIndex);
const legacyExportReviewedIndex =
  reviewedCountBefore(settingsPresentationLeafIndex) - legacyExportLeafCount;
const reviewedWithoutLegacyExport =
  REVIEWED_FIELD_EFFECT_CODES.slice(0, legacyExportReviewedIndex) +
  REVIEWED_FIELD_EFFECT_CODES.slice(legacyExportReviewedIndex + legacyExportLeafCount);
const PRE_TRAIT_REVIEWED_FIELD_EFFECT_CODES =
  reviewedWithoutLegacyExport.slice(0, exportInsertReviewedIndex) +
  'n'.repeat(exportLeafCount) +
  reviewedWithoutLegacyExport.slice(exportInsertReviewedIndex);

// #68 replaces the universal same-type `extends` leaf on Property-bearing records with a Trait
// attachment array and adds top-level Trait declarations. #69 then adds explicit Archetype records
// plus one Archetype attachment/override map on declared Gameplay Instances. Preserve every
// previously reviewed field effect by path, then classify only the new Trait and Archetype leaves
// explicitly as owner contributions. Both are atomic contract replacements at the already-selected
// authoring version.
const legacyTraitBearingRoots = new Set([
  'characters',
  'dialogues',
  'interactables',
  'interactions',
  'maps',
  'rooms',
  'scenes',
  'verbs',
]);
const retiredPropertyBearingRoots = [
  'dialogues',
  'interactions',
  'maps',
  'scenes',
  'verbs',
] as const;
function isArchetypeContractLeaf(path: JsonPointer): boolean {
  if (path.startsWith('/archetypes/')) return true;
  const segments = parseJsonPointer(path);
  return (
    segments.length >= 3 &&
    ['characters', 'rooms', 'interactables'].includes(segments[0] ?? '') &&
    segments[1] === '*' &&
    (segments[2] === 'archetype' || segments[2] === 'archetypeOverrides')
  );
}

function isSceneChoiceGameplayCommandLeaf(path: JsonPointer): boolean {
  return path.startsWith('/scenes/*/data/events/*/options/*/effects/*');
}

function roomLifecycleGameplayCommandEffect(
  path: JsonPointer,
): ReviewedFieldEffectCode | undefined {
  if (
    !/^\/rooms\/\*\/data\/(?:lifecycle\/(?:beforeEnter|afterEnter|beforeLeave|afterLeave|onEnterRejected|onLeaveRejected)\/\*|exits\/\*\/onRejected\/\*)/.test(
      path,
    )
  )
    return undefined;
  return /(?:^|\/)source$/.test(path) ? 's' : 'o';
}

function preservedReviewedPath(path: JsonPointer): JsonPointer {
  if (/^\/materials\/\*\/data\/textures\/\*\/filter$/.test(path))
    return path.replace(/\/filter$/, '/filtering') as JsonPointer;
  if (
    /^\/layouts\/\*\/data\/dependencies\/materials\/\*\/material\/\$ref\/(?:collection|id)$/.test(
      path,
    )
  )
    return path.replace('/material/$ref/', '/$ref/') as JsonPointer;
  if (
    /^\/(?:interactables\/\*\/data\/presentation|rooms\/\*\/data\/(?:background|props\/\*|environments\/\*)|characters\/\*\/data\/(?:profiles\/\*\/(?:poses\/\*\/layers\/\*|animationClips\/\*\/frames\/\*\/layers\/\*)|(?:expressions|appearances)\/\*\/profiles\/\*\/layers\/\*)|scenes\/\*\/data\/(?:stage\/background|events\/\*(?:\/children\/\*)?|defaultBackground|steps\/\*(?:\/children\/\*)?))\/materialApplication\/material\/\$ref\/(?:collection|id)$/.test(
      path,
    )
  )
    return path.replace('/materialApplication/material/', '/material/') as JsonPointer;
  // #122 preserves the reviewed Interaction instruction contribution for the legacy-compatible
  // Global Property/Lua leaves after removing the `apply-effect` wrapper.
  if (
    /^(?:\/undefinedInteractionProgram\/instructions\/\*|\/verbs\/\*\/data\/defaultProgram\/instructions\/\*|\/interactions\/\*\/data\/rules\/\*\/program\/instructions\/\*)\/(?:variable\/\$ref\/(?:collection|id)|value|source)$/.test(
      path,
    )
  )
    return path.replace('/instructions/*/', '/instructions/*/effect/') as JsonPointer;
  const interactionProgramHost =
    /^(?:\/verbs\/\*\/data\/defaultProgram|\/interactions\/\*\/data\/rules\/\*\/program)\/instructions\/\*/;
  if (interactionProgramHost.test(path) && path.endsWith('/subject/interactable/$ref/registry'))
    return path.replace(
      '/subject/interactable/$ref/registry',
      '/interactable/$ref/collection',
    ) as JsonPointer;
  if (interactionProgramHost.test(path) && path.endsWith('/subject/interactable/$ref/id'))
    return path.replace('/subject/interactable/$ref/id', '/interactable/$ref/id') as JsonPointer;
  if (interactionProgramHost.test(path) && path.endsWith('/location/kind'))
    return path.replace('/location/kind', '/target/kind') as JsonPointer;
  if (interactionProgramHost.test(path) && path.endsWith('/location/room/room/$ref/collection'))
    return path.replace(
      '/location/room/room/$ref/collection',
      '/target/room/$ref/collection',
    ) as JsonPointer;
  if (interactionProgramHost.test(path) && path.endsWith('/location/room/room/$ref/id'))
    return path.replace('/location/room/room/$ref/id', '/target/room/$ref/id') as JsonPointer;
  const segments = parseJsonPointer(path);
  if (path === ('/variables/*/data/value' as JsonPointer))
    return '/variables/*/data/defaultValue' as JsonPointer;
  if (
    segments.length >= 5 &&
    segments[0] === 'scenes' &&
    segments[1] === '*' &&
    segments[2] === 'data' &&
    segments[3] === 'events' &&
    segments[4] === '*'
  ) {
    const legacy = [...segments];
    legacy[3] = 'steps';
    if (legacy.length === 6) {
      // #888 reintroduces `volume` on `play-video`; keep it distinct from `gain`'s retired slot.
      if (segments[5] === 'volume') return path;
      if (legacy[5] === 'purpose') legacy[5] = 'channel';
      if (legacy[5] === 'lifetime') legacy[5] = 'loop';
      if (legacy[5] === 'gain') legacy[5] = 'volume';
    }
    return `/${legacy.join('/')}` as JsonPointer;
  }
  if (
    segments.length >= 6 &&
    segments[0] === 'scenes' &&
    segments[1] === '*' &&
    segments[2] === 'data' &&
    segments[3] === 'stage' &&
    segments[4] === 'background'
  )
    return `/scenes/*/data/defaultBackground/${segments.slice(5).join('/')}` as JsonPointer;
  if (
    segments.length >= 5 &&
    segments[0] === 'scenes' &&
    segments[1] === '*' &&
    segments[2] === 'data' &&
    segments[3] === 'stage' &&
    segments[4] === 'layout'
  )
    return `/scenes/*/data/defaultLayout/${segments.slice(5).join('/')}` as JsonPointer;
  if (
    segments.length === 6 &&
    segments[0] === 'scenes' &&
    segments[1] === '*' &&
    segments[2] === 'data' &&
    segments[3] === 'steps' &&
    segments[4] === '*'
  ) {
    if (segments[5] === 'purpose') return '/scenes/*/data/steps/*/channel';
    if (segments[5] === 'lifetime') return '/scenes/*/data/steps/*/loop';
    if (segments[5] === 'gain') return '/scenes/*/data/steps/*/volume';
  }
  if (
    segments.length === 6 &&
    segments[0] === 'verbs' &&
    segments[1] === '*' &&
    segments[2] === 'data' &&
    segments[3] === 'slots' &&
    segments[4] === '*' &&
    segments[5] === 'id'
  )
    return '/verbs/*/data/arity';
  if (
    segments.length === 5 &&
    segments[0] === 'verbs' &&
    segments[1] === '*' &&
    segments[2] === 'data' &&
    segments[3] === 'bindingOrder' &&
    segments[4] === '*'
  )
    return '/verbs/*/data/operandRoles/*';
  if (
    segments.length === 10 &&
    segments[0] === 'interactions' &&
    segments[1] === '*' &&
    segments[2] === 'data' &&
    segments[3] === 'rules' &&
    segments[4] === '*' &&
    segments[5] === 'slots' &&
    segments[6] === '*' &&
    segments[7] === 'selectors' &&
    segments[8] === '*' &&
    segments[9] === 'kind'
  )
    return '/interactions/*/data/rules/*/operands/*/kind';
  if (
    segments.length >= 11 &&
    segments[0] === 'interactions' &&
    segments[1] === '*' &&
    segments[2] === 'data' &&
    segments[3] === 'rules' &&
    segments[4] === '*' &&
    segments[5] === 'slots' &&
    segments[6] === '*' &&
    segments[7] === 'selectors' &&
    segments[8] === '*' &&
    segments[9] === 'subject'
  )
    return `/interactions/*/data/rules/*/operands/*/subject/${segments
      .slice(10)
      .join('/')}` as JsonPointer;
  if (
    segments.length >= 10 &&
    segments[0] === 'tests' &&
    segments[1] === '*' &&
    segments[2] === 'data' &&
    segments[3] === 'steps' &&
    segments[4] === '*' &&
    segments[5] === 'runInteraction' &&
    segments[6] === 'bindings' &&
    segments[7] === '*' &&
    segments[8] === 'subject'
  )
    return `/tests/*/data/steps/*/runInteraction/operands/*/${segments
      .slice(9)
      .join('/')}` as JsonPointer;
  if (
    segments.length === 4 &&
    legacyTraitBearingRoots.has(segments[0] ?? '') &&
    segments[1] === '*' &&
    segments[2] === 'traits' &&
    segments[3] === '*'
  )
    return `/${segments[0]}/*/extends` as JsonPointer;
  return path;
}

const legacySchemaLeafPaths = [
  ...sortedSchemaLeafPaths
    .filter(
      (path) =>
        !path.startsWith('/traits/') &&
        !isArchetypeContractLeaf(path) &&
        !isSceneChoiceGameplayCommandLeaf(path) &&
        roomLifecycleGameplayCommandEffect(path) === undefined,
    )
    .map(preservedReviewedPath),
  // Preserve the two replaced sprite leaves only for historical review-code alignment.
  // #735 retires the independent Room background. These six paths retain
  // historical review-code alignment only; Stage fields own the active effects.
  '/rooms/*/data/background/asset/$ref/collection' as JsonPointer,
  '/rooms/*/data/background/asset/$ref/id' as JsonPointer,
  '/rooms/*/data/background/color' as JsonPointer,
  '/rooms/*/data/background/fit' as JsonPointer,
  '/rooms/*/data/background/material/$ref/collection' as JsonPointer,
  '/rooms/*/data/background/material/$ref/id' as JsonPointer,
  // #735 preserves the exact retired Room Overlay schema leaves for reviewed-effect alignment.
  ...(
    [
      '/rooms/*/data/overlays/*/condition/additionalDependencies/targets/*/collection',
      '/rooms/*/data/overlays/*/condition/additionalDependencies/targets/*/exitId',
      '/rooms/*/data/overlays/*/condition/additionalDependencies/targets/*/id',
      '/rooms/*/data/overlays/*/condition/additionalDependencies/targets/*/kind',
      '/rooms/*/data/overlays/*/condition/additionalDependencies/targets/*/owner/id',
      '/rooms/*/data/overlays/*/condition/additionalDependencies/targets/*/owner/kind',
      '/rooms/*/data/overlays/*/condition/additionalDependencies/targets/*/placementId',
      '/rooms/*/data/overlays/*/condition/additionalDependencies/targets/*/propertyId',
      '/rooms/*/data/overlays/*/condition/additionalDependencies/targets/*/roomId',
      '/rooms/*/data/overlays/*/condition/condition',
      '/rooms/*/data/overlays/*/condition/conditions/*',
      '/rooms/*/data/overlays/*/condition/inventory/bindingId',
      '/rooms/*/data/overlays/*/condition/inventory/inventory/inventoryId',
      '/rooms/*/data/overlays/*/condition/inventory/inventory/owner/character/$ref/collection',
      '/rooms/*/data/overlays/*/condition/inventory/inventory/owner/character/$ref/id',
      '/rooms/*/data/overlays/*/condition/inventory/inventory/owner/featureId',
      '/rooms/*/data/overlays/*/condition/inventory/inventory/owner/interactable/$ref/id',
      '/rooms/*/data/overlays/*/condition/inventory/inventory/owner/interactable/$ref/registry',
      '/rooms/*/data/overlays/*/condition/inventory/inventory/owner/kind',
      '/rooms/*/data/overlays/*/condition/inventory/inventory/owner/room/$ref/collection',
      '/rooms/*/data/overlays/*/condition/inventory/inventory/owner/room/$ref/id',
      '/rooms/*/data/overlays/*/condition/inventory/inventoryId',
      '/rooms/*/data/overlays/*/condition/inventory/kind',
      '/rooms/*/data/overlays/*/condition/inventory/owner/bindingId',
      '/rooms/*/data/overlays/*/condition/inventory/owner/character/$ref/collection',
      '/rooms/*/data/overlays/*/condition/inventory/owner/character/$ref/id',
      '/rooms/*/data/overlays/*/condition/inventory/owner/featureId',
      '/rooms/*/data/overlays/*/condition/inventory/owner/interactable/$ref/id',
      '/rooms/*/data/overlays/*/condition/inventory/owner/interactable/$ref/registry',
      '/rooms/*/data/overlays/*/condition/inventory/owner/kind',
      '/rooms/*/data/overlays/*/condition/inventory/owner/room/$ref/collection',
      '/rooms/*/data/overlays/*/condition/inventory/owner/room/$ref/id',
      '/rooms/*/data/overlays/*/condition/inventory/owner/slotId',
      '/rooms/*/data/overlays/*/condition/kind',
      '/rooms/*/data/overlays/*/condition/location/inventory/bindingId',
      '/rooms/*/data/overlays/*/condition/location/inventory/inventory/inventoryId',
      '/rooms/*/data/overlays/*/condition/location/inventory/inventory/owner/character/$ref/collection',
      '/rooms/*/data/overlays/*/condition/location/inventory/inventory/owner/character/$ref/id',
      '/rooms/*/data/overlays/*/condition/location/inventory/inventory/owner/featureId',
      '/rooms/*/data/overlays/*/condition/location/inventory/inventory/owner/interactable/$ref/id',
      '/rooms/*/data/overlays/*/condition/location/inventory/inventory/owner/interactable/$ref/registry',
      '/rooms/*/data/overlays/*/condition/location/inventory/inventory/owner/kind',
      '/rooms/*/data/overlays/*/condition/location/inventory/inventory/owner/room/$ref/collection',
      '/rooms/*/data/overlays/*/condition/location/inventory/inventory/owner/room/$ref/id',
      '/rooms/*/data/overlays/*/condition/location/inventory/inventoryId',
      '/rooms/*/data/overlays/*/condition/location/inventory/kind',
      '/rooms/*/data/overlays/*/condition/location/inventory/owner/bindingId',
      '/rooms/*/data/overlays/*/condition/location/inventory/owner/character/$ref/collection',
      '/rooms/*/data/overlays/*/condition/location/inventory/owner/character/$ref/id',
      '/rooms/*/data/overlays/*/condition/location/inventory/owner/featureId',
      '/rooms/*/data/overlays/*/condition/location/inventory/owner/interactable/$ref/id',
      '/rooms/*/data/overlays/*/condition/location/inventory/owner/interactable/$ref/registry',
      '/rooms/*/data/overlays/*/condition/location/inventory/owner/kind',
      '/rooms/*/data/overlays/*/condition/location/inventory/owner/room/$ref/collection',
      '/rooms/*/data/overlays/*/condition/location/inventory/owner/room/$ref/id',
      '/rooms/*/data/overlays/*/condition/location/inventory/owner/slotId',
      '/rooms/*/data/overlays/*/condition/location/kind',
      '/rooms/*/data/overlays/*/condition/location/room/bindingId',
      '/rooms/*/data/overlays/*/condition/location/room/kind',
      '/rooms/*/data/overlays/*/condition/location/room/room/$ref/collection',
      '/rooms/*/data/overlays/*/condition/location/room/room/$ref/id',
      '/rooms/*/data/overlays/*/condition/matcher/definition/$ref/collection',
      '/rooms/*/data/overlays/*/condition/matcher/definition/$ref/id',
      '/rooms/*/data/overlays/*/condition/matcher/exact/bindingId',
      '/rooms/*/data/overlays/*/condition/matcher/exact/interactable/$ref/id',
      '/rooms/*/data/overlays/*/condition/matcher/exact/interactable/$ref/registry',
      '/rooms/*/data/overlays/*/condition/matcher/exact/kind',
      '/rooms/*/data/overlays/*/condition/matcher/exact/slotId',
      '/rooms/*/data/overlays/*/condition/matcher/properties/*/propertyId',
      '/rooms/*/data/overlays/*/condition/matcher/properties/*/value',
      '/rooms/*/data/overlays/*/condition/matcher/traits/*/$ref/collection',
      '/rooms/*/data/overlays/*/condition/matcher/traits/*/$ref/id',
      '/rooms/*/data/overlays/*/condition/operator',
      '/rooms/*/data/overlays/*/condition/owner/bindingId',
      '/rooms/*/data/overlays/*/condition/owner/character/$ref/collection',
      '/rooms/*/data/overlays/*/condition/owner/character/$ref/id',
      '/rooms/*/data/overlays/*/condition/owner/featureId',
      '/rooms/*/data/overlays/*/condition/owner/interactable/$ref/id',
      '/rooms/*/data/overlays/*/condition/owner/interactable/$ref/registry',
      '/rooms/*/data/overlays/*/condition/owner/kind',
      '/rooms/*/data/overlays/*/condition/owner/room/$ref/collection',
      '/rooms/*/data/overlays/*/condition/owner/room/$ref/id',
      '/rooms/*/data/overlays/*/condition/owner/slotId',
      '/rooms/*/data/overlays/*/condition/present',
      '/rooms/*/data/overlays/*/condition/propertyId',
      '/rooms/*/data/overlays/*/condition/quantity',
      '/rooms/*/data/overlays/*/condition/source',
      '/rooms/*/data/overlays/*/condition/subject/bindingId',
      '/rooms/*/data/overlays/*/condition/subject/character/$ref/collection',
      '/rooms/*/data/overlays/*/condition/subject/character/$ref/id',
      '/rooms/*/data/overlays/*/condition/subject/interactable/$ref/id',
      '/rooms/*/data/overlays/*/condition/subject/interactable/$ref/registry',
      '/rooms/*/data/overlays/*/condition/subject/kind',
      '/rooms/*/data/overlays/*/condition/subject/slotId',
      '/rooms/*/data/overlays/*/condition/trait/$ref/collection',
      '/rooms/*/data/overlays/*/condition/trait/$ref/id',
      '/rooms/*/data/overlays/*/condition/value',
      '/rooms/*/data/overlays/*/condition/variable/$ref/collection',
      '/rooms/*/data/overlays/*/condition/variable/$ref/id',
      '/rooms/*/data/overlays/*/id',
      '/rooms/*/data/overlays/*/layout/$ref/collection',
      '/rooms/*/data/overlays/*/layout/$ref/id',
      '/rooms/*/data/overlays/*/order',
      '/rooms/*/data/overlays/*/visible',
    ] as const
  ).map((path) => path as JsonPointer),
  // #735 preserves the retired Room Environment schema leaves solely for
  // alignment with the historical reviewed graph-effect sequence.
  ...(
    [
      '/rooms/*/data/environments/*/bounds/height',
      '/rooms/*/data/environments/*/bounds/width',
      '/rooms/*/data/environments/*/bounds/x',
      '/rooms/*/data/environments/*/bounds/y',
      '/rooms/*/data/environments/*/clock',
      '/rooms/*/data/environments/*/condition/additionalDependencies/targets/*/collection',
      '/rooms/*/data/environments/*/condition/additionalDependencies/targets/*/exitId',
      '/rooms/*/data/environments/*/condition/additionalDependencies/targets/*/id',
      '/rooms/*/data/environments/*/condition/additionalDependencies/targets/*/kind',
      '/rooms/*/data/environments/*/condition/additionalDependencies/targets/*/owner/id',
      '/rooms/*/data/environments/*/condition/additionalDependencies/targets/*/owner/kind',
      '/rooms/*/data/environments/*/condition/additionalDependencies/targets/*/placementId',
      '/rooms/*/data/environments/*/condition/additionalDependencies/targets/*/propertyId',
      '/rooms/*/data/environments/*/condition/additionalDependencies/targets/*/roomId',
      '/rooms/*/data/environments/*/condition/condition',
      '/rooms/*/data/environments/*/condition/conditions/*',
      '/rooms/*/data/environments/*/condition/inventory/bindingId',
      '/rooms/*/data/environments/*/condition/inventory/inventory/inventoryId',
      '/rooms/*/data/environments/*/condition/inventory/inventory/owner/character/$ref/collection',
      '/rooms/*/data/environments/*/condition/inventory/inventory/owner/character/$ref/id',
      '/rooms/*/data/environments/*/condition/inventory/inventory/owner/featureId',
      '/rooms/*/data/environments/*/condition/inventory/inventory/owner/interactable/$ref/id',
      '/rooms/*/data/environments/*/condition/inventory/inventory/owner/interactable/$ref/registry',
      '/rooms/*/data/environments/*/condition/inventory/inventory/owner/kind',
      '/rooms/*/data/environments/*/condition/inventory/inventory/owner/room/$ref/collection',
      '/rooms/*/data/environments/*/condition/inventory/inventory/owner/room/$ref/id',
      '/rooms/*/data/environments/*/condition/inventory/inventoryId',
      '/rooms/*/data/environments/*/condition/inventory/kind',
      '/rooms/*/data/environments/*/condition/inventory/owner/bindingId',
      '/rooms/*/data/environments/*/condition/inventory/owner/character/$ref/collection',
      '/rooms/*/data/environments/*/condition/inventory/owner/character/$ref/id',
      '/rooms/*/data/environments/*/condition/inventory/owner/featureId',
      '/rooms/*/data/environments/*/condition/inventory/owner/interactable/$ref/id',
      '/rooms/*/data/environments/*/condition/inventory/owner/interactable/$ref/registry',
      '/rooms/*/data/environments/*/condition/inventory/owner/kind',
      '/rooms/*/data/environments/*/condition/inventory/owner/room/$ref/collection',
      '/rooms/*/data/environments/*/condition/inventory/owner/room/$ref/id',
      '/rooms/*/data/environments/*/condition/inventory/owner/slotId',
      '/rooms/*/data/environments/*/condition/kind',
      '/rooms/*/data/environments/*/condition/location/inventory/bindingId',
      '/rooms/*/data/environments/*/condition/location/inventory/inventory/inventoryId',
      '/rooms/*/data/environments/*/condition/location/inventory/inventory/owner/character/$ref/collection',
      '/rooms/*/data/environments/*/condition/location/inventory/inventory/owner/character/$ref/id',
      '/rooms/*/data/environments/*/condition/location/inventory/inventory/owner/featureId',
      '/rooms/*/data/environments/*/condition/location/inventory/inventory/owner/interactable/$ref/id',
      '/rooms/*/data/environments/*/condition/location/inventory/inventory/owner/interactable/$ref/registry',
      '/rooms/*/data/environments/*/condition/location/inventory/inventory/owner/kind',
      '/rooms/*/data/environments/*/condition/location/inventory/inventory/owner/room/$ref/collection',
      '/rooms/*/data/environments/*/condition/location/inventory/inventory/owner/room/$ref/id',
      '/rooms/*/data/environments/*/condition/location/inventory/inventoryId',
      '/rooms/*/data/environments/*/condition/location/inventory/kind',
      '/rooms/*/data/environments/*/condition/location/inventory/owner/bindingId',
      '/rooms/*/data/environments/*/condition/location/inventory/owner/character/$ref/collection',
      '/rooms/*/data/environments/*/condition/location/inventory/owner/character/$ref/id',
      '/rooms/*/data/environments/*/condition/location/inventory/owner/featureId',
      '/rooms/*/data/environments/*/condition/location/inventory/owner/interactable/$ref/id',
      '/rooms/*/data/environments/*/condition/location/inventory/owner/interactable/$ref/registry',
      '/rooms/*/data/environments/*/condition/location/inventory/owner/kind',
      '/rooms/*/data/environments/*/condition/location/inventory/owner/room/$ref/collection',
      '/rooms/*/data/environments/*/condition/location/inventory/owner/room/$ref/id',
      '/rooms/*/data/environments/*/condition/location/inventory/owner/slotId',
      '/rooms/*/data/environments/*/condition/location/kind',
      '/rooms/*/data/environments/*/condition/location/room/bindingId',
      '/rooms/*/data/environments/*/condition/location/room/kind',
      '/rooms/*/data/environments/*/condition/location/room/room/$ref/collection',
      '/rooms/*/data/environments/*/condition/location/room/room/$ref/id',
      '/rooms/*/data/environments/*/condition/matcher/definition/$ref/collection',
      '/rooms/*/data/environments/*/condition/matcher/definition/$ref/id',
      '/rooms/*/data/environments/*/condition/matcher/exact/bindingId',
      '/rooms/*/data/environments/*/condition/matcher/exact/interactable/$ref/id',
      '/rooms/*/data/environments/*/condition/matcher/exact/interactable/$ref/registry',
      '/rooms/*/data/environments/*/condition/matcher/exact/kind',
      '/rooms/*/data/environments/*/condition/matcher/exact/slotId',
      '/rooms/*/data/environments/*/condition/matcher/properties/*/propertyId',
      '/rooms/*/data/environments/*/condition/matcher/properties/*/value',
      '/rooms/*/data/environments/*/condition/matcher/traits/*/$ref/collection',
      '/rooms/*/data/environments/*/condition/matcher/traits/*/$ref/id',
      '/rooms/*/data/environments/*/condition/operator',
      '/rooms/*/data/environments/*/condition/owner/bindingId',
      '/rooms/*/data/environments/*/condition/owner/character/$ref/collection',
      '/rooms/*/data/environments/*/condition/owner/character/$ref/id',
      '/rooms/*/data/environments/*/condition/owner/featureId',
      '/rooms/*/data/environments/*/condition/owner/interactable/$ref/id',
      '/rooms/*/data/environments/*/condition/owner/interactable/$ref/registry',
      '/rooms/*/data/environments/*/condition/owner/kind',
      '/rooms/*/data/environments/*/condition/owner/room/$ref/collection',
      '/rooms/*/data/environments/*/condition/owner/room/$ref/id',
      '/rooms/*/data/environments/*/condition/owner/slotId',
      '/rooms/*/data/environments/*/condition/present',
      '/rooms/*/data/environments/*/condition/propertyId',
      '/rooms/*/data/environments/*/condition/quantity',
      '/rooms/*/data/environments/*/condition/source',
      '/rooms/*/data/environments/*/condition/subject/bindingId',
      '/rooms/*/data/environments/*/condition/subject/character/$ref/collection',
      '/rooms/*/data/environments/*/condition/subject/character/$ref/id',
      '/rooms/*/data/environments/*/condition/subject/interactable/$ref/id',
      '/rooms/*/data/environments/*/condition/subject/interactable/$ref/registry',
      '/rooms/*/data/environments/*/condition/subject/kind',
      '/rooms/*/data/environments/*/condition/subject/slotId',
      '/rooms/*/data/environments/*/condition/trait/$ref/collection',
      '/rooms/*/data/environments/*/condition/trait/$ref/id',
      '/rooms/*/data/environments/*/condition/value',
      '/rooms/*/data/environments/*/condition/variable/$ref/collection',
      '/rooms/*/data/environments/*/condition/variable/$ref/id',
      '/rooms/*/data/environments/*/id',
      '/rooms/*/data/environments/*/materialApplication/material/$ref/collection',
      '/rooms/*/data/environments/*/materialApplication/material/$ref/id',
      '/rooms/*/data/environments/*/materialApplication/parameters/*/source/facet',
      '/rooms/*/data/environments/*/materialApplication/parameters/*/source/kind',
      '/rooms/*/data/environments/*/materialApplication/parameters/*/source/property',
      '/rooms/*/data/environments/*/materialApplication/parameters/*/source/value',
      '/rooms/*/data/environments/*/materialApplication/parameters/*/source/value/*',
      '/rooms/*/data/environments/*/materialApplication/parameters/*/source/value/a',
      '/rooms/*/data/environments/*/materialApplication/parameters/*/source/value/b',
      '/rooms/*/data/environments/*/materialApplication/parameters/*/source/value/g',
      '/rooms/*/data/environments/*/materialApplication/parameters/*/source/value/r',
      '/rooms/*/data/environments/*/materialApplication/parameters/*/type',
      '/rooms/*/data/environments/*/materialApplication/textures/*/source/$ref/collection',
      '/rooms/*/data/environments/*/materialApplication/textures/*/source/$ref/id',
      '/rooms/*/data/environments/*/opacity',
      '/rooms/*/data/environments/*/order',
      '/rooms/*/data/environments/*/plane',
      '/rooms/*/data/environments/*/scrollPerSecond/x',
      '/rooms/*/data/environments/*/scrollPerSecond/y',
      '/rooms/*/data/environments/*/visible',
      '/rooms/*/data/environments/*/visual/animation/$ref/collection',
      '/rooms/*/data/environments/*/visual/animation/$ref/id',
      '/rooms/*/data/environments/*/visual/image/$ref/collection',
      '/rooms/*/data/environments/*/visual/image/$ref/id',
      '/rooms/*/data/environments/*/visual/kind',
      '/rooms/*/data/environments/*/visual/motionId',
      '/rooms/*/data/environments/*/visual/playback/clock',
      '/rooms/*/data/environments/*/visual/playback/initialMarker',
      '/rooms/*/data/environments/*/visual/playback/loopRange/end',
      '/rooms/*/data/environments/*/visual/playback/loopRange/start',
      '/rooms/*/data/environments/*/visual/playback/rate',
      '/rooms/*/data/environments/*/visual/playback/repeat',
    ] as const
  ).map((path) => path as JsonPointer),
  '/interactables/*/data/presentation/sprite/$ref/collection' as JsonPointer,
  '/interactables/*/data/presentation/sprite/$ref/id' as JsonPointer,
  // #294 removes authored Shader records entirely. Preserve the retired Shader leaf paths only for
  // alignment with the reviewed pre-cutover graph-effect sequence; source-backed shader files are
  // physical project sources and no longer contribute semantic Shader-record graph nodes.
  ...([
    '/shaders/*/data/displayName',
    '/shaders/*/data/kind',
    '/shaders/*/data/roleBindings/*/fragmentShader/$ref/collection',
    '/shaders/*/data/roleBindings/*/fragmentShader/$ref/id',
    '/shaders/*/data/roleBindings/*/role',
    '/shaders/*/data/roleBindings/*/vertexShader/$ref/collection',
    '/shaders/*/data/roleBindings/*/vertexShader/$ref/id',
    '/shaders/*/data/roles/*',
    '/shaders/*/data/samplers/*/binding',
    '/shaders/*/data/samplers/*/name',
    '/shaders/*/data/samplers/*/type',
    '/shaders/*/data/stages/*/compiled/*/byteHash',
    '/shaders/*/data/stages/*/compiled/*/byteSize',
    '/shaders/*/data/stages/*/compiled/*/compileInputFingerprint',
    '/shaders/*/data/stages/*/compiled/*/path',
    '/shaders/*/data/stages/*/sourceAsset/$ref/collection',
    '/shaders/*/data/stages/*/sourceAsset/$ref/id',
    '/shaders/*/data/stages/*/sourceMode',
    '/shaders/*/data/stages/*/sourceText',
    '/shaders/*/data/stages/*/stage',
    '/shaders/*/data/uniforms/*/binding',
    '/shaders/*/data/uniforms/*/default',
    '/shaders/*/data/uniforms/*/default/*',
    '/shaders/*/data/uniforms/*/default/a',
    '/shaders/*/data/uniforms/*/default/b',
    '/shaders/*/data/uniforms/*/default/g',
    '/shaders/*/data/uniforms/*/default/r',
    '/shaders/*/data/uniforms/*/label',
    '/shaders/*/data/uniforms/*/name',
    '/shaders/*/data/uniforms/*/range/*',
    '/shaders/*/data/uniforms/*/type',
    '/shaders/*/description',
    '/shaders/*/id',
    '/shaders/*/label',
  ] as JsonPointer[]),
  // #294 also replaces the previous Material/Script leaves below. Retain their old paths only for
  // review-code alignment; the canonical replacement leaves are classified explicitly above.
  ...([
    '/materials/*/data/baseMaterialId',
    '/materials/*/data/role',
    '/materials/*/data/shader/$ref/collection',
    '/materials/*/data/shader/$ref/id',
    '/materials/*/data/textures/*/sampler',
    '/materials/*/data/uniforms/*/name',
    '/materials/*/data/uniforms/*/value',
    '/materials/*/data/uniforms/*/value/*',
    '/materials/*/data/uniforms/*/value/a',
    '/materials/*/data/uniforms/*/value/b',
    '/materials/*/data/uniforms/*/value/g',
    '/materials/*/data/uniforms/*/value/r',
    '/scripts/*/data/source/asset/$ref/collection',
    '/scripts/*/data/source/asset/$ref/id',
    '/layouts/*/data/lua/sourceAsset/$ref/collection',
    '/layouts/*/data/lua/sourceAsset/$ref/id',
    '/layouts/*/data/dependencies/scripts/*/$ref/collection',
    '/layouts/*/data/dependencies/scripts/*/$ref/id',
  ] as JsonPointer[]),
  // #197 replaces the old detached locale catalog and fallback selector at the preserved authoring
  // schema version. Keep their reviewed slots solely to retain graph-effect alignment.
  '/localization/catalogs/*/*' as JsonPointer,
  '/localization/fallbackLocale' as JsonPointer,
  // The assembled AuthoringProject no longer owns a compatibility epoch. Preserve its retired
  // top-level version leaf only for alignment with the reviewed pre-refactor graph-effect sequence.
  '/schemaVersion' as JsonPointer,
  ...retiredPropertyBearingRoots.flatMap((root) => [
    `/${root}/*/extends` as JsonPointer,
    `/${root}/*/properties/*` as JsonPointer,
  ]),
  // #141 contracts the temporary global identity Property registry and the last value-only
  // assignment maps. Preserve those retired same-version leaves only to keep the pre-#141 reviewed
  // field-effect sequence aligned; owner-local/default Property leaves are classified by their
  // existing owner contributions.
  '/properties/*/defaultValue' as JsonPointer,
  '/properties/*/description' as JsonPointer,
  '/properties/*/enumValues/*' as JsonPointer,
  '/properties/*/id' as JsonPointer,
  '/properties/*/label' as JsonPointer,
  '/properties/*/nullable' as JsonPointer,
  '/properties/*/ownerKinds/*' as JsonPointer,
  '/properties/*/type' as JsonPointer,
  '/characters/*/properties/*' as JsonPointer,
  '/rooms/*/properties/*' as JsonPointer,
  '/interactables/*/properties/*' as JsonPointer,
  // #71 moves semantic enabled state off Room presentation occurrences and introduces canonical
  // Interactable Location in its place. Keep the retired leaf only to preserve the pre-#71
  // reviewed-effect alignment; the new Location leaves are classified explicitly above.
  '/rooms/*/data/interactables/*/enabled' as JsonPointer,
  // #116 moves declared Interactable enabled/visible state from reusable definitions to the exact
  // project-level Instance registry. Registry leaves are classified explicitly above; retain the
  // two removed definition-state leaves solely to preserve the reviewed sequence alignment.
  '/interactables/*/data/initialState/enabled' as JsonPointer,
  '/interactables/*/data/initialState/visible' as JsonPointer,
  // #72 atomically replaces the one-leaf startupHook source with a two-leaf typed Script Module
  // reference at the same schema version. The new reference leaves are classified explicitly above;
  // retain the retired source leaf only so the preserved pre-replacement reviewed sequence does not
  // shift unrelated field effects.
  '/startupHook/source' as JsonPointer,
  // #84 replaces the provisional Verb quickAction leaf with explicit/rule-derived Offer semantics
  // at the preserved authoring schema version. Retain the retired leaf only to preserve the
  // pre-replacement reviewed-effect alignment; all Offer leaves are classified explicitly above.
  '/verbs/*/data/quickAction' as JsonPointer,
  // #79 removes the provisional Room lifecycle effect arrays and standalone composition Script
  // surface. Lifecycle handlers and Compose are now resolved exclusively through the #74 Hook
  // Registry mappings. Retain the removed same-version leaves so unrelated reviewed graph effects
  // remain aligned with the pre-#79 schema contract.
  ...['afterEnter', 'afterLeave', 'beforeEnter', 'beforeLeave'].flatMap((hook) => [
    `/rooms/*/data/lifecycle/${hook}/*/kind` as JsonPointer,
    `/rooms/*/data/lifecycle/${hook}/*/source` as JsonPointer,
    `/rooms/*/data/lifecycle/${hook}/*/value` as JsonPointer,
    `/rooms/*/data/lifecycle/${hook}/*/variable/$ref/collection` as JsonPointer,
    `/rooms/*/data/lifecycle/${hook}/*/variable/$ref/id` as JsonPointer,
  ]),
  '/rooms/*/data/compose/additionalDependencies/targets/*/collection' as JsonPointer,
  '/rooms/*/data/compose/additionalDependencies/targets/*/exitId' as JsonPointer,
  '/rooms/*/data/compose/additionalDependencies/targets/*/id' as JsonPointer,
  '/rooms/*/data/compose/additionalDependencies/targets/*/kind' as JsonPointer,
  '/rooms/*/data/compose/additionalDependencies/targets/*/owner/id' as JsonPointer,
  '/rooms/*/data/compose/additionalDependencies/targets/*/owner/kind' as JsonPointer,
  '/rooms/*/data/compose/additionalDependencies/targets/*/placementId' as JsonPointer,
  '/rooms/*/data/compose/additionalDependencies/targets/*/propertyId' as JsonPointer,
  '/rooms/*/data/compose/additionalDependencies/targets/*/roomId' as JsonPointer,
  '/rooms/*/data/compose/script/$ref/collection' as JsonPointer,
  '/rooms/*/data/compose/script/$ref/id' as JsonPointer,
  // #85 removes semantic Interaction contexts. Retain those same-version leaves solely to keep the
  // pre-#85 reviewed graph-effect alignment while the replacement Guard/priority leaves above are
  // classified explicitly.
  ...sortedSchemaLeafPaths
    .filter((path) => /^\/interactions\/\*\/data\/rules\/\*\/guard(?:\/|$)/.test(path))
    .map((path) => path.replace('/guard', '/context/condition') as JsonPointer),
  '/interactions/*/data/rules/*/context/kind' as JsonPointer,
  '/interactions/*/data/rules/*/context/room/$ref/collection' as JsonPointer,
  '/interactions/*/data/rules/*/context/room/$ref/id' as JsonPointer,
  '/interactions/*/data/rules/*/context/placement/room' as JsonPointer,
  '/interactions/*/data/rules/*/context/placement/placement' as JsonPointer,
  // #122 removes the nested Apply Effect discriminator while preserving equivalent Global Property
  // and Lua commands at the instruction level. The top-level command discriminator already occupies
  // the old instruction-kind review slot, so retain only this removed nested discriminator for the
  // two reviewed Interaction-program hosts.
  '/interactions/*/data/rules/*/program/instructions/*/effect/kind' as JsonPointer,
  '/verbs/*/data/defaultProgram/instructions/*/effect/kind' as JsonPointer,
  // #82 removes provisional Map position/shape and separately-authored Connection endpoint fields.
  // Retain those removed same-version leaves solely to preserve reviewed-effect alignment; every new
  // #82 Map leaf is classified explicitly above.
  '/maps/*/data/locations/*/position/x' as JsonPointer,
  '/maps/*/data/locations/*/position/y' as JsonPointer,
  '/maps/*/data/locations/*/shape/kind' as JsonPointer,
  '/maps/*/data/locations/*/shape/radius' as JsonPointer,
  '/maps/*/data/locations/*/shape/width' as JsonPointer,
  '/maps/*/data/locations/*/shape/height' as JsonPointer,
  '/maps/*/data/connections/*/exit/room' as JsonPointer,
  '/maps/*/data/connections/*/exit/exit' as JsonPointer,
  '/maps/*/data/connections/*/sourceLocation' as JsonPointer,
  '/maps/*/data/connections/*/targetLocation' as JsonPointer,
  // #91 atomically replaces the old Character-wide Pose visual and Expression sprite/material
  // overrides. Retain those removed same-version leaves only to keep unrelated reviewed graph
  // effects aligned; every replacement presentation leaf is classified explicitly above.
  '/characters/*/data/defaults/poseId' as JsonPointer,
  '/characters/*/data/poses/*/id' as JsonPointer,
  '/characters/*/data/poses/*/label' as JsonPointer,
  '/characters/*/data/poses/*/sprite/$ref/collection' as JsonPointer,
  '/characters/*/data/poses/*/sprite/$ref/id' as JsonPointer,
  '/characters/*/data/poses/*/material/$ref/collection' as JsonPointer,
  '/characters/*/data/poses/*/material/$ref/id' as JsonPointer,
  '/characters/*/data/poses/*/offset/x' as JsonPointer,
  '/characters/*/data/poses/*/offset/y' as JsonPointer,
  '/characters/*/data/poses/*/scale' as JsonPointer,
  '/characters/*/data/poses/*/anchor/x' as JsonPointer,
  '/characters/*/data/poses/*/anchor/y' as JsonPointer,
  '/characters/*/data/expressions/*/poseId' as JsonPointer,
  '/characters/*/data/expressions/*/sprite/$ref/collection' as JsonPointer,
  '/characters/*/data/expressions/*/sprite/$ref/id' as JsonPointer,
  '/characters/*/data/expressions/*/material/$ref/collection' as JsonPointer,
  '/characters/*/data/expressions/*/material/$ref/id' as JsonPointer,
  // #97 atomically replaces the generic Scene continuation target with explicit Scene terminal
  // control. Retain the two removed continuation leaves solely to preserve the reviewed pre-#97
  // field-effect sequence; all replacement terminal/input/outcome leaves are classified above.
  '/scenes/*/data/continuation/kind' as JsonPointer,
  '/scenes/*/data/continuation/id' as JsonPointer,
  // #123 replaces the legacy two-variant Scene choice Effect payload with the canonical Gameplay
  // Command union. Preserve the five removed Effect leaves only for pre-#123 reviewed-effect
  // alignment; every replacement command leaf is classified explicitly above.
  '/scenes/*/data/steps/*/options/*/effects/*/kind' as JsonPointer,
  '/scenes/*/data/steps/*/options/*/effects/*/source' as JsonPointer,
  '/scenes/*/data/steps/*/options/*/effects/*/value' as JsonPointer,
  '/scenes/*/data/steps/*/options/*/effects/*/variable/$ref/collection' as JsonPointer,
  '/scenes/*/data/steps/*/options/*/effects/*/variable/$ref/id' as JsonPointer,
  // #102 removes provisional Test-local setup/assertion/UI-gesture forms and replaces the executable
  // step vocabulary with semantic runtime identities. Retain the removed same-version leaves only
  // for alignment with the reviewed pre-#102 graph-effect sequence; #244 restores the stable
  // uiClick documentId/selector leaves, so only the retired positional target remains here.
  '/tests/*/data/checkScript' as JsonPointer,
  '/tests/*/data/entrypoint/$ref/collection' as JsonPointer,
  '/tests/*/data/entrypoint/$ref/id' as JsonPointer,
  '/tests/*/data/fixedDeltaSeconds' as JsonPointer,
  '/tests/*/data/initScript' as JsonPointer,
  '/tests/*/data/startingInventory/*/$ref/collection' as JsonPointer,
  '/tests/*/data/startingInventory/*/$ref/id' as JsonPointer,
  '/tests/*/data/steps/*/assertions/*/enabled' as JsonPointer,
  '/tests/*/data/steps/*/assertions/*/entity/$ref/collection' as JsonPointer,
  '/tests/*/data/steps/*/assertions/*/entity/$ref/id' as JsonPointer,
  '/tests/*/data/steps/*/assertions/*/expected' as JsonPointer,
  '/tests/*/data/steps/*/assertions/*/expected/*' as JsonPointer,
  '/tests/*/data/steps/*/assertions/*/id' as JsonPointer,
  '/tests/*/data/steps/*/assertions/*/key' as JsonPointer,
  '/tests/*/data/steps/*/assertions/*/label' as JsonPointer,
  '/tests/*/data/steps/*/assertions/*/type' as JsonPointer,
  '/tests/*/data/steps/*/assertions/*/value' as JsonPointer,
  '/tests/*/data/steps/*/assertions/*/variable/$ref/collection' as JsonPointer,
  '/tests/*/data/steps/*/assertions/*/variable/$ref/id' as JsonPointer,
  '/tests/*/data/steps/*/checkScript' as JsonPointer,
  '/tests/*/data/steps/*/deltaSeconds' as JsonPointer,
  '/tests/*/data/steps/*/dialogueOption/optionIndex' as JsonPointer,
  '/tests/*/data/steps/*/initScript' as JsonPointer,
  '/tests/*/data/steps/*/loadSave/payload' as JsonPointer,
  '/tests/*/data/steps/*/loadSave/payload/*' as JsonPointer,
  '/tests/*/data/steps/*/loadSave/slotId' as JsonPointer,
  '/tests/*/data/steps/*/navigate/direction' as JsonPointer,
  '/tests/*/data/steps/*/navigate/target/$ref/collection' as JsonPointer,
  '/tests/*/data/steps/*/navigate/target/$ref/id' as JsonPointer,
  '/tests/*/data/steps/*/setEntrypoint/entrypoint/$ref/collection' as JsonPointer,
  '/tests/*/data/steps/*/setEntrypoint/entrypoint/$ref/id' as JsonPointer,
  '/tests/*/data/steps/*/uiClick/target' as JsonPointer,
].sort();
// #720 retires the old defaultFont Asset reference. Preserve only the two
// historical review slots; the new typography leaves are explicitly classified.
const legacyReviewedPaths = [
  ...legacySchemaLeafPaths,
  // #735: retired Room placements retain historical effect-code alignment only.
  '/rooms/*/data/placements/*/bounds/height' as JsonPointer,
  '/rooms/*/data/placements/*/bounds/width' as JsonPointer,
  '/rooms/*/data/placements/*/bounds/x' as JsonPointer,
  '/rooms/*/data/placements/*/bounds/y' as JsonPointer,
  '/rooms/*/data/placements/*/id' as JsonPointer,
  '/rooms/*/data/placements/*/presentation/label/markup' as JsonPointer,
  '/rooms/*/data/placements/*/presentation/label/source/additionalDependencies/targets/*/collection' as JsonPointer,
  '/rooms/*/data/placements/*/presentation/label/source/additionalDependencies/targets/*/exitId' as JsonPointer,
  '/rooms/*/data/placements/*/presentation/label/source/additionalDependencies/targets/*/id' as JsonPointer,
  '/rooms/*/data/placements/*/presentation/label/source/additionalDependencies/targets/*/kind' as JsonPointer,
  '/rooms/*/data/placements/*/presentation/label/source/additionalDependencies/targets/*/owner/id' as JsonPointer,
  '/rooms/*/data/placements/*/presentation/label/source/additionalDependencies/targets/*/owner/kind' as JsonPointer,
  '/rooms/*/data/placements/*/presentation/label/source/additionalDependencies/targets/*/placementId' as JsonPointer,
  '/rooms/*/data/placements/*/presentation/label/source/additionalDependencies/targets/*/propertyId' as JsonPointer,
  '/rooms/*/data/placements/*/presentation/label/source/additionalDependencies/targets/*/roomId' as JsonPointer,
  '/rooms/*/data/placements/*/presentation/label/source/key' as JsonPointer,
  '/rooms/*/data/placements/*/presentation/label/source/kind' as JsonPointer,
  '/rooms/*/data/placements/*/presentation/label/source/source' as JsonPointer,
  '/rooms/*/data/placements/*/presentation/label/source/text' as JsonPointer,
  '/rooms/*/data/placements/*/presentation/layout' as JsonPointer,
  '/rooms/*/data/placements/*/presentation/layout/$ref/collection' as JsonPointer,
  '/rooms/*/data/placements/*/presentation/layout/$ref/id' as JsonPointer,
  '/rooms/*/data/placements/*/presentation/layoutOrder' as JsonPointer,
  // #735: retired Room interactables retain historical effect-code alignment only.
  '/rooms/*/data/interactables/*/condition/additionalDependencies/targets/*/collection' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/additionalDependencies/targets/*/exitId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/additionalDependencies/targets/*/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/additionalDependencies/targets/*/kind' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/additionalDependencies/targets/*/owner/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/additionalDependencies/targets/*/owner/kind' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/additionalDependencies/targets/*/placementId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/additionalDependencies/targets/*/propertyId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/additionalDependencies/targets/*/roomId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/condition' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/conditions/*' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/bindingId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/inventory/inventoryId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/inventory/owner/character/$ref/collection' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/inventory/owner/character/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/inventory/owner/featureId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/inventory/owner/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/inventory/owner/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/inventory/owner/kind' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/inventory/owner/room/$ref/collection' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/inventory/owner/room/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/inventoryId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/kind' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/owner/bindingId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/owner/character/$ref/collection' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/owner/character/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/owner/featureId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/owner/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/owner/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/owner/kind' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/owner/room/$ref/collection' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/owner/room/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/inventory/owner/slotId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/kind' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/bindingId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/inventory/inventoryId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/inventory/owner/character/$ref/collection' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/inventory/owner/character/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/inventory/owner/featureId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/inventory/owner/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/inventory/owner/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/inventory/owner/kind' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/inventory/owner/room/$ref/collection' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/inventory/owner/room/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/inventoryId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/kind' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/owner/bindingId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/owner/character/$ref/collection' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/owner/character/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/owner/featureId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/owner/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/owner/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/owner/kind' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/owner/room/$ref/collection' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/owner/room/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/inventory/owner/slotId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/kind' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/room/bindingId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/room/kind' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/room/room/$ref/collection' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/location/room/room/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/matcher/definition/$ref/collection' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/matcher/definition/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/matcher/exact/bindingId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/matcher/exact/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/matcher/exact/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/matcher/exact/kind' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/matcher/exact/slotId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/matcher/properties/*/propertyId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/matcher/properties/*/value' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/matcher/traits/*/$ref/collection' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/matcher/traits/*/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/operator' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/owner/bindingId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/owner/character/$ref/collection' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/owner/character/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/owner/featureId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/owner/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/owner/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/owner/kind' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/owner/room/$ref/collection' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/owner/room/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/owner/slotId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/present' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/propertyId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/quantity' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/source' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/subject/bindingId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/subject/character/$ref/collection' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/subject/character/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/subject/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/subject/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/subject/kind' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/subject/slotId' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/trait/$ref/collection' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/trait/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/value' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/variable/$ref/collection' as JsonPointer,
  '/rooms/*/data/interactables/*/condition/variable/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/id' as JsonPointer,
  '/rooms/*/data/interactables/*/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/interactables/*/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/interactables/*/order' as JsonPointer,
  '/rooms/*/data/interactables/*/placementId' as JsonPointer,
  '/rooms/*/data/interactables/*/visible' as JsonPointer,
  // #735: retired Room cast retains historical effect-code alignment only.
  '/rooms/*/data/cast/*/appearanceId' as JsonPointer,
  '/rooms/*/data/cast/*/character/$ref/collection' as JsonPointer,
  '/rooms/*/data/cast/*/character/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/additionalDependencies/targets/*/collection' as JsonPointer,
  '/rooms/*/data/cast/*/condition/additionalDependencies/targets/*/exitId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/additionalDependencies/targets/*/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/additionalDependencies/targets/*/kind' as JsonPointer,
  '/rooms/*/data/cast/*/condition/additionalDependencies/targets/*/owner/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/additionalDependencies/targets/*/owner/kind' as JsonPointer,
  '/rooms/*/data/cast/*/condition/additionalDependencies/targets/*/placementId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/additionalDependencies/targets/*/propertyId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/additionalDependencies/targets/*/roomId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/condition' as JsonPointer,
  '/rooms/*/data/cast/*/condition/conditions/*' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/bindingId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/inventory/inventoryId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/inventory/owner/character/$ref/collection' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/inventory/owner/character/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/inventory/owner/featureId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/inventory/owner/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/inventory/owner/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/inventory/owner/kind' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/inventory/owner/room/$ref/collection' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/inventory/owner/room/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/inventoryId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/kind' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/owner/bindingId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/owner/character/$ref/collection' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/owner/character/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/owner/featureId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/owner/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/owner/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/owner/kind' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/owner/room/$ref/collection' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/owner/room/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/inventory/owner/slotId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/kind' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/bindingId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/inventory/inventoryId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/inventory/owner/character/$ref/collection' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/inventory/owner/character/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/inventory/owner/featureId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/inventory/owner/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/inventory/owner/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/inventory/owner/kind' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/inventory/owner/room/$ref/collection' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/inventory/owner/room/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/inventoryId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/kind' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/owner/bindingId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/owner/character/$ref/collection' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/owner/character/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/owner/featureId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/owner/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/owner/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/owner/kind' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/owner/room/$ref/collection' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/owner/room/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/inventory/owner/slotId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/kind' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/room/bindingId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/room/kind' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/room/room/$ref/collection' as JsonPointer,
  '/rooms/*/data/cast/*/condition/location/room/room/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/matcher/definition/$ref/collection' as JsonPointer,
  '/rooms/*/data/cast/*/condition/matcher/definition/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/matcher/exact/bindingId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/matcher/exact/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/matcher/exact/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/cast/*/condition/matcher/exact/kind' as JsonPointer,
  '/rooms/*/data/cast/*/condition/matcher/exact/slotId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/matcher/properties/*/propertyId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/matcher/properties/*/value' as JsonPointer,
  '/rooms/*/data/cast/*/condition/matcher/traits/*/$ref/collection' as JsonPointer,
  '/rooms/*/data/cast/*/condition/matcher/traits/*/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/operator' as JsonPointer,
  '/rooms/*/data/cast/*/condition/owner/bindingId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/owner/character/$ref/collection' as JsonPointer,
  '/rooms/*/data/cast/*/condition/owner/character/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/owner/featureId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/owner/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/owner/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/cast/*/condition/owner/kind' as JsonPointer,
  '/rooms/*/data/cast/*/condition/owner/room/$ref/collection' as JsonPointer,
  '/rooms/*/data/cast/*/condition/owner/room/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/owner/slotId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/present' as JsonPointer,
  '/rooms/*/data/cast/*/condition/propertyId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/quantity' as JsonPointer,
  '/rooms/*/data/cast/*/condition/source' as JsonPointer,
  '/rooms/*/data/cast/*/condition/subject/bindingId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/subject/character/$ref/collection' as JsonPointer,
  '/rooms/*/data/cast/*/condition/subject/character/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/subject/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/subject/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/cast/*/condition/subject/kind' as JsonPointer,
  '/rooms/*/data/cast/*/condition/subject/slotId' as JsonPointer,
  '/rooms/*/data/cast/*/condition/trait/$ref/collection' as JsonPointer,
  '/rooms/*/data/cast/*/condition/trait/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/condition/value' as JsonPointer,
  '/rooms/*/data/cast/*/condition/variable/$ref/collection' as JsonPointer,
  '/rooms/*/data/cast/*/condition/variable/$ref/id' as JsonPointer,
  '/rooms/*/data/cast/*/expressionId' as JsonPointer,
  '/rooms/*/data/cast/*/id' as JsonPointer,
  '/rooms/*/data/cast/*/idleId' as JsonPointer,
  '/rooms/*/data/cast/*/order' as JsonPointer,
  '/rooms/*/data/cast/*/placementId' as JsonPointer,
  '/rooms/*/data/cast/*/poseId' as JsonPointer,
  '/rooms/*/data/cast/*/profileId' as JsonPointer,
  '/rooms/*/data/cast/*/visible' as JsonPointer,
  // #735: retired Room props retain historical effect-code alignment only.
  '/rooms/*/data/props/*/asset/$ref/collection' as JsonPointer,
  '/rooms/*/data/props/*/asset/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/additionalDependencies/targets/*/collection' as JsonPointer,
  '/rooms/*/data/props/*/condition/additionalDependencies/targets/*/exitId' as JsonPointer,
  '/rooms/*/data/props/*/condition/additionalDependencies/targets/*/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/additionalDependencies/targets/*/kind' as JsonPointer,
  '/rooms/*/data/props/*/condition/additionalDependencies/targets/*/owner/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/additionalDependencies/targets/*/owner/kind' as JsonPointer,
  '/rooms/*/data/props/*/condition/additionalDependencies/targets/*/placementId' as JsonPointer,
  '/rooms/*/data/props/*/condition/additionalDependencies/targets/*/propertyId' as JsonPointer,
  '/rooms/*/data/props/*/condition/additionalDependencies/targets/*/roomId' as JsonPointer,
  '/rooms/*/data/props/*/condition/condition' as JsonPointer,
  '/rooms/*/data/props/*/condition/conditions/*' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/bindingId' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/inventory/inventoryId' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/inventory/owner/character/$ref/collection' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/inventory/owner/character/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/inventory/owner/featureId' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/inventory/owner/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/inventory/owner/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/inventory/owner/kind' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/inventory/owner/room/$ref/collection' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/inventory/owner/room/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/inventoryId' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/kind' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/owner/bindingId' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/owner/character/$ref/collection' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/owner/character/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/owner/featureId' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/owner/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/owner/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/owner/kind' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/owner/room/$ref/collection' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/owner/room/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/inventory/owner/slotId' as JsonPointer,
  '/rooms/*/data/props/*/condition/kind' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/bindingId' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/inventory/inventoryId' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/inventory/owner/character/$ref/collection' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/inventory/owner/character/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/inventory/owner/featureId' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/inventory/owner/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/inventory/owner/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/inventory/owner/kind' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/inventory/owner/room/$ref/collection' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/inventory/owner/room/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/inventoryId' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/kind' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/owner/bindingId' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/owner/character/$ref/collection' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/owner/character/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/owner/featureId' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/owner/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/owner/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/owner/kind' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/owner/room/$ref/collection' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/owner/room/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/inventory/owner/slotId' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/kind' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/room/bindingId' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/room/kind' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/room/room/$ref/collection' as JsonPointer,
  '/rooms/*/data/props/*/condition/location/room/room/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/matcher/definition/$ref/collection' as JsonPointer,
  '/rooms/*/data/props/*/condition/matcher/definition/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/matcher/exact/bindingId' as JsonPointer,
  '/rooms/*/data/props/*/condition/matcher/exact/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/matcher/exact/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/props/*/condition/matcher/exact/kind' as JsonPointer,
  '/rooms/*/data/props/*/condition/matcher/exact/slotId' as JsonPointer,
  '/rooms/*/data/props/*/condition/matcher/properties/*/propertyId' as JsonPointer,
  '/rooms/*/data/props/*/condition/matcher/properties/*/value' as JsonPointer,
  '/rooms/*/data/props/*/condition/matcher/traits/*/$ref/collection' as JsonPointer,
  '/rooms/*/data/props/*/condition/matcher/traits/*/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/operator' as JsonPointer,
  '/rooms/*/data/props/*/condition/owner/bindingId' as JsonPointer,
  '/rooms/*/data/props/*/condition/owner/character/$ref/collection' as JsonPointer,
  '/rooms/*/data/props/*/condition/owner/character/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/owner/featureId' as JsonPointer,
  '/rooms/*/data/props/*/condition/owner/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/owner/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/props/*/condition/owner/kind' as JsonPointer,
  '/rooms/*/data/props/*/condition/owner/room/$ref/collection' as JsonPointer,
  '/rooms/*/data/props/*/condition/owner/room/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/owner/slotId' as JsonPointer,
  '/rooms/*/data/props/*/condition/present' as JsonPointer,
  '/rooms/*/data/props/*/condition/propertyId' as JsonPointer,
  '/rooms/*/data/props/*/condition/quantity' as JsonPointer,
  '/rooms/*/data/props/*/condition/source' as JsonPointer,
  '/rooms/*/data/props/*/condition/subject/bindingId' as JsonPointer,
  '/rooms/*/data/props/*/condition/subject/character/$ref/collection' as JsonPointer,
  '/rooms/*/data/props/*/condition/subject/character/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/subject/interactable/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/subject/interactable/$ref/registry' as JsonPointer,
  '/rooms/*/data/props/*/condition/subject/kind' as JsonPointer,
  '/rooms/*/data/props/*/condition/subject/slotId' as JsonPointer,
  '/rooms/*/data/props/*/condition/trait/$ref/collection' as JsonPointer,
  '/rooms/*/data/props/*/condition/trait/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/condition/value' as JsonPointer,
  '/rooms/*/data/props/*/condition/variable/$ref/collection' as JsonPointer,
  '/rooms/*/data/props/*/condition/variable/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/id' as JsonPointer,
  '/rooms/*/data/props/*/materialApplication/material/$ref/collection' as JsonPointer,
  '/rooms/*/data/props/*/materialApplication/material/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/materialApplication/parameters/*/source/facet' as JsonPointer,
  '/rooms/*/data/props/*/materialApplication/parameters/*/source/kind' as JsonPointer,
  '/rooms/*/data/props/*/materialApplication/parameters/*/source/property' as JsonPointer,
  '/rooms/*/data/props/*/materialApplication/parameters/*/source/value' as JsonPointer,
  '/rooms/*/data/props/*/materialApplication/parameters/*/source/value/*' as JsonPointer,
  '/rooms/*/data/props/*/materialApplication/parameters/*/source/value/a' as JsonPointer,
  '/rooms/*/data/props/*/materialApplication/parameters/*/source/value/b' as JsonPointer,
  '/rooms/*/data/props/*/materialApplication/parameters/*/source/value/g' as JsonPointer,
  '/rooms/*/data/props/*/materialApplication/parameters/*/source/value/r' as JsonPointer,
  '/rooms/*/data/props/*/materialApplication/parameters/*/type' as JsonPointer,
  '/rooms/*/data/props/*/materialApplication/textures/*/source/$ref/collection' as JsonPointer,
  '/rooms/*/data/props/*/materialApplication/textures/*/source/$ref/id' as JsonPointer,
  '/rooms/*/data/props/*/order' as JsonPointer,
  '/rooms/*/data/props/*/placementId' as JsonPointer,
  '/rooms/*/data/props/*/visible' as JsonPointer,
  '/settings/text/defaultFont/$ref/collection' as JsonPointer,
  '/settings/text/defaultFont/$ref/id' as JsonPointer,
]
  .sort()
  .filter((path) => !explicitFieldEffect(path));
// #348 removes the last two retired Material compatibility leaves from this alignment-only tree.
// Their historical effects were both `none`, so drop those fixed slots instead of retaining obsolete
// schema paths solely for positional bookkeeping.
const POST_MATERIAL_CUTOVER_REVIEWED_FIELD_EFFECT_CODES =
  PRE_TRAIT_REVIEWED_FIELD_EFFECT_CODES.split('')
    .filter((_, index) => index !== 410 && index !== 413)
    .join('');
// #402 removes the two temporary Room Environment image-Asset reference leaves instead of
// retaining them as alignment-only legacy paths. Drop their reviewed slots atomically with the
// canonical Visual cutover so later field classifications keep their historical alignment.
const POST_ANIMATION_PHASE1_CUTOVER_REVIEWED_FIELD_EFFECT_CODES =
  POST_MATERIAL_CUTOVER_REVIEWED_FIELD_EFFECT_CODES.split('')
    .filter((_, index) => index !== 502 && index !== 503)
    .join('');
// #897 removed the inline Script Module source leaf at slot 890.
const POST_SCRIPT_CUTOVER_REVIEWED_FIELD_EFFECT_CODES =
  POST_ANIMATION_PHASE1_CUTOVER_REVIEWED_FIELD_EFFECT_CODES.split('')
    .filter((_, index) => index !== 890)
    .join('');
if (legacyReviewedPaths.length !== POST_SCRIPT_CUTOVER_REVIEWED_FIELD_EFFECT_CODES.length) {
  throw new Error(
    `Authoring graph Trait contract replacement changed the legacy reviewed leaf set: expected ${POST_SCRIPT_CUTOVER_REVIEWED_FIELD_EFFECT_CODES.length}, received ${legacyReviewedPaths.length}.`,
  );
}
const legacyReviewedEffects = new Map(
  legacyReviewedPaths.map(
    (path, index) => [path, POST_SCRIPT_CUTOVER_REVIEWED_FIELD_EFFECT_CODES[index]!] as const,
  ),
);
const ACTIVE_REVIEWED_FIELD_EFFECT_CODES = sortedSchemaLeafPaths
  .filter((path) => !explicitFieldEffect(path))
  .map((path) => {
    const roomLifecycleEffect = roomLifecycleGameplayCommandEffect(path);
    if (roomLifecycleEffect) return roomLifecycleEffect;
    if (path.startsWith('/traits/') || isArchetypeContractLeaf(path)) return 'o';
    const segments = parseJsonPointer(path);
    if (
      segments.length === 4 &&
      legacyTraitBearingRoots.has(segments[0] ?? '') &&
      segments[1] === '*' &&
      segments[2] === 'traits' &&
      segments[3] === '*'
    )
      return 'o';
    const preserved = legacyReviewedEffects.get(preservedReviewedPath(path));
    if (!preserved)
      throw new Error(
        `Authoring graph field '${path}' has no preserved pre-Trait effect declaration.`,
      );
    return preserved;
  })
  .join('');

const explicitLeafCount = sortedSchemaLeafPaths.filter((path) => explicitFieldEffect(path)).length;
if (
  ACTIVE_REVIEWED_FIELD_EFFECT_CODES.length + explicitLeafCount !==
  sortedSchemaLeafPaths.length
) {
  throw new Error(
    `Authoring graph field effect declarations changed: expected ${ACTIVE_REVIEWED_FIELD_EFFECT_CODES.length + explicitLeafCount} schema leaves, received ${sortedSchemaLeafPaths.length}. Review every leaf and update the declaration sequence.`,
  );
}

export const AUTHORING_GRAPH_FIELD_METADATA: readonly AuthoringGraphFieldMetadata[] = Object.freeze(
  (() => {
    let reviewedIndex = 0;
    return sortedSchemaLeafPaths.map((path) => {
      const explicitEffect = explicitFieldEffect(path);
      const effect =
        explicitEffect ??
        reviewedFieldEffect(ACTIVE_REVIEWED_FIELD_EFFECT_CODES[reviewedIndex++], path);
      return Object.freeze({ path, effect, schemaRoot: schemaRootForPath(path) });
    });
  })(),
);

export const CURRENT_AUTHORING_GRAPH_FIELD_FINGERPRINTS: Readonly<Record<string, string>> =
  Object.freeze(
    Object.fromEntries(
      [...new Set(AUTHORING_GRAPH_FIELD_METADATA.map((field) => field.schemaRoot))]
        .sort()
        .map((root) => [
          root,
          fnv1a(
            AUTHORING_GRAPH_FIELD_METADATA.filter((field) => field.schemaRoot === root)
              .map((field) => field.path)
              .join('\n'),
          ),
        ]),
    ),
  );

// Changing an authoring schema field requires reviewing its intrinsic graph effect and updating the
// corresponding fingerprint in the same change. This intentionally has no generated fallback.
export const EXPECTED_AUTHORING_GRAPH_FIELD_FINGERPRINTS: Readonly<Record<string, string>> =
  Object.freeze({
    animations: 'bd5627ba',
    archetypes: '20458452',
    assets: '91e9461a',
    bootstrapModule: 'd01eb484',
    characters: '646ac430',
    compositions: '75ef6f02',
    dialogues: '6113cacf',
    entrypoint: 'a61673d4',
    export: 'a3c1d6b3',
    inputActions: '3b0ea2c1',
    interactableInstances: '4d9d8687',
    interactables: '585e15f9',
    interactions: '054a7182',
    inventories: 'a8c38dae',
    layouts: '21065a36',
    localization: '3cedd4cb',
    maps: '59135af0',
    materials: '8b139328',
    'motion-tracks': '5dec5b67',
    prefetchHints: 'b985056c',
    profileProperties: '7610ba84',
    profiles: '1bd1be66',
    project: 'da3be83d',
    rooms: '10e3bbe4',
    scenes: 'a2d40ce9',
    schema: '63fb9bb9',
    scripts: 'ed763f32',
    sessionStages: '664fb502',
    settings: '9abfe215',
    speech: '7ea81b63',
    stages: 'dba8c352',
    tests: '776de8de',
    traits: '371bbceb',
    typography: '52452765',
    undefinedInteractionProgram: '0eb01142',
    unlocks: '394b72ce',
    variables: 'b023a11b',
    verbs: 'f43195ce',
  });

function patternSegmentMatches(pattern: string, actual: string): boolean {
  return pattern === '*' || pattern === actual;
}

function patternMatchesConcretePath(pattern: JsonPointer, path: JsonPointer): boolean {
  const patternSegments = parseJsonPointer(pattern);
  const pathSegments = parseJsonPointer(path);
  if (patternSegments.length !== pathSegments.length) return false;
  return patternSegments.every((segment, index) =>
    patternSegmentMatches(segment, pathSegments[index]!),
  );
}

function concretePathIsSchemaAncestor(path: JsonPointer, pattern: JsonPointer): boolean {
  const pathSegments = parseJsonPointer(path);
  const patternSegments = parseJsonPointer(pattern);
  if (pathSegments.length >= patternSegments.length) return false;
  return pathSegments.every((segment, index) =>
    patternSegmentMatches(patternSegments[index]!, segment),
  );
}

export function classifyAuthoringGraphInputPath(
  path: JsonPointer,
): AuthoringGraphInputClassification | undefined {
  const direct = AUTHORING_GRAPH_FIELD_METADATA.filter((field) =>
    patternMatchesConcretePath(field.path, path),
  ).sort(
    (left, right) => parseJsonPointer(right.path).length - parseJsonPointer(left.path).length,
  )[0];
  if (direct) return Object.freeze({ path, effect: direct.effect });
  if (
    AUTHORING_GRAPH_FIELD_METADATA.some((field) => concretePathIsSchemaAncestor(path, field.path))
  ) {
    return Object.freeze({ path, effect: { kind: 'structural' as const } });
  }
  return undefined;
}
export function assertAuthoringGraphFieldMetadataComplete(): void {
  const expectedRoots = Object.keys(EXPECTED_AUTHORING_GRAPH_FIELD_FINGERPRINTS).sort();
  const currentRoots = Object.keys(CURRENT_AUTHORING_GRAPH_FIELD_FINGERPRINTS).sort();
  if (JSON.stringify(expectedRoots) !== JSON.stringify(currentRoots)) {
    throw new Error(
      `Authoring graph field metadata roots changed. Expected ${JSON.stringify(expectedRoots)}, received ${JSON.stringify(currentRoots)}.`,
    );
  }
  for (const root of currentRoots) {
    const expected = EXPECTED_AUTHORING_GRAPH_FIELD_FINGERPRINTS[root];
    const current = CURRENT_AUTHORING_GRAPH_FIELD_FINGERPRINTS[root];
    if (expected !== current) {
      throw new Error(
        `Authoring graph field metadata for '${root}' changed: expected ${expected}, received ${current}. Review every new or removed field effect and update the fingerprint.`,
      );
    }
  }
}
