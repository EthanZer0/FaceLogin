import { describe, it, expect } from "vitest";
import { nextEnabled, matchChoice, placePopup } from "./controls";
const options = [
  { value: "a", label: "Alpha" },
  { value: "b", label: "Beta", disabled: true },
  { value: "c", label: "Camera" },
  { value: "d", label: "한국어" },
];
describe("selection keyboard navigation", () => {
  it("skips disabled choices, wraps and handles empty lists", () => {
    expect(nextEnabled(options, 0, 1)).toBe(2);
    expect(nextEnabled(options, 0, -1)).toBe(3);
    expect(nextEnabled(options, -1, 1)).toBe(0);
    expect(nextEnabled([], 0, 1)).toBe(-1);
    expect(
      nextEnabled([{ value: 1, label: "off", disabled: true }], 0, 1),
    ).toBe(-1);
  });
  it("matches case-insensitive prefixes and Unicode without selecting disabled entries", () => {
    expect(matchChoice(options, "ca", 0)).toBe(2);
    expect(matchChoice(options, "AL", 2)).toBe(0);
    expect(matchChoice(options, "한국", 0)).toBe(3);
    expect(matchChoice(options, "be", 0)).toBe(-1);
    expect(matchChoice([], "x", -1)).toBe(-1);
  });
});
describe("popup geometry", () => {
  it("opens above and clamps horizontally near bottom/right edges", () => {
    const r = placePopup(
      { left: 570, right: 600, top: 300, bottom: 330, width: 30 },
      220,
      200,
      { width: 600, height: 360 },
    );
    expect(r.left + r.width).toBeLessThanOrEqual(592);
    expect(r.top + r.maxHeight).toBeLessThanOrEqual(294);
    expect(r.top).toBeGreaterThanOrEqual(8);
  });
  it("bounds large content and wide anchors inside a small viewport", () => {
    const r = placePopup(
      { left: -10, right: 50, top: 10, bottom: 40, width: 60 },
      900,
      800,
      { width: 600, height: 360 },
    );
    expect(r).toEqual({ left: 8, top: 46, width: 584, maxHeight: 306 });
  });
});

it("keeps a popup inside the viewport if its anchor has scrolled outside", () => {
  for (const top of [-400, 800]) {
    const result = placePopup(
      { left: 30, right: 50, top, bottom: top + 20, width: 20 },
      200,
      800,
      { width: 600, height: 360 },
    );
    expect(result.top).toBeGreaterThanOrEqual(8);
    expect(result.top + result.maxHeight).toBeLessThanOrEqual(352);
  }
});
