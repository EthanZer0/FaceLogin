import { describe, expect, it } from "vitest";
import {
  livenessChoices,
  mergeSettingsDraft,
  validFaceName,
  isErrorEvent,
} from "./ui-state";

describe("Console state boundaries", () => {
  it("keeps unsaved fields across model import while accepting service model changes", () => {
    const saved = {
      camera: "one",
      rotation: 0,
      model: "buffalo_l",
      liveness: "none",
    };
    const draft = { ...saved, rotation: 90, model: "stale" };
    const received = { ...saved, camera: "two", model: "antelopev2" };
    expect(mergeSettingsDraft(saved, draft, received)).toEqual({
      ...received,
      rotation: 90,
    });
    expect(draft.model).toBe("stale");
  });
  it("keeps an unsaved resident toggle while accepting other service settings", () => {
    const saved = { model: "buffalo_l", resident: false, rotation: 0 };
    const draft = { ...saved, resident: true };
    const received = { ...saved, rotation: 90 };
    expect(mergeSettingsDraft(saved, draft, received)).toEqual({
      ...received,
      resident: true,
    });
  });
  it("disables liveness modes missing from the active model", () => {
    const choices = livenessChoices(["none", "blink"], (key) => key);
    expect(choices).toEqual([
      { value: "none", label: "liveness.none", disabled: false },
      { value: "blink", label: "liveness.blink", disabled: false },
      {
        value: "antispoof",
        label: "liveness.antispoof · liveness.unavailable",
        disabled: true,
      },
    ]);
    expect(
      livenessChoices(undefined, (key) => key).every(
        (choice) => !choice.disabled,
      ),
    ).toBe(true);
  });
  it("rejects empty, control and oversized names while allowing Unicode names", () => {
    for (const name of [" ", "x\u0000y", "a".repeat(81), "x\ny"])
      expect(validFaceName(name)).toBe(false);
    expect(validFaceName("  戴眼镜 · 안경  ")).toBe(true);
    expect(validFaceName("a".repeat(80))).toBe(true);
  });
  it("shows unsigned and signed NTSTATUS failures in the error filter", () => {
    for (const status of [0xc000006d, -1073741715])
      expect(isErrorEvent({ status })).toBe(true);
    expect(isErrorEvent({ status: 0 })).toBe(false);
    expect(isErrorEvent({ event: "request.failed" })).toBe(true);
    expect(isErrorEvent({ code: "camera.failure" })).toBe(true);
  });
});
