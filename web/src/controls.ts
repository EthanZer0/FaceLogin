export type ChoiceValue = string | number;
export type Choice = { value: ChoiceValue; label: string; disabled?: boolean; hint?: string; actionOnly?: boolean };
export function sliderValue(
  value: number,
  min: number,
  max: number,
  step: number,
): number {
  if (!Number.isFinite(value)) return min;
  const clamped = Math.min(max, Math.max(min, value));
  const snapped = min + Math.round((clamped - min) / step) * step;
  return Number(Math.min(max, Math.max(min, snapped)).toFixed(6));
}
export function sliderPercent(value: number, min: number, max: number): number {
  if (max <= min) return 0;
  return Math.min(100, Math.max(0, ((value - min) / (max - min)) * 100));
}
export function nextEnabled(
  options: Choice[],
  from: number,
  direction: number,
): number {
  if (!options.length) return -1;
  for (let step = 1; step <= options.length; step++) {
    const index =
      (((from + direction * step) % options.length) + options.length) %
      options.length;
    if (!options[index].disabled) return index;
  }
  return -1;
}
export function matchChoice(
  options: Choice[],
  query: string,
  from: number,
): number {
  const text = query.toLocaleLowerCase();
  for (let step = 1; step <= options.length; step++) {
    const index = (Math.max(-1, from) + step) % options.length;
    if (
      !options[index].disabled &&
      options[index].label.toLocaleLowerCase().startsWith(text)
    )
      return index;
  }
  return -1;
}
export function placePopup(
  anchor: {
    left: number;
    top: number;
    right: number;
    bottom: number;
    width: number;
  },
  width: number,
  height: number,
  viewport: { width: number; height: number },
) {
  const margin = 8,
    gap = 6;
  width = Math.min(width, Math.max(0, viewport.width - margin * 2));
  const usableHeight = Math.max(0, viewport.height - margin * 2);
  const below = Math.min(
    usableHeight,
    Math.max(0, viewport.height - anchor.bottom - gap - margin),
  );
  const above = Math.min(usableHeight, Math.max(0, anchor.top - gap - margin));
  const down = height <= below || below >= above;
  height = Math.min(height, down ? below : above);
  return {
    left: Math.max(
      margin,
      Math.min(anchor.left, viewport.width - width - margin),
    ),
    top: Math.max(
      margin,
      Math.min(
        down ? anchor.bottom + gap : anchor.top - gap - height,
        viewport.height - margin - height,
      ),
    ),
    width,
    maxHeight: height,
  };
}

// Unlike list menus, hints retain their natural size and never gain a scroll range.
export function placeHint(
  anchor: { left: number; top: number; bottom: number },
  size: { width: number; height: number },
  viewport: { width: number; height: number },
) {
  const margin = 12,
    gap = 6;
  const below = anchor.bottom + gap;
  const preferred =
    below + size.height <= viewport.height - margin
      ? below
      : anchor.top - gap - size.height;
  return {
    left: Math.max(
      margin,
      Math.min(anchor.left, viewport.width - margin - size.width),
    ),
    top: Math.max(
      margin,
      Math.min(preferred, viewport.height - margin - size.height),
    ),
  };
}
