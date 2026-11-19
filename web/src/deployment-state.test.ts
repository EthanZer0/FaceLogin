import { describe, expect, it } from "vitest";
import { canEnableFromEnrollment, deploymentStatusKey, type DeploymentStatus } from "./deployment-state";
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

  it("offers guided activation only for a compatible, ready account and an idle installed service", () => {
    const ready: DeploymentStatus = {
      enabled: false,
      service: "running",
      trustedInstall: true,
    };
    expect(canEnableFromEnrollment(ready, true, 1)).toBe(true);
    expect(canEnableFromEnrollment(ready, true, 0)).toBe(false);
    expect(canEnableFromEnrollment(ready, false, 1)).toBe(false);
    expect(canEnableFromEnrollment(null, true, 1)).toBe(false);
    expect(canEnableFromEnrollment({ ...ready, enabled: true }, true, 1)).toBe(false);
    expect(canEnableFromEnrollment({ ...ready, service: "stopped" }, true, 1)).toBe(false);
    expect(canEnableFromEnrollment({ ...ready, trustedInstall: false }, true, 1)).toBe(false);
    expect(canEnableFromEnrollment({ ...ready, operationPending: true }, true, 1)).toBe(false);
  });
});
