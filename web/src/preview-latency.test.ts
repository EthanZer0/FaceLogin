import { describe, expect, it } from "vitest";
import { PreviewLatency } from "./preview-latency";
describe("bounded local preview timing", () => {
  it("separates queue, round trip, native stages and first presentation submission", () => {
    const t = new PreviewLatency();
    t.receive(
      {
        overlayFrameId: 1,
        overlayAgeMs: 260,
        overlayCaptureWaitMs: 10,
        overlayAnalysisMs: 220,
        overlaySendWaitMs: 8,
        overlayTransportMs: 2,
        overlayBrokerWaitMs: 20,
        password: "not-a-metric",
      },
      100,
      150,
      170,
    );
    t.present(0, 180);
    t.present(2, 181);
    t.present(1, 186);
    t.present(1, 200);
    expect(t.summary()).toMatchObject({
      previewQueueP50Ms: 50,
      previewRoundTripP50Ms: 20,
      overlayInferenceP50Ms: 220,
      analysisSendWaitP50Ms: 8,
      overlayPresentWaitP50Ms: 16,
      overlayAgeUpperP50Ms: 296,
    });
    expect(JSON.stringify(t.summary())).not.toContain("password");
  });
  it("does not count repeated or out-of-order analysis and resets camera generations", () => {
    const t = new PreviewLatency();
    t.receive({ overlayFrameId: 2, overlayAgeMs: 10 }, 0, 0, 10);
    t.receive({ overlayFrameId: 2, overlayAgeMs: 300 }, 100, 200, 300);
    t.receive({ overlayFrameId: 1, overlayAgeMs: 300 }, 100, 200, 300);
    t.present(2, 20);
    expect(t.summary().overlayAgeUpperP50Ms).toBe(30);
    t.reset();
    expect(t.summary()).toEqual({});
    t.receive({ overlayFrameId: 1, overlayAgeMs: 10 }, 0, 0, 1);
    t.present(1, 2);
    expect(t.summary().overlayAgeUpperP50Ms).toBe(12);
  });
  it("bounds samples and ignores non-finite, negative and oversized durations", () => {
    const t = new PreviewLatency();
    for (let id = 1; id <= 200; id++)
      t.receive(
        {
          overlayFrameId: id,
          overlayAgeMs: 10,
          overlayAnalysisMs: id,
          overlaySendWaitMs: -1,
          overlayTransportMs: Infinity,
          overlayCaptureWaitMs: 60001,
        },
        0,
        0,
        1,
      );
    const stats = t.summary();
    expect(stats.overlayInferenceP50Ms).toBe(136);
    expect(stats).not.toHaveProperty("analysisSendWaitP50Ms");
    expect(stats).not.toHaveProperty("analysisTransportP50Ms");
    expect(stats).not.toHaveProperty("captureToAnalysisP50Ms");
  });
});
