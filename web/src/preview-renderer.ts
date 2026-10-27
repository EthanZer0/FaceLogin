export class LatestImageRenderer<T> {
  private epoch = 0;
  private busy = false;
  private cancellation = new AbortController();
  private pending: { url: string; metadata: T } | null = null;
  constructor(
    private decode: (url: string, signal: AbortSignal) => Promise<void>,
    private present: (url: string, metadata: T) => void,
  ) {}
  push(url: string, metadata: T) {
    this.pending = { url, metadata };
    if (!this.busy) void this.drain(this.epoch);
  }
  reset() {
    this.cancellation.abort();
    this.cancellation = new AbortController();
    ++this.epoch;
    this.busy = false;
    this.pending = null;
  }
  private async drain(epoch: number) {
    this.busy = true;
    while (epoch === this.epoch && this.pending) {
      const next = this.pending;
      this.pending = null;
      try {
        await this.decode(next.url, this.cancellation.signal);
        if (epoch === this.epoch) this.present(next.url, next.metadata);
      } catch {}
    }
    if (epoch === this.epoch) this.busy = false;
  }
}
export function overlayRemaining(age: number, received: number, now: number) {
  return Math.max(0, 350 - age - Math.max(0, now - received));
}
export function previewPollDelay(start: number, now: number) {
  return Math.max(0, 40 - (now - start));
}

// Compatibility for an older Broker during staged upgrades. Current sessions use compact strings.
export function legacyJpegUrl(bytes: number[]): string | undefined {
  if (
    !Array.isArray(bytes) ||
    !bytes.length ||
    bytes.length > 150000 ||
    bytes.some((value) => !Number.isInteger(value) || value < 0 || value > 255)
  )
    return;
  let binary = "";
  for (let at = 0; at < bytes.length; at += 8192)
    binary += String.fromCharCode(...bytes.slice(at, at + 8192));
  return "data:image/jpeg;base64," + btoa(binary);
}
