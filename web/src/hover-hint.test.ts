import { afterEach, describe, expect, it, vi } from "vitest";
import { useHoverHint } from "./hover-hint";
afterEach(() => vi.useRealTimers());
describe("hover-only help visibility", () => {
  it("does not open after the pointer leaves during the delay", () => {
    vi.useFakeTimers();
    const shown = vi.fn();
    const hint = useHoverHint(shown);
    hint.enter();
    vi.advanceTimersByTime(40);
    hint.leave();
    vi.runAllTimers();
    expect(hint.open.value).toBe(false);
    expect(shown).not.toHaveBeenCalled();
  });
  it("closes immediately on leave and cancels outstanding hover timers", () => {
    vi.useFakeTimers();
    const shown = vi.fn();
    const hint = useHoverHint(shown);
    hint.enter();
    vi.advanceTimersByTime(80);
    expect(hint.open.value).toBe(true);
    expect(shown).toHaveBeenCalledTimes(1);
    hint.leave();
    expect(hint.open.value).toBe(false);
    vi.runAllTimers();
    expect(hint.open.value).toBe(false);
  });
  it("can reopen after leaving without a persistent pinned state", () => {
    vi.useFakeTimers();
    const shown = vi.fn();
    const hint = useHoverHint(shown);
    hint.enter();
    vi.advanceTimersByTime(80);
    hint.leave();
    hint.enter();
    vi.advanceTimersByTime(80);
    expect(hint.open.value).toBe(true);
    expect(shown).toHaveBeenCalledTimes(2);
    hint.leave();
    expect(hint.open.value).toBe(false);
  });
});
