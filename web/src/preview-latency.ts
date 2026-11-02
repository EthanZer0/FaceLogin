// Bounded, image-free aggregate measurements. Browser/native clock values are never subtracted.
export class PreviewLatency {
  private values = new Map<string, number[]>();
  private id = 0;
  private frameId = 0;
  private pending: { id: number; received: number; ageUpper: number } | null =
    null;
  reset() {
    this.values.clear();
    this.id = 0;
    this.frameId = 0;
    this.pending = null;
  }
  private add(key: string, value: number) {
    if (!Number.isFinite(value) || value < 0 || value > 60000) return;
    const list = this.values.get(key) || [];
    list.push(value);
    if (list.length > 128) list.shift();
    this.values.set(key, list);
  }
  frame(packet: Record<string, any>, roundTrip: number) {
    if (!packet.frameId || packet.frameId <= this.frameId) return;
    this.frameId = packet.frameId;
    this.add("previewImageAge", Number(packet.imageAgeMs) + roundTrip);
    if (packet.tracking?.ready) {
      this.add("trackingProcess", Number(packet.tracking.processingMs));
      if (packet.tracking.valid)
        this.add(
          "trackingSourceAge",
          Number(packet.tracking.sourceAgeMs) + roundTrip,
        );
    }
  }
  receive(
    packet: Record<string, any>,
    start: number,
    dispatched: number,
    received: number,
  ) {
    const id = Number(packet.overlayFrameId || 0);
    if (!Number.isSafeInteger(id) || id <= this.id) return;
    this.id = id;
    this.add("previewQueue", dispatched - start);
    this.add("previewRoundTrip", received - dispatched);
    const stages = {
      overlayCaptureWaitMs: "captureToAnalysis",
      overlayFreshWaitMs: "freshFrameWait",
      overlayAnalysisMs: "overlayInference",
      overlaySendWaitMs: "analysisSendWait",
      overlayTransportMs: "analysisTransport",
      overlayBrokerWaitMs: "brokerToPoll",
    };
    for (const [field, key] of Object.entries(stages))
      this.add(key, Number(packet[field]));
    const internal = packet.overlayAnalysisTimings;
    if (internal && ["preview", "capture"].includes(internal.mode)) {
      for (const stage of [
        "detectPreprocess",
        "detectSetup",
        "detectInference",
        "detectDecode",
        "detectNms",
        "alignment",
        "quality",
        "recognition",
        "liveness",
        "other",
        "total",
      ]) {
        if (typeof internal[stage] === "number")
          this.add(
            internal.mode + stage[0].toUpperCase() + stage.slice(1),
            internal[stage],
          );
      }
    }
    this.pending = {
      id,
      received,
      ageUpper: Number(packet.overlayAgeMs) + received - dispatched,
    };
  }
  present(id: number, now: number) {
    if (!id || id !== this.pending?.id) return;
    const wait = now - this.pending.received;
    this.add("overlayPresentWait", wait);
    // Includes the full RPC round trip, so this is an upper estimate, not measured sensor latency.
    this.add("overlayAgeUpper", this.pending.ageUpper + wait);
    this.pending = null;
  }
  summary(): Record<string, number> {
    const result: Record<string, number> = {};
    for (const [key, samples] of this.values) {
      const sorted = [...samples].sort((a, b) => a - b);
      result[`${key}Samples`] = sorted.length;
      for (const p of [50, 95])
        result[`${key}P${p}Ms`] =
          sorted[Math.floor(((sorted.length - 1) * p) / 100)];
    }
    return result;
  }
}
