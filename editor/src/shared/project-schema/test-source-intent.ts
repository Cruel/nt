import type { TestExpectationType, TestInputType } from './authoring-tests';

/** Source-only requirements. Normalized defaults initialize editor forms, not Test commands. */
export const testSourceStepPayloads: Partial<
  Record<TestInputType, { readonly key: string; readonly fields: readonly string[] }>
> = {
  'dialogue-choice': { key: 'dialogueChoice', fields: ['edgeId'] },
  'line-interrupt': { key: 'lineInterrupt', fields: ['interruptId'] },
  'statement-navigation': { key: 'statementNavigation', fields: ['direction'] },
  'scene-choice': { key: 'sceneChoice', fields: ['optionId'] },
  'stage-activity-outcome': { key: 'stageActivityOutcome', fields: ['outcome'] },
  navigate: { key: 'navigate', fields: ['exitId'] },
  'ui-click': { key: 'uiClick', fields: ['selector'] },
  save: { key: 'saveSlot', fields: ['slotId'] },
  load: { key: 'saveSlot', fields: ['slotId'] },
  'run-interaction': { key: 'runInteraction', fields: ['verb', 'bindings'] },
  'primary-activate': { key: 'subjectAction', fields: ['subject'] },
  'open-verb-menu': { key: 'subjectAction', fields: ['subject'] },
  'set-voice-locale': { key: 'setVoiceLocale', fields: ['locale'] },
  'set-text-locale': { key: 'setTextLocale', fields: ['locale'] },
};

export const testSourceExpectationPayloads: Record<
  TestExpectationType,
  { readonly key: string; readonly fields: readonly string[] }
> = {
  property: { key: 'property', fields: ['scope', 'propertyId'] },
  'current-room': { key: 'currentRoom', fields: ['roomId'] },
  location: { key: 'location', fields: ['entityKind', 'entityId', 'locationKind'] },
  quantity: { key: 'quantity', fields: ['interactableId'] },
  trait: { key: 'trait', fields: ['ownerKind', 'ownerId', 'traitId'] },
  'entity-state': { key: 'entityState', fields: ['entityKind', 'entityId', 'field'] },
  'active-flow': { key: 'activeFlow', fields: ['kind', 'flowId'] },
  layout: { key: 'layout', fields: ['layoutId', 'field'] },
  'ui-element': { key: 'uiElement', fields: ['selector', 'field'] },
  event: { key: 'event', fields: ['kind'] },
  diagnostic: { key: 'diagnostic', fields: ['code'] },
  'spatial-clickable': { key: 'spatialClickable', fields: ['targetKind', 'targetId'] },
  'expect-rollback-available': {
    key: 'rollbackAvailable',
    fields: ['canRollback', 'canRollforward'],
  },
  'expect-profile-unlocked': { key: 'profileUnlocked', fields: ['id'] },
  'expect-profile-property': { key: 'profileProperty', fields: ['id', 'value'] },
  'expect-seen': { key: 'seenContent', fields: ['target'] },
  'expect-audio-filter': { key: 'audioFilter', fields: ['target', 'filterKind', 'absent'] },
  'expect-desired-audio': { key: 'desiredAudio', fields: ['instanceId', 'absent'] },
};

export const testSourceComparisonOperators = ['eq', 'ne', 'gt', 'gte', 'lt', 'lte'] as const;
export const testSourceValueExpectations = [
  'property',
  'quantity',
  'entity-state',
  'event',
] as const;
