import { afterEach, describe, expect, it, vi } from "vitest";
import { ref, computed } from "vue";
import { useAutoDismiss } from "./auto-dismiss";
afterEach(() => vi.useRealTimers());
function setup() {
  vi.useFakeTimers();
  const message = ref(""),
    error = ref(false);
  const dismiss = vi.fn(() => {
    message.value = "";
  });
  const state = useAutoDismiss(
    computed(() => message.value),
    computed(() => error.value),
    dismiss,
  );
  return { message, error, dismiss, state };
}
describe("transient notifications", () => {
  it("automatically dismisses success after four seconds", () => {
    const x = setup();
    x.message.value = "Saved";
    vi.advanceTimersByTime(3999);
    expect(x.dismiss).not.toHaveBeenCalled();
    vi.advanceTimersByTime(1);
    expect(x.message.value).toBe("");
    x.state.dispose();
  });
  it("gives errors eight seconds and restarts when replaced", () => {
    const x = setup();
    x.message.value = "Saved";
    vi.advanceTimersByTime(3000);
    x.error.value = true;
    x.message.value = "Failed";
    vi.advanceTimersByTime(7999);
    expect(x.dismiss).not.toHaveBeenCalled();
    vi.advanceTimersByTime(1);
    expect(x.dismiss).toHaveBeenCalledTimes(1);
    x.state.dispose();
  });
  it("pauses on hover and resumes remaining time on leave", () => {
    const x = setup();
    x.message.value = "Saved";
    vi.advanceTimersByTime(1000);
    x.state.setHovered(true);
    vi.advanceTimersByTime(20000);
    expect(x.dismiss).not.toHaveBeenCalled();
    x.state.setHovered(false);
    vi.advanceTimersByTime(3000);
    expect(x.message.value).toBe("");
    x.state.dispose();
  });
  it("cleans up pending timers and does not retain hover after manual dismissal", () => {
    const x = setup();
    x.message.value = "First";
    x.state.setHovered(true);
    x.message.value = "";
    x.message.value = "Next";
    vi.advanceTimersByTime(4000);
    expect(x.dismiss).toHaveBeenCalledTimes(1);
    x.message.value = "Final";
    x.state.dispose();
    vi.runAllTimers();
    expect(x.dismiss).toHaveBeenCalledTimes(1);
  });
});
