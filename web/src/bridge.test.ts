import { afterEach, describe, expect, it, vi } from "vitest";

afterEach(() => {
  vi.useRealTimers();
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
    const dispatched = vi.fn();
    const cancel = call("previewCancel", { token: "test" }, dispatched);
    await Promise.resolve();
    expect(postMessage).toHaveBeenCalledTimes(1);
    expect(dispatched).not.toHaveBeenCalled();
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
    expect(dispatched).toHaveBeenCalledTimes(1);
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
  it("loads a diagnostic snapshot while a foreground request is still in flight", async () => {
    let receive!: (event: { data: unknown }) => void;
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
    const { call, diagnosticsSnapshot } = await import("./bridge");
    const foreground = call("previewPoll", { token: "test" });
    await Promise.resolve();
    const snapshot = diagnosticsSnapshot();
    expect(postMessage.mock.calls.map(([request]) => request.action)).toEqual([
      "previewPoll",
      "diagnosticsSnapshot",
    ]);
    const [pollRequest, snapshotRequest] = postMessage.mock.calls.map(
      ([request]) => request,
    );
    receive({
      data: { id: snapshotRequest.id, ok: true, data: { diagnostic: {} } },
    });
    await expect(snapshot).resolves.toEqual({ diagnostic: {} });
    receive({
      data: { id: pollRequest.id, ok: true, data: { phase: "preview" } },
    });
    await expect(foreground).resolves.toEqual({ phase: "preview" });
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
  it("keeps deployment pending past the normal RPC timeout and accepts the helper result", async () => {
    vi.useFakeTimers();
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
    let settled = false;
    const result = call("deploy", { confirmed: true }).then((value) => {
      settled = true;
      return value;
    });
    await Promise.resolve();
    await vi.advanceTimersByTimeAsync(45001);
    expect(settled).toBe(false);
    const request = postMessage.mock.calls[0][0];
    expect(request.body).toEqual({ confirmed: true });
    receive({ data: { id: request.id, ok: true, data: { deployed: true } } });
    await expect(result).resolves.toEqual({ deployed: true });
  });
});
