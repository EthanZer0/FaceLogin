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
