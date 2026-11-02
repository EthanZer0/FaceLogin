// Native tracking is tied to the exact JPEG frame. It never changes analysis/acceptance state.
export function trackingOverlay(
  packet: any,
  receivedAt: number,
  now: number,
  frameId: number,
  width: number,
  height: number,
) {
  if (!packet?.ready) return undefined; // Older Broker or no detector result yet.
  const empty = { boxes: [], landmarks: [] };
  const age = Number(packet.sourceAgeMs) + Math.max(0, now - receivedAt);
  if (
    !packet.valid ||
    packet.frameId !== frameId ||
    packet.width !== width ||
    packet.height !== height ||
    !Number.isFinite(age) ||
    age < 0 ||
    age >= 1200 ||
    packet.analysisFrameId > frameId ||
    !Array.isArray(packet.boxes) ||
    packet.boxes.length !== 1 ||
    !Array.isArray(packet.landmarks) ||
    packet.landmarks.length !== 5
  )
    return empty;
  return { boxes: packet.boxes, landmarks: packet.landmarks };
}
