export const livenessThresholdRange = { min: 0.75, max: 0.95, step: 0.01 };

export function livenessThresholdForSave(value: number, savedValue: number | undefined): number {
  const { min, max } = livenessThresholdRange;
  if (!Number.isFinite(value) || (value !== savedValue && (value < min || value > max)))
    throw new Error("liveness.threshold");
  // Keep older calibrated values when saving changes to other settings.
  return value === savedValue ? value : Math.round(value * 100) / 100;
}

// Never offer a liveness mode that the active model pack cannot provide.
// When health is unavailable, leave choices enabled so the service returns
// the authoritative error rather than silently hiding recovery paths.
export function livenessChoices(
  available: string[] | undefined,
  label: (key: string) => string,
) {
  const allowed = available ? new Set(available) : null;
  return ["none", "blink", "antispoof"].map((value) => {
    const disabled = value !== "none" && !!allowed && !allowed.has(value);
    return {
      value,
      label: disabled
        ? `${label("liveness." + value)} · ${label("liveness.unavailable")}`
        : label("liveness." + value),
      disabled,
    };
  });
}

// Preserve only fields edited locally; keep unrelated service updates authoritative.
export function mergeSettingsDraft<T extends Record<string, unknown>>(
  saved: T,
  draft: T,
  received: T,
): T {
  const merged = { ...received };
  for (const key of Object.keys(draft) as (keyof T)[])
    if (
      key !== "model" &&
      JSON.stringify(draft[key]) !== JSON.stringify(saved[key])
    )
      merged[key] = draft[key];
  return merged;
}

export function validFaceName(name: string): boolean {
  const trimmed = name.trim();
  return (
    trimmed.length > 0 &&
    trimmed.length <= 80 &&
    !/[\u0000-\u001f\u007f]/.test(trimmed)
  );
}

export function isErrorEvent(item: {
  code?: string;
  event?: string;
  status?: number;
}): boolean {
  return Boolean(
    item.code ||
    item.event?.includes("failed") ||
    (typeof item.status === "number" && item.status >>> 31 === 1),
  );
}
