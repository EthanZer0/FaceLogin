export class LatestImageRenderer<T> {
  private epoch = 0;
  private busy = false;
  private cancellation = new AbortController();
  private pending: { url: string; metadata: T } | null = null;
  constructor(
    private decode: (url: string, signal: AbortSignal) => Promise<void>,
    private present: (url: string, metadata: T) => void,
    private failed: (reason: unknown) => void = () => {},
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
      } catch (reason) {
        if (epoch === this.epoch && !this.cancellation.signal.aborted)
          this.failed(reason);
      }
    }
    if (epoch === this.epoch) this.busy = false;
  }
}
export function decodePreviewImage(
  url: string,
  signal: AbortSignal,
  createImage: () => HTMLImageElement = () => new Image(),
): Promise<void> {
  return new Promise<void>((resolve, reject) => {
    if (signal.aborted) {
      reject(new Error("preview.cancelled"));
      return;
    }
    const loader = createImage();
    const cleanup = () => {
      loader.onload = loader.onerror = null;
      signal.removeEventListener("abort", cancel);
    };
    const cancel = () => {
      cleanup();
      loader.src = "";
      reject(new Error("preview.cancelled"));
    };
    signal.addEventListener("abort", cancel, { once: true });
    loader.onload = () => {
      cleanup();
      resolve();
    };
    loader.onerror = () => {
      cleanup();
      reject(new Error("camera.previewDecodeFailed"));
    };
    loader.src = url;
  });
}
export function previewPrimaryAction(state: string, hasImage: boolean, decodeFailed: boolean) {
  if (state === "capturing") return "capturing";
  if (decodeFailed || state === "failed" || state === "cancelled") return "retry";
  if (state === "preparing" || (state === "preview" && !hasImage)) return "opening";
  return state === "preview" ? "capture" : "open";
}
export function previewPlaceholderKey(state: string, error: boolean) {
  if (error) return "camera.previewDecodeFailed";
  if (["preparing", "preview", "capturing", "ready"].includes(state))
    return "ui.previewLoading";
  return state === "failed" ? "ui.previewFailed" : "ui.previewOff";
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
