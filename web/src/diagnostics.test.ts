import { afterEach, describe, expect, it, vi } from "vitest";
import { diagnosticRefresh, groupEvents, describeEvent } from "./diagnostics";
import { languages, translate } from "./i18n";

afterEach(() => vi.useRealTimers());

describe("session timing diagnostics", () => {
  it("localizes each invalidation cause without exposing raw reason codes", () => {
    for (const reason of [
      "invalidSession",
      "activeConsoleChanged",
      "epochChanged",
      "ownerQueryFailed",
      "ownerChanged",
      "candidateOwnerMismatch",
    ]) {
      const event = describeEvent({ event: "auth.contextInvalidated", reason });
      expect(event.severity).toBe("error");
      expect(event.reason).toBe("diag.context." + reason);
      for (const locale of Object.keys(languages)) {
        expect(translate(locale, event.reason!)).not.toBe(event.reason);
        expect(translate(locale, event.title)).not.toBe(event.title);
      }
    }
  });
  it("gives informational lifecycle events localized titles", () => {
    for (const name of [
      "session.notification",
      "auth.contextStarted",
      "auth.contextBound",
    ]) {
      const event = describeEvent({ event: name });
      expect(event.severity).toBe("info");
      for (const locale of Object.keys(languages))
        expect(translate(locale, event.title)).not.toBe(event.title);
    }
  });
});

describe("diagnostic snapshots", () => {
  it("loads immediately, refreshes independently and stops polling while hidden", async () => {
    vi.useFakeTimers();
    const request = vi.fn(async () => "snapshot");
    const update = vi.fn();
    const poll = diagnosticRefresh(request, update, vi.fn(), vi.fn());
    poll.setActive(true);
    await poll.refresh();
    expect(request).toHaveBeenCalledTimes(1);
    expect(update).toHaveBeenCalledWith("snapshot");
    await vi.advanceTimersByTimeAsync(5000);
    expect(request).toHaveBeenCalledTimes(2);
    poll.setActive(false);
    await vi.advanceTimersByTimeAsync(15000);
    expect(request).toHaveBeenCalledTimes(2);
    poll.setActive(true);
    expect(request).toHaveBeenCalledTimes(3);
    poll.setActive(false);
  });

  it("discards a late reply and preserves the last successful data on failure", async () => {
    vi.useFakeTimers();
    let resolve!: (value: string) => void;
    const request = vi
      .fn<() => Promise<string>>()
      .mockResolvedValueOnce("last good")
      .mockImplementationOnce(
        () =>
          new Promise((done) => {
            resolve = done;
          }),
      )
      .mockRejectedValueOnce(new Error("offline"));
    const update = vi.fn();
    const failed = vi.fn();
    const poll = diagnosticRefresh(request, update, failed, vi.fn());
    poll.setActive(true);
    await vi.advanceTimersByTimeAsync(5000);
    poll.setActive(false);
    poll.setActive(true);
    resolve("late");
    await vi.advanceTimersByTimeAsync(0);
    expect(update.mock.calls).toEqual([["last good"]]);
    expect(failed).toHaveBeenCalledOnce();
    poll.setActive(false);
  });
});

it("groups local days, uses compact times and localizes known and unknown events in every language", () => {
  const date = new Date(2026, 10, 19, 14, 28, 48);
  const events = [
    {
      event: "new.rawCode",
      timestamp: new Date(2026, 10, 18, 23, 1).toISOString(),
    },
    {
      event: "request.failed",
      attempt: 7,
      operation: 8,
      code: "vision.timeout",
      time: 100,
      timestamp: date.toISOString(),
    },
    {
      event: "auth.terminal",
      attempt: 7,
      code: "vision.timeout",
      time: 250,
      timestamp: date.toISOString(),
    },
    {
      event: "auth.submissionReported",
      status: 0,
      timestamp: date.toISOString(),
    },
  ];
  for (const locale of Object.keys(languages)) {
    const t = (key: string) => translate(locale, key);
    const groups = groupEvents(events, locale, t, false, date);
    expect(groups.map((group) => group.label)).toEqual([
      t("diag.today"),
      t("diag.yesterday"),
    ]);
    expect(groups[0].rows.map((entry) => entry.title)).toEqual([
      t("diag.event.windowsAccepted"),
      t("diag.event.timeout"),
    ]);
    expect(groups[0].rows[0].time).toBe("14:28:48");
    expect(groups[1].rows[0].title).toBe(t("diag.event.generic"));
    expect(groupEvents(events, locale, t, true, date)[0].rows).toHaveLength(1);
  }
});
