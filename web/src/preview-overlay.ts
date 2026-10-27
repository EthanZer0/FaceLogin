// Presentation only. Never use retained or filtered coordinates for enrollment/authentication.
export interface OverlayPacket {
  overlayFrameId?: number;
  overlayAgeMs?: number;
  overlayIntervalMs?: number;
  overlayAnalysisMs?: number;
  overlayWidth?: number;
  overlayHeight?: number;
  boxes?: number[][];
  landmarks?: number[][];
}
export class PreviewOverlay {
  slow = false;
  presentedFrameId = 0;
  private targetId = 0;
  private responseMs = 45;
  private id = 0;
  private width = 0;
  private height = 0;
  private deadline = 0;
  private misses = 0;
  private target: number[][] = [];
  private points: number[][] = [];
  private drawn: number[][] = [];
  private drawnPoints: number[][] = [];
  private tick = 0;
  reset() {
    this.slow = false;
    this.presentedFrameId = this.targetId = 0;
    this.responseMs = 45;
    this.id =
      this.width =
      this.height =
      this.deadline =
      this.misses =
      this.tick =
        0;
    this.target = this.points = this.drawn = this.drawnPoints = [];
  }
  update(packet: OverlayPacket, now: number) {
    const id = Number(packet.overlayFrameId || 0);
    if (!Number.isSafeInteger(id) || id <= this.id) return;
    this.id = id;
    const width = Number(packet.overlayWidth),
      height = Number(packet.overlayHeight);
    if (!(width > 0 && height > 0)) return;
    const age = Number(packet.overlayAgeMs);
    const latency = Math.max(0, Number(packet.overlayAnalysisMs) || 0);
    const cadence = Math.min(
      1000,
      Math.max(160, latency, Number(packet.overlayIntervalMs) || 160),
    );
    const budget = Math.min(1200, Math.max(450, latency + cadence * 1.5 + 120));
    // Results too slow to remain useful until the next analysis stay hidden,
    // rather than briefly flashing on each late completion.
    if (!Number.isFinite(age) || age < 0) return;
    this.slow = budget - age < cadence * 0.75;
    if (this.slow) return;
    const boxes = packet.boxes || [],
      points = packet.landmarks || [];
    const changed = width !== this.width || height !== this.height;
    if (changed || now >= this.deadline) {
      this.target = this.points = this.drawn = this.drawnPoints = [];
      this.misses = 0;
    }
    this.width = width;
    this.height = height;
    if (!boxes.length) {
      // A miss may shorten the existing lifetime, but never renew it.
      if (++this.misses >= 2 || changed) this.deadline = 0;
      else
        this.deadline = Math.min(this.deadline, now + Math.min(250, cadence));
      return;
    }
    this.misses = 0;
    // A changed target or multiple faces must never inherit a single-person track.
    const same =
      boxes.length === 1 &&
      this.target.length === 1 &&
      overlap(boxes[0], this.target[0]) >= 0.35;
    const motion = same
      ? normalizedMotion(boxes[0], this.target[0], points, this.points)
      : 1;
    this.responseMs = Math.max(6, 45 / (1 + motion * 35));
    this.targetId = id;
    this.target = boxes.map((b) => [...b]);
    this.points = boxes.length === 1 ? points.map((p) => [...p]) : [];
    if (!same || motion >= 0.18) {
      this.drawn = this.target.map((b) => [...b]);
      this.drawnPoints = this.points.map((p) => [...p]);
    }
    this.deadline = now + budget - age;
  }
  sample(now: number, frameId: number, width: number, height: number) {
    this.presentedFrameId = 0;
    const elapsed = this.tick ? Math.max(0, now - this.tick) : 16;
    this.tick = now;
    if (
      now >= this.deadline ||
      frameId < this.id ||
      width !== this.width ||
      height !== this.height
    )
      return { boxes: [], landmarks: [] };
    this.presentedFrameId = this.targetId;
    const amount = 1 - Math.exp(-elapsed / this.responseMs);
    const smooth = (drawn: number[][], target: number[][]) =>
      target.map((p, i) =>
        p.map((v, k) =>
          drawn[i]?.[k] === undefined
            ? v
            : drawn[i][k] + (v - drawn[i][k]) * amount,
        ),
      );
    this.drawn = smooth(this.drawn, this.target);
    this.drawnPoints = smooth(this.drawnPoints, this.points);
    return { boxes: this.drawn, landmarks: this.drawnPoints };
  }
}
function normalizedMotion(
  box: number[],
  previous: number[],
  points: number[][],
  oldPoints: number[][],
) {
  const size = Math.max(1, Math.min(previous[2], previous[3]));
  let movement =
    Math.max(...box.map((value, i) => Math.abs(value - previous[i]))) / size;
  for (let i = 0; i < Math.min(points.length, oldPoints.length); i++)
    movement = Math.max(
      movement,
      Math.hypot(
        points[i][0] - oldPoints[i][0],
        points[i][1] - oldPoints[i][1],
      ) / size,
    );
  return movement;
}
function overlap(a: number[], b: number[]) {
  const area =
    Math.max(0, Math.min(a[0] + a[2], b[0] + b[2]) - Math.max(a[0], b[0])) *
    Math.max(0, Math.min(a[1] + a[3], b[1] + b[3]) - Math.max(a[1], b[1]));
  return area / Math.max(1, a[2] * a[3] + b[2] * b[3] - area);
}
