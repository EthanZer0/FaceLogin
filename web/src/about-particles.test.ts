import { afterEach, describe, expect, it, vi } from "vitest";
import { playAboutParticles } from "./about-particles";

function setup(reduced = false) {
  let now = 0;
  let sequence = 0;
  const frames = new Map<number, FrameRequestCallback>();
  const media = Object.assign(new EventTarget(), { matches: reduced });
  const page = Object.assign(new EventTarget(), { hidden: false });
  const colors = new Set<string>();
  const context = {
    resetTransform: vi.fn(),
    clearRect: vi.fn(),
    setTransform: vi.fn(),
    save: vi.fn(),
    restore: vi.fn(),
    translate: vi.fn(),
    rotate: vi.fn(),
    fillStyle: "",
    fillRect: vi.fn(() => {
      colors.add(context.fillStyle);
    }),
  };
  const canvas = {
    width: 0,
    height: 0,
    clientWidth: 340,
    clientHeight: 280,
    getContext: () => context,
  };
  vi.stubGlobal("matchMedia", () => media);
  vi.stubGlobal("document", page);
  vi.stubGlobal("devicePixelRatio", 2);
  vi.stubGlobal("performance", { now: () => now });
  vi.stubGlobal("requestAnimationFrame", (callback: FrameRequestCallback) => {
    frames.set(++sequence, callback);
    return sequence;
  });
  vi.stubGlobal("cancelAnimationFrame", (id: number) => frames.delete(id));

  const stop = playAboutParticles(canvas as unknown as HTMLCanvasElement)!;
  function advance(time: number) {
    now = time;
    const pending = [...frames.values()];
    frames.clear();
    colors.clear();
    context.fillRect.mockClear();
    pending.forEach((callback) => callback(now));
  }
  return { canvas, context, colors, frames, media, page, stop, advance };
}

afterEach(() => vi.unstubAllGlobals());

describe("About particles", () => {
  it("keeps emitting after the old timeout while keeping particle counts bounded", () => {
    const { advance, canvas, colors, context, frames, stop } = setup();
    advance(200);
    expect(colors).toContain("#e8710a");
    expect(colors).toContain("#3b82c4");
    expect(canvas.width).toBe(680);
    expect(canvas.height).toBe(560);
    let peak = 0;
    for (let time = 300; time <= 30_000; time += 50) {
      advance(time);
      peak = Math.max(peak, context.fillRect.mock.calls.length);
    }
    expect(context.fillRect).toHaveBeenCalled();
    expect(peak).toBeLessThanOrEqual(51);
    expect(frames.size).toBe(1);

    const clears = context.clearRect.mock.calls.length;
    stop();
    expect(frames.size).toBe(0);
    expect(context.clearRect).toHaveBeenCalledTimes(clears);
  });

  it("responds to visibility and motion preferences until disposed", () => {
    const { advance, context, frames, media, page, stop } = setup(true);
    expect(frames.size).toBe(0);
    media.matches = false;
    media.dispatchEvent(new Event("change"));
    expect(frames.size).toBe(1);
    advance(200);
    expect(context.fillRect).toHaveBeenCalled();

    page.hidden = true;
    page.dispatchEvent(new Event("visibilitychange"));
    expect(frames.size).toBe(0);
    advance(10_000);
    page.hidden = false;
    page.dispatchEvent(new Event("visibilitychange"));
    advance(10_200);
    expect(context.fillRect).toHaveBeenCalledTimes(6);

    media.matches = true;
    media.dispatchEvent(new Event("change"));
    expect(frames.size).toBe(0);
    stop();
    media.matches = false;
    media.dispatchEvent(new Event("change"));
    expect(frames.size).toBe(0);
  });
});
