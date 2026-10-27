import { describe, expect, it } from "vitest";
import { deploymentStatusKey } from "./deployment-state";
describe("deployment state", () => {
  it("distinguishes service availability from Windows login registration", () => {
    expect(deploymentStatusKey(null)).toBe("deployment.unknown");
    expect(
      deploymentStatusKey({
        enabled: true,
        service: "stopped",
        trustedInstall: true,
      }),
    ).toBe("deployment.serviceStopped");
    expect(
      deploymentStatusKey({
        enabled: false,
        service: "running",
        trustedInstall: true,
      }),
    ).toBe("deployment.ready");
    expect(
      deploymentStatusKey({
        enabled: true,
        service: "running",
        trustedInstall: true,
      }),
    ).toBe("deployment.enabled");
    expect(
      deploymentStatusKey({
        enabled: false,
        service: "missing",
        trustedInstall: true,
      }),
    ).toBe("deployment.disabled");
  });
  it("does not claim success while an operation is still running", () => {
    expect(
      deploymentStatusKey({
        enabled: true,
        service: "running",
        trustedInstall: true,
        operationPending: true,
      }),
    ).toBe("deployment.pending");
    expect(
      deploymentStatusKey({
        enabled: true,
        service: "transitioning",
        trustedInstall: true,
      }),
    ).toBe("deployment.transitioning");
  });
});
