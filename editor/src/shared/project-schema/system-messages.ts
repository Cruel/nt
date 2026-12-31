export const SYSTEM_MESSAGE_ID_BASE = 0xffff0000;

export type SystemMessageArgumentType =
  | 'printable'
  | 'string'
  | 'number'
  | 'integer'
  | 'plural-number';

export type SystemMessageDefinition = {
  readonly id: number;
  readonly key: string;
  readonly arguments: Readonly<Record<string, SystemMessageArgumentType>>;
};

const definitions = [
  [0, 'noveltea.shell.game_menu'],
  [1, 'noveltea.shell.paused'],
  [2, 'noveltea.shell.resume'],
  [3, 'noveltea.shell.save'],
  [4, 'noveltea.shell.load'],
  [5, 'noveltea.shell.text_log'],
  [6, 'noveltea.shell.settings'],
  [7, 'noveltea.shell.title'],
  [8, 'noveltea.shell.quit'],
  [9, 'noveltea.shell.back'],
  [10, 'noveltea.shell.menu'],
  [11, 'noveltea.save.no_thumbnail'],
  [12, 'noveltea.settings.ui_scale'],
  [13, 'noveltea.settings.text_scale'],
  [14, 'noveltea.settings.minimum'],
  [15, 'noveltea.settings.default_scale'],
  [16, 'noveltea.settings.maximum'],
  [17, 'noveltea.text_log.history'],
  [18, 'noveltea.text_log.title'],
  [19, 'noveltea.text_log.empty'],
  [20, 'noveltea.confirmation.confirm'],
  [21, 'noveltea.confirmation.prompt'],
  [22, 'noveltea.confirmation.cancel'],
  [23, 'noveltea.verb_menu.actions'],
  [24, 'noveltea.common.close'],
  [25, 'noveltea.inventory.title'],
  [26, 'noveltea.command_builder.command'],
  [27, 'noveltea.game.nearby'],
  [28, 'noveltea.status.saved'],
  [29, 'noveltea.status.settings_updated'],
  [30, 'noveltea.confirmation.return_to_title'],
  [31, 'noveltea.confirmation.quit'],
  [32, 'noveltea.confirmation.load'],
  [33, 'noveltea.settings.language'],
  [34, 'noveltea.status.language_updated'],
  [35, 'noveltea.status.language_change_failed'],
  [36, 'noveltea.shell.licenses'],
  [37, 'noveltea.licenses.engine'],
  [38, 'noveltea.licenses.project'],
  [39, 'noveltea.licenses.empty'],
  [40, 'noveltea.licenses.engine_unavailable'],
  [41, 'noveltea.licenses.invalid'],
  [42, 'noveltea.licenses.scroll_up'],
  [43, 'noveltea.licenses.scroll_down'],
  [44, 'noveltea.text_log.jump'],
  [45, 'noveltea.shell.rollback'],
  [46, 'noveltea.shell.rollforward'],
  [47, 'noveltea.shell.quicksave'],
  [48, 'noveltea.shell.quickload'],
  [64, 'noveltea.settings.audio'],
  [65, 'noveltea.settings.volume_master'],
  [66, 'noveltea.settings.volume_music'],
  [67, 'noveltea.settings.volume_ambience'],
  [68, 'noveltea.settings.volume_voice'],
  [69, 'noveltea.settings.volume_sfx'],
  [70, 'noveltea.settings.playback'],
  [71, 'noveltea.settings.reveal_speed'],
  [72, 'noveltea.settings.instant'],
  [73, 'noveltea.settings.auto_delay'],
  [74, 'noveltea.settings.auto_wait_for_voice'],
  [75, 'noveltea.settings.skip_unseen'],
  [76, 'noveltea.settings.skip_after_choices'],
  [77, 'noveltea.settings.touch_gestures_enabled'],
  [78, 'noveltea.settings.on'],
  [79, 'noveltea.settings.off'],
  [80, 'noveltea.settings.voice_language'],
  [81, 'noveltea.settings.follow_text_language'],
  [82, 'noveltea.settings.input_bindings'],
  [83, 'noveltea.settings.keyboard'],
  [84, 'noveltea.settings.gamepad'],
  [85, 'noveltea.settings.capture_keyboard'],
  [86, 'noveltea.settings.capture_gamepad'],
  [87, 'noveltea.settings.reset_binding'],
  [88, 'noveltea.settings.reset_bindings'],
  [89, 'noveltea.vn.forward'],
  [90, 'noveltea.vn.log'],
  [91, 'noveltea.vn.auto'],
  [92, 'noveltea.vn.skip'],
  [93, 'noveltea.vn.hide'],
  [94, 'noveltea.vn.quicksave'],
  [95, 'noveltea.vn.quickload'],
  [96, 'noveltea.vn.seen'],
  [97, 'noveltea.vn.next'],
  [98, 'noveltea.settings.milliseconds'],
  [104, 'noveltea.settings.sync_text_to_voice'],
  [105, 'noveltea.settings.speech_blip_volume'],
] as const;

export const systemMessageDefinitions: readonly SystemMessageDefinition[] = Object.freeze(
  definitions.map(([offset, key]) =>
    Object.freeze({
      id: SYSTEM_MESSAGE_ID_BASE + offset,
      key,
      arguments: Object.freeze({}),
    }),
  ),
);

const definitionsByKey = new Map(
  systemMessageDefinitions.map((definition) => [definition.key, definition]),
);
const definitionsById = new Map(
  systemMessageDefinitions.map((definition) => [definition.id, definition]),
);

export function systemMessageDefinitionForKey(key: string): SystemMessageDefinition | null {
  return definitionsByKey.get(key) ?? null;
}

export function systemMessageDefinitionForId(id: number): SystemMessageDefinition | null {
  return definitionsById.get(id) ?? null;
}

export function isReservedSystemMessageKey(key: string): boolean {
  return key === 'noveltea' || key.startsWith('noveltea.');
}
