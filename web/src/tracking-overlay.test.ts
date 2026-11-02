import { describe, expect, it } from "vitest";
import { trackingOverlay } from "./tracking-overlay";
const packet = () => ({
  ready: true,
  valid: true,
  frameId: 7,
  analysisFrameId: 1,
  width: 640,
  height: 480,
  sourceAgeMs: 250,
  boxes: [[120, 100, 100, 100]],
  landmarks: [
    [1, 2],
    [3, 4],
    [5, 6],
    [7, 8],
    [9, 10],
  ],
});
describe("frame-bound display tracking", () => {
  it("presents native coordinates directly without another smoothing delay", () => {
    expect(trackingOverlay(packet(), 10, 26, 7, 640, 480)?.boxes[0][0]).toBe(
      120,
    );
  });
  it("clears stale, failed, future-frame and dimension-mismatched tracking", () => {
    for (const p of [
      { ...packet(), valid: false },
      { ...packet(), sourceAgeMs: 1190 },
      { ...packet(), analysisFrameId: 8 },
      { ...packet(), width: 480 },
      { ...packet(), landmarks: [] },
    ])
      expect(trackingOverlay(p, 10, 26, 7, 640, 480)?.boxes).toEqual([]);
    expect(trackingOverlay(packet(), 10, 26, 6, 640, 480)?.boxes).toEqual([]);
  });
  it("keeps the legacy fallback only until tracking has a detector result", () => {
    expect(trackingOverlay(undefined, 10, 26, 7, 640, 480)).toBeUndefined();
    expect(
      trackingOverlay({ ...packet(), ready: false }, 10, 26, 7, 640, 480),
    ).toBeUndefined();
    expect(
      trackingOverlay({ ...packet(), valid: false }, 10, 26, 7, 640, 480)
        ?.boxes,
    ).toEqual([]);
  });
});
