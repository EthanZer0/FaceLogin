import { describe, expect, it } from "vitest";
import { PreviewLatency } from "./preview-latency";
describe("bounded local preview timing", () => {
  it("counts tracking work once per image without counting it as detector inference", () => {
    const t = new PreviewLatency();
    const frame = {
      frameId: 7,
      imageAgeMs: 20,
      tracking: {
        ready: true,
        valid: true,
        processingMs: 1.5,
        sourceAgeMs: 230,
      },
    };
    t.frame(frame, 2);
    t.frame(frame, 2);
    expect(t.summary()).toMatchObject({
      trackingProcessSamples: 1,
      trackingProcessP50Ms: 1.5,
      previewImageAgeP50Ms: 22,
      trackingSourceAgeP50Ms: 232,
    });
    expect(t.summary()).not.toHaveProperty("overlayInferenceSamples");
    t.reset();
    t.frame({ ...frame, frameId: 1 }, 1);
    expect(t.summary().trackingProcessSamples).toBe(1);
  });
  it("keeps preview and capture stages separate and omits skipped stages", () => {
    const t = new PreviewLatency();
    t.receive(
      {
        overlayFrameId: 1,
        overlayAgeMs: 220,
        overlayAnalysisTimings: {
          mode: "preview",
          detectPreprocess: 2.25,
          detectInference: 210.5,
          total: 215,
          password: "private",
        },
      },
      0,
      0,
      1,
    );
    t.receive(
      {
        overlayFrameId: 2,
        overlayAgeMs: 500,
        overlayAnalysisTimings: {
          mode: "capture",
          detectInference: 211,
          recognition: 180,
          total: 400,
        },
      },
      10,
      10,
      11,
    );
    t.receive(
      {
        overlayFrameId: 3,
        overlayAgeMs: 500,
        overlayAnalysisTimings: {
          mode: "unknown",
          detectInference: 999,
        },
      },
      20,
      20,
      21,
    );
    const summary = t.summary();
    expect(summary.previewDetectInferenceP50Ms).toBe(210.5);
    expect(summary.captureDetectInferenceP50Ms).toBe(211);
    expect(summary.captureRecognitionSamples).toBe(1);
    expect(summary).not.toHaveProperty("previewRecognitionSamples");
    expect(JSON.stringify(summary)).not.toContain("password");
    expect(JSON.stringify(summary)).not.toContain("unknown");
  });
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
