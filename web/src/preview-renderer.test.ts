import { describe, expect, it } from "vitest";
import html from "../index.html?raw";
import {
  LatestImageRenderer,
  previewPollDelay,
  legacyJpegUrl,
  decodePreviewImage,
  previewPlaceholderKey,
  previewPrimaryAction,
} from "./preview-renderer";
const tick = async () => {
  await Promise.resolve();
  await Promise.resolve();
};
describe("asynchronous preview", () => {
  it("allows the preview transport in the application CSP while keeping scripts and connections restricted", () => {
    const policy = html.match(/content="(default-src[^"]+)"/)![1];
    const directives = new Map(
      policy.split(";").map((value) => {
        const [key, ...sources] = value.trim().split(/\s+/);
        return [key, sources] as const;
      }),
    );
    const source = legacyJpegUrl([255, 216, 255, 217])!;
    expect(directives.get("img-src")).toContain(new URL(source).protocol);
    expect(directives.get("default-src")).toEqual(["'self'"]);
    expect(directives.get("connect-src")).toEqual(["'none'"]);
    expect(directives.get("object-src")).toEqual(["'none'"]);
  });
  it("finishes current decode and replaces queued frames with the newest", async () => {
    const completions: Array<() => void> = [],
      decoded: string[] = [],
      shown: number[] = [];
    const renderer = new LatestImageRenderer<number>(
      (url) => {
        decoded.push(url);
        return new Promise((resolve) => completions.push(resolve));
      },
      (_url, id) => shown.push(id),
    );
    renderer.push("a", 1);
    renderer.push("b", 2);
    renderer.push("c", 3);
    expect(decoded).toEqual(["a"]);
    completions.shift()!();
    await tick();
    expect(shown).toEqual([1]);
    expect(decoded).toEqual(["a", "c"]);
    completions.shift()!();
    await tick();
    expect(shown).toEqual([1, 3]);
  });
  it("discards decode completion from a cancelled camera generation", async () => {
    const completions: Array<() => void> = [],
      shown: number[] = [];
    const renderer = new LatestImageRenderer<number>(
      () => new Promise((resolve) => completions.push(resolve)),
      (_url, id) => shown.push(id),
    );
    renderer.push("old", 1);
    renderer.reset();
    renderer.push("new", 2);
    completions.shift()!();
    await tick();
    expect(shown).toEqual([]);
    completions.shift()!();
    await tick();
    expect(shown).toEqual([2]);
  });
  it("budgets the polling interval", () => {
    expect(previewPollDelay(10, 20)).toBe(30);
    expect(previewPollDelay(10, 100)).toBe(0);
  });
  it("aborts work from an old camera session and validates legacy payload bounds", async () => {
    let aborted = false;
    const renderer = new LatestImageRenderer<number>(
      (_url, signal) =>
        new Promise<void>((_resolve, reject) =>
          signal.addEventListener("abort", () => {
            aborted = true;
            reject(new Error("cancelled"));
          }),
        ),
      () => {},
    );
    renderer.push("old", 1);
    renderer.reset();
    await tick();
    expect(aborted).toBe(true);
    expect(legacyJpegUrl([255, 216])).toBe("data:image/jpeg;base64,/9g=");
    expect(legacyJpegUrl([256])).toBeUndefined();
    expect(legacyJpegUrl([])).toBeUndefined();
  });
  it("reports a failed frame and still presents the next successful frame", async () => {
    const errors: unknown[] = [],
      shown: number[] = [];
    const renderer = new LatestImageRenderer<number>(
      (url) =>
        url === "bad"
          ? Promise.reject(new Error("camera.previewDecodeFailed"))
          : Promise.resolve(),
      (_url, id) => shown.push(id),
      (reason) => errors.push(reason),
    );
    renderer.push("bad", 1);
    await tick();
    expect(errors).toHaveLength(1);
    renderer.push("good", 2);
    await tick();
    expect(shown).toEqual([2]);
  });
  it("shows loading or a decode failure while the camera session is active", () => {
    for (const state of ["preparing", "preview", "capturing", "ready"])
      expect(previewPlaceholderKey(state, false)).toBe("ui.previewLoading");
    expect(previewPlaceholderKey("preview", true)).toBe(
      "camera.previewDecodeFailed",
    );
    expect(previewPlaceholderKey("idle", false)).toBe("ui.previewOff");
    expect(previewPlaceholderKey("failed", false)).toBe("ui.previewFailed");
  });
  it("keeps the primary action opening until both preview and decoded image are ready", () => {
    expect(previewPrimaryAction("preparing", false, false)).toBe("opening");
    expect(previewPrimaryAction("preparing", true, false)).toBe("opening");
    expect(previewPrimaryAction("preview", false, false)).toBe("opening");
    expect(previewPrimaryAction("preview", true, false)).toBe("capture");
  });
  it("offers retry after a startup or decode failure and recovers on a good frame", () => {
    expect(previewPrimaryAction("failed", false, false)).toBe("retry");
    expect(previewPrimaryAction("cancelled", false, false)).toBe("retry");
    expect(previewPrimaryAction("preparing", false, true)).toBe("retry");
    expect(previewPrimaryAction("preview", false, true)).toBe("retry");
    expect(previewPrimaryAction("preview", true, false)).toBe("capture");
    expect(previewPrimaryAction("idle", false, false)).toBe("open");
    expect(previewPrimaryAction("capturing", false, true)).toBe("capturing");
  });
  it("cleans image handlers on browser decode errors and cancellation", async () => {
    const image = {
      onload: null,
      onerror: null,
      src: "",
    } as unknown as HTMLImageElement;
    const controller = new AbortController();
    const failed = decodePreviewImage(
      "data:image/jpeg;base64,invalid",
      controller.signal,
      () => image,
    );
    image.onerror?.call(image, new Event("error"));
    await expect(failed).rejects.toThrow("camera.previewDecodeFailed");
    expect(image.onload).toBeNull();
    expect(image.onerror).toBeNull();
    const cancelled = decodePreviewImage(
      "data:image/jpeg;base64,valid",
      controller.signal,
      () => image,
    );
    controller.abort();
    await expect(cancelled).rejects.toThrow("preview.cancelled");
    expect(image.src).toBe("");
    expect(image.onload).toBeNull();
  });
});
