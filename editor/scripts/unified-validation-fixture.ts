import { mkdir, readFile, writeFile } from 'node:fs/promises';
import path from 'node:path';

export const fontMessageId = '25700000-0000-4000-8000-000000000002';
export const fontTranslationPath = `/localization/translations/fr/${fontMessageId}/text`;
export const fontTranslation = 'Lire la lettre';
// The bundled system font does not cover this CJK character.
export const missingGlyph = '珍';

/** Only used on disposable copies, before admitting a Project or taking hashes. */
export async function prepareUnifiedValidationFixture(root: string) {
  await writeFile(
    path.join(root, 'assets/images/black.png'),
    Buffer.from(
      'iVBORw0KGgoAAAANSUhEUgAAAAgAAAAICAIAAABLbSncAAAADElEQVR4nGNgGB4AAADIAAGtQHYiAAAAAElFTkSuQmCC',
      'base64',
    ),
  );
  const white = await readFile(path.join(root, 'records/assets/white.yaml'), 'utf8');
  await writeFile(path.join(root, 'records/assets/black.yaml'), white.replaceAll('white', 'black'));
  const localization = path.join(root, 'i18n/project.yaml');
  await writeFile(
    localization,
    (await readFile(localization, 'utf8')) +
      '  fr:\n    supported: true\n    parentLocale: null\n    fontStack: null\n',
  );
  const messages = path.join(root, 'i18n/messages.yaml');
  await writeFile(
    messages,
    (await readFile(messages, 'utf8')).replace(
      'messages: {}',
      `messages:\n  ${fontMessageId}:\n    kind: named\n    key: parity.read\n    source: Read the letter`,
    ),
  );
  await mkdir(path.join(root, 'i18n/locales'), { recursive: true });
  await writeFile(
    path.join(root, 'i18n/locales/fr.yaml'),
    `${fontMessageId}:\n  origin: ai\n  review: needs-review\n  sourceFingerprint: fnv1a:65a40d0410f846f876a25a3adf231834\n  text: ${fontTranslation}\n`,
  );
}
