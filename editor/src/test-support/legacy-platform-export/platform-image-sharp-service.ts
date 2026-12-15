import sharp from 'sharp';
import {
  configureSharpImageInspection,
  inspectSharpImage,
} from '../../main/services/sharp-image-inspection-service';
import { configurePlatformImageService } from './platform-host-service';

export function configureSharpPlatformImageService(): void {
  configureSharpImageInspection();
  configurePlatformImageService({
    inspectImage: inspectSharpImage,
    async resizeImageToPng(request) {
      await sharp(request.sourcePath, { failOn: 'error' })
        .resize(request.size, request.size, { fit: 'contain' })
        .png()
        .toFile(request.outputPath);
    },
  });
}
