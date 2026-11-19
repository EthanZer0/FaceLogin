export type DeploymentStatus = {
  enabled: boolean;
  service: "running" | "stopped" | "missing" | "transitioning";
  trustedInstall: boolean;
  operationPending?: boolean;
  operation?: string;
};
export function deploymentStatusKey(status: DeploymentStatus | null): string {
  if (!status) return "deployment.unknown";
  if (status.operationPending) return "deployment.pending";
  if (status.service === "transitioning") return "deployment.transitioning";
  if (status.enabled)
    return status.service === "running"
      ? "deployment.enabled"
      : "deployment.serviceStopped";
  return status.service === "running"
    ? "deployment.ready"
    : "deployment.disabled";
}

export function canEnableFromEnrollment(
  status: DeploymentStatus | null,
  modelReady: boolean,
  compatibleProfiles: number,
) {
  return (
    !!status?.trustedInstall &&
    status.service === "running" &&
    !status.enabled &&
    !status.operationPending &&
    modelReady &&
    compatibleProfiles > 0
  );
}
