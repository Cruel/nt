import { describe, expect, it } from 'vite-plus/test';
import { compileNativeFixture, nativeIt, nativeMessageIds } from './native-compiler-fixture';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { compareMessagePatternCaseKeys } from '../../shared/project-schema/authoring-localization';

describe('authoring message lowering', () => {
  it('sorts selector cases by Unicode scalar value, independent of host locale', () => {
    const keys = ['a', 'other', 'A', '😀', '\uE000', 'Å', 'å'];
    expect(keys.sort(compareMessagePatternCaseKeys)).toEqual([
      'A',
      'a',
      'other',
      'Å',
      'å',
      '\uE000',
      '😀',
    ]);
  });
  nativeIt('recomputes Message IDs deterministically for each native input generation', () => {
    const project = createAuthoringProject({ id: 'message-cache', name: 'Message Cache' });
    const first = '018f4f8c-9b5d-7ae2-9b36-4c8af613f031';
    const second = '018f4f8c-9b5d-7ae2-9b36-4c8af613f032';
    project.localization.messages[first] = {
      kind: 'named',
      key: 'custom.first',
      source: 'First',
      context: 'Test',
    };
    const initial = nativeMessageIds(project);
    expect(nativeMessageIds(project)).toEqual(initial);
    project.localization.messages[second] = {
      kind: 'named',
      key: 'custom.second',
      source: 'Second',
      context: 'Test',
    };
    const changed = nativeMessageIds(project);
    expect(initial.has(second)).toBe(false);
    expect(changed.has(second)).toBe(true);
    expect(changed.has(first)).toBe(true);
    expect(nativeMessageIds(project)).toEqual(changed);
  });
  nativeIt('uses deterministic locale autonyms instead of host Intl display-name data', () => {
    const project = createAuthoringProject({ id: 'locale-lowering', name: 'Locale Lowering' });
    project.rooms.start = { id: 'start', label: 'Start', data: defaultRoomData('Start') };
    project.entrypoint = { kind: 'room', id: 'start' };
    project.localization.locales = {
      en: { supported: true, parentLocale: null, fontStack: null },
      es: { supported: true, parentLocale: null, fontStack: null },
      'qaa-x-private': {
        supported: true,
        parentLocale: null,
        fontStack: null,
        displayName: 'Private Locale',
      },
    };

    expect(
      compileNativeFixture(project).localization.locales.map(
        ({ locale, nativeName, displayName }) => ({
          locale,
          nativeName,
          displayName,
        }),
      ),
    ).toEqual([
      { locale: 'en', nativeName: 'English', displayName: 'English' },
      { locale: 'es', nativeName: 'español', displayName: 'español' },
      { locale: 'qaa-x-private', nativeName: 'qaa-x-private', displayName: 'Private Locale' },
    ]);
  });
});
