import { describe, expect, it } from "vitest";
import { PreviewOverlay, type OverlayPacket } from "./preview-overlay";
const packet = (id = 1, extra: Partial<OverlayPacket> = {}): OverlayPacket => ({
  overlayFrameId: id,
  overlayAgeMs: 80,
  overlayIntervalMs: 160,
  overlayAnalysisMs: 60,
  overlayWidth: 640,
  overlayHeight: 480,
  boxes: [[100, 100, 100, 100]],
  landmarks: [[120, 120]],
  ...extra,
});
const sample = (o: PreviewOverlay, now: number, id = 100) =>
  o.sample(now, id, 640, 480);
describe("preview display tracking", () => {
  it("keeps markers continuous between slow analyses and expires without a new result", () => {
    const o = new PreviewOverlay();
    o.update(
      packet(1, {
        overlayAgeMs: 450,
        overlayAnalysisMs: 450,
        overlayIntervalMs: 450,
      }),
      0,
    );
    expect(sample(o, 420).boxes).toHaveLength(1);
    o.update(
      packet(2, {
        overlayAgeMs: 450,
        overlayAnalysisMs: 450,
        overlayIntervalMs: 450,
      }),
      450,
    );
    expect(sample(o, 860).boxes).toHaveLength(1);
    expect(sample(o, 1250).boxes).toHaveLength(0);
  });
  it("does not renew lifetime for duplicated or out-of-order results", () => {
    const o = new PreviewOverlay();
    o.update(packet(2), 0);
    o.update(packet(2), 300);
    o.update(packet(1), 320);
    expect(sample(o, 371).boxes).toHaveLength(0);
  });
  it("budgets the first slow result before a cadence history exists", () => {
    const o = new PreviewOverlay();
    o.update(packet(1, { overlayAgeMs: 450, overlayAnalysisMs: 450 }), 0);
    expect(sample(o, 500).boxes).toHaveLength(1);
    expect(o.slow).toBe(false);
    o.update(packet(2, { overlayAgeMs: 1000, overlayAnalysisMs: 1000 }), 550);
    expect(o.slow).toBe(true);
    expect(sample(o, 800).boxes).toEqual([]);
  });
  it("briefly tolerates a miss but clears consecutive misses", () => {
    const o = new PreviewOverlay();
    o.update(packet(), 0);
    o.update(packet(2, { boxes: [], landmarks: [] }), 100);
    expect(sample(o, 110).boxes).toHaveLength(1);
    o.update(packet(3, { boxes: [] }), 150);
    expect(sample(o, 151).boxes).toHaveLength(0);
  });
  it("never extends the old deadline with a miss", () => {
    const o = new PreviewOverlay();
    o.update(packet(), 0);
    o.update(packet(2, { boxes: [] }), 360);
    expect(sample(o, 371).boxes).toHaveLength(0);
  });
  it("smooths small motion without changing analysis data and snaps to another target", () => {
    const o = new PreviewOverlay();
    o.update(packet(), 0);
    sample(o, 10);
    const input = packet(2, { boxes: [[110, 100, 100, 100]] });
    o.update(input, 50);
    const x = sample(o, 50).boxes[0][0];
    expect(x).toBeGreaterThan(100);
    expect(x).toBeLessThan(110);
    expect(input.boxes![0][0]).toBe(110);
    o.update(packet(3, { boxes: [[400, 100, 100, 100]] }), 80);
    expect(sample(o, 81).boxes[0][0]).toBe(400);
  });
  it("clears single-person points on multiple faces and resets on camera generation", () => {
    const o = new PreviewOverlay();
    o.update(packet(), 0);
    o.update(
      packet(2, {
        boxes: [
          [100, 100, 100, 100],
          [400, 100, 100, 100],
        ],
      }),
      100,
    );
    expect(sample(o, 110).boxes).toHaveLength(2);
    expect(sample(o, 110).landmarks).toEqual([]);
    o.reset();
    expect(sample(o, 120).boxes).toEqual([]);
    o.update(packet(), 130);
    expect(sample(o, 140).boxes).toHaveLength(1);
  });
  it("does not map a future analysis or another resolution onto the displayed image", () => {
    const o = new PreviewOverlay();
    o.update(packet(10), 0);
    expect(sample(o, 10, 9).boxes).toEqual([]);
    expect(o.sample(10, 10, 480, 640).boxes).toEqual([]);
    expect(sample(o, 20, 10).boxes).toHaveLength(1);
  });
  it("rejects stale, invalid and unsustainably late results rather than flashing", () => {
    for (const age of [1300, NaN, -1, 1000]) {
      const o = new PreviewOverlay();
      o.update(
        packet(1, {
          overlayAgeMs: age,
          overlayAnalysisMs: 1000,
          overlayIntervalMs: 1000,
        }),
        0,
      );
      expect(sample(o, 1).boxes).toEqual([]);
    }
  });
  it("does not retain geometry across a resolution change or an expired track", () => {
    const o = new PreviewOverlay();
    o.update(packet(), 0);
    o.update(
      packet(2, { overlayWidth: 480, overlayHeight: 640, boxes: [] }),
      100,
    );
    expect(o.sample(101, 2, 480, 640).boxes).toEqual([]);
    o.update(packet(3, { boxes: [[110, 100, 100, 100]] }), 600);
    expect(sample(o, 601).boxes[0][0]).toBe(110);
  });
});
