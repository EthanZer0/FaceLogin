import { describe, it, expect } from "vitest";
import { languages, translate } from "./i18n";
describe("locale contract", () => {
  it("keeps camera failure details alongside the localized message", () => {
    const message = translate("zh-CN", "camera.failure:0x80070005;line=200");
    expect(message).toContain(languages["zh-CN"]["camera.failure"]);
    expect(message).toContain("0x80070005");
  });
  it("all languages cover the same product and error messages", () => {
    const expected = Object.keys(languages["en-US"]).sort();
    for (const catalog of Object.values(languages))
      expect(Object.keys(catalog).sort()).toEqual(expected);
  });
  it("unknown locales use English and unknown error codes remain diagnosable", () => {
    expect(translate("missing", "app.title")).toBe("FaceLogin 3");
    expect(translate("zh-CN", "diagnostic.unmapped")).toBe(
      "diagnostic.unmapped",
    );
  });
});
