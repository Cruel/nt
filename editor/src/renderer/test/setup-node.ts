import { beforeEach } from 'vite-plus/test';
import { DEFAULT_EDITOR_LANGUAGE, editorI18n, initEditorI18n } from '@/i18n';
import { configureSharpPlatformImageService } from '../../test-support/legacy-platform-export/platform-image-sharp-service';

configureSharpPlatformImageService();
await initEditorI18n({ language: DEFAULT_EDITOR_LANGUAGE });

beforeEach(() => {
  void editorI18n.changeLanguage(DEFAULT_EDITOR_LANGUAGE);
});
