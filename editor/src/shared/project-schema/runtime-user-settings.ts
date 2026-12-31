// Persisted player settings V1, independent of the Project and Save Contract.
// The native codec is the runtime authority; this schema describes the same wire
// boundary for tooling. Project-dependent accessibility clamping happens on load.
export const desktopKeys = [
  'left',
  'right',
  'up',
  'down',
  'space',
  'enter',
  'tab',
  'backspace',
  'escape',
  'shift',
  'ctrl',
  'alt',
  'home',
  'end',
  'page_up',
  'page_down',
  ...'abcdefghijklmnopqrstuvwxyz'.split(''),
  ...'0123456789'.split(''),
  ...Array.from({ length: 12 }, (_, i) => `f${i + 1}`),
  'wheel_up',
  'wheel_down',
];
export const gamepadKeys = [
  'south',
  'east',
  'west',
  'north',
  'dpad_up',
  'dpad_down',
  'dpad_left',
  'dpad_right',
  'l1',
  'r1',
  'l2',
  'r2',
  'l3',
  'r3',
  'start',
  'select',
].map((key) => `gamepad_${key}`);

const device = (keys: readonly string[]) => ({
  anyOf: [
    { type: 'null' },
    { type: 'array', maxItems: 2, uniqueItems: true, items: { enum: keys } },
  ],
});
const volume = { type: 'number', minimum: 0, maximum: 1 };
const properties = {
  schema: { const: 'noveltea.runtime.user-settings' },
  schemaVersion: { const: 1 },
  uiScale: { type: 'number', exclusiveMinimum: 0 },
  textScale: { type: 'number', exclusiveMinimum: 0 },
  volumes: {
    type: 'object',
    additionalProperties: false,
    required: ['master', 'music', 'ambience', 'voice', 'sfx'],
    properties: { master: volume, music: volume, ambience: volume, voice: volume, sfx: volume },
  },
  textRevealSpeed: {
    anyOf: [{ type: 'number', minimum: 0.25, maximum: 4 }, { const: 'instant' }],
  },
  autoAdvanceDelayMs: { type: 'integer', minimum: 0, maximum: 10000 },
  autoWaitForVoice: { type: 'boolean' },
  syncTextToVoice: { type: 'boolean' },
  speechBlipVolume: volume,
  skipUnseen: { type: 'boolean' },
  skipAfterChoices: { type: 'boolean' },
  touchGesturesEnabled: { type: 'boolean' },
  textLocale: { type: 'string', minLength: 1 },
  voiceLocale: { anyOf: [{ type: 'string', minLength: 1 }, { type: 'null' }] },
  inputBindings: {
    type: 'object',
    propertyNames: { minLength: 1 },
    additionalProperties: {
      type: 'object',
      additionalProperties: false,
      properties: { keyboard: device(desktopKeys), gamepad: device(gamepadKeys) },
    },
  },
  subtitles: {
    type: 'object',
    additionalProperties: false,
    required: ['enabled', 'scale', 'backgroundOpacity', 'outline'],
    properties: {
      enabled: { type: 'boolean' },
      scale: { type: 'number', minimum: 0.5, maximum: 2.5 },
      backgroundOpacity: { type: 'number', minimum: 0, maximum: 1 },
      outline: { type: 'boolean' },
    },
  },
};

export const runtimeUserSettingsWireSchema = {
  $schema: 'https://json-schema.org/draft/2020-12/schema',
  title: 'NovelTea Runtime User Settings V1',
  type: 'object',
  additionalProperties: false,
  required: Object.keys(properties),
  properties,
};
