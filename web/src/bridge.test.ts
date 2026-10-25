import { afterEach, describe, expect, it, vi } from "vitest";

afterEach(() => {
  vi.unstubAllGlobals();
  vi.resetModules();
});
describe("native request lifecycle", () => {
  it("serializes cancellation behind one in-flight poll and survives a failed request", async () => {
    let receive!: (event: { data: any }) => void;
    const postMessage = vi.fn();
    vi.stubGlobal("window", {
      chrome: {
        webview: {
          postMessage,
          addEventListener: (_event: string, handler: typeof receive) => {
            receive = handler;
          },
        },
      },
    });
    const { call } = await import("./bridge");
    const poll = call("previewPoll", { token: "test" });
    const cancel = call("previewCancel", { token: "test" });
    await Promise.resolve();
    expect(postMessage).toHaveBeenCalledTimes(1);
    receive({
      data: {
        id: postMessage.mock.calls[0][0].id,
        ok: false,
        error: "enrollment.expired",
      },
    });
    await expect(poll).rejects.toThrow("enrollment.expired");
    await Promise.resolve();
    expect(postMessage).toHaveBeenCalledTimes(2);
    expect(postMessage.mock.calls[1][0].action).toBe("previewCancel");
    receive({
      data: {
        id: postMessage.mock.calls[1][0].id,
        ok: true,
        data: { cancelled: true },
      },
    });
    await expect(cancel).resolves.toEqual({ cancelled: true });
  });
  it("dispatches session invalidation separately from RPC responses and unsubscribes", async () => {
    let receive!: (event: { data: any }) => void;
    vi.stubGlobal("window", {
      chrome: {
        webview: {
          postMessage: vi.fn(),
          addEventListener: (_event: string, handler: typeof receive) => {
            receive = handler;
          },
        },
      },
    });
    const { onSessionInvalidated } = await import("./bridge");
    const reset = vi.fn();
    const remove = onSessionInvalidated(reset);
    receive({ data: { event: "sessionInvalidated" } });
    expect(reset).toHaveBeenCalledTimes(1);
    remove();
    receive({ data: { event: "sessionInvalidated" } });
    expect(reset).toHaveBeenCalledTimes(1);
  });
});
