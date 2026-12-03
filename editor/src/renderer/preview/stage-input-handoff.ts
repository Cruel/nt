import type { StageViewportEditConfig, StageViewportInput } from '../../shared/preview-protocol';

type Down = Extract<StageViewportInput, { kind: 'down' | 'move' | 'up' }>;

/** At most one subsequent gesture is held while the previous release is
 * published. Never replay against an unrelated or rejected revision. */
export class StageInputHandoff {
  private waiting: StageViewportEditConfig | null = null;
  private dragId: string | null = null;
  private down: Down | null = null;
  private move: Down | null = null;
  private up: Down | null = null;

  wait(configuration: StageViewportEditConfig, dragId: string): void {
    this.clear();
    this.waiting = configuration;
    this.dragId = dragId;
  }

  clear(): void {
    this.waiting = this.down = this.move = this.up = null;
    this.dragId = null;
  }

  discard(configurationId: string, dragId: string): void {
    if (this.waiting?.configurationId === configurationId && this.dragId === dragId) this.clear();
  }

  hold(input: StageViewportInput): boolean {
    if (
      !this.waiting ||
      input.configurationId !== this.waiting.configurationId ||
      input.routeId !== this.waiting.routeId
    )
      return false;
    if (input.kind === 'cancel') {
      this.down = this.move = this.up = null;
      return true;
    }
    if (input.kind === 'down' && !this.down) this.down = input;
    else if (
      this.down &&
      !this.up &&
      (input.kind === 'move' || input.kind === 'up') &&
      input.pointerId === this.down.pointerId
    ) {
      if (input.kind === 'move') this.move = input;
      else this.up = input;
    }
    return true;
  }

  resume(configuration: StageViewportEditConfig | null, allowed: boolean): StageViewportInput[] {
    const old = this.waiting;
    const inputs =
      allowed &&
      configuration &&
      old &&
      old.routeId === configuration.routeId &&
      old.projectInstanceId === configuration.projectInstanceId &&
      old.recordId === configuration.recordId &&
      old.tool === configuration.tool &&
      old.axis === configuration.axis
        ? [this.down, this.move, this.up].flatMap((input) =>
            input ? [{ ...input, configurationId: configuration.configurationId }] : [],
          )
        : [];
    this.clear();
    return inputs;
  }
}
