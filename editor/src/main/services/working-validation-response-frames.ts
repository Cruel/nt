import { Buffer } from 'node:buffer';

/** Reassemble a logical response once, regardless of pipe and frame boundaries. */
export class WorkingValidationResponseFrames {
  private readonly header = Buffer.allocUnsafe(4);
  private headerBytes = 0;
  private frame: Buffer | null = null;
  private frameBytes = 0;
  private more = false;
  private parts: Buffer[] = [];
  private bytes = 0;

  private readonly maxFrameBytes: number;

  constructor(maxFrameBytes: number) {
    this.maxFrameBytes = maxFrameBytes;
  }

  *push(chunk: Buffer): Generator<{ payload: Buffer; bytes: number }> {
    let offset = 0;
    while (offset < chunk.length) {
      if (!this.frame) {
        const copied = Math.min(4 - this.headerBytes, chunk.length - offset);
        chunk.copy(this.header, this.headerBytes, offset, offset + copied);
        this.headerBytes += copied;
        offset += copied;
        if (this.headerBytes !== 4) continue;
        const word = this.header.readUInt32BE();
        this.more = Boolean(word & 0x80000000);
        const size = word & 0x7fffffff;
        if (size > this.maxFrameBytes)
          throw Object.assign(
            new Error('Working validation response frame exceeds the protocol size limit.'),
            { code: 'editor.native-validation.payload-too-large' },
          );
        if (!size) throw new Error('Invalid working validation response frame size.');
        this.frame = Buffer.allocUnsafe(size);
        this.frameBytes = 0;
        this.headerBytes = 0;
      }
      const copied = Math.min(this.frame.length - this.frameBytes, chunk.length - offset);
      chunk.copy(this.frame, this.frameBytes, offset, offset + copied);
      this.frameBytes += copied;
      offset += copied;
      if (this.frameBytes !== this.frame.length) continue;
      this.parts.push(this.frame);
      this.bytes += this.frame.length + 4;
      this.frame = null;
      if (this.more) continue;
      const payload = this.parts.length === 1 ? this.parts[0]! : Buffer.concat(this.parts);
      const bytes = this.bytes;
      this.parts = [];
      this.bytes = 0;
      yield { payload, bytes };
    }
  }

  finish(): void {
    if (this.headerBytes || this.frame || this.parts.length)
      throw new Error('Incomplete working validation response.');
  }
}
