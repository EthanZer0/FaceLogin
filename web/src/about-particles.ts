const palette = [
  "#0e9f6e",
  "#0e9f6e",
  "#7fb69f",
  "#9aa1ad",
  "#e8710a",
  "#3b82c4",
];
const firstParticleAt = 120;
const spawnInterval = 120;
const spawnUntil = 5000;

function particle(color: string, startsAt: number) {
  return {
    color,
    startsAt,
    lifetime: 1.3 + Math.random() * 4,
    x: 0.02 + Math.random() * 0.96,
    y: -6 + Math.random() * 8,
    speed: 15 + Math.random() * 30,
    size: 2 + Math.random() * 2.5,
    phase: Math.random() * Math.PI * 2,
    sway: 0.4 + Math.random() * 1.4,
    frequency: 1.8 + Math.random() * 3.6,
    rotation: Math.random() * Math.PI,
    spin: (Math.random() - 0.5) * 3,
  };
}

export function playAboutParticles(canvas: HTMLCanvasElement) {
  const motion = matchMedia("(prefers-reduced-motion: reduce)");
  if (motion.matches) return;
  const context = canvas.getContext("2d");
  if (!context) return;

  // Include both accent colors in the opening group on every run.
  const particles = palette.map((color) => particle(color, firstParticleAt));
  let colorIndex = Math.floor(Math.random() * palette.length);
  for (
    let at = firstParticleAt + spawnInterval;
    at < spawnUntil;
    at += spawnInterval
  ) {
    particles.push(particle(palette[colorIndex % palette.length], at));
    colorIndex += 1;
  }
  const end = Math.max(...particles.map((p) => p.startsAt + p.lifetime * 1000));
  const opening = performance.now();

  const clear = () => {
    context.resetTransform();
    context.clearRect(0, 0, canvas.width, canvas.height);
  };

  const draw = (now: number) => {
    const elapsed = now - opening;
    clear();
    if (elapsed >= end || motion.matches) return;

    const width = canvas.clientWidth;
    const height = canvas.clientHeight;
    const scale = devicePixelRatio || 1;
    const pixelWidth = Math.round(width * scale);
    const pixelHeight = Math.round(height * scale);
    if (canvas.width !== pixelWidth) canvas.width = pixelWidth;
    if (canvas.height !== pixelHeight) canvas.height = pixelHeight;
    context.setTransform(scale, 0, 0, scale, 0, 0);

    for (const p of particles) {
      const age = (elapsed - p.startsAt) / 1000;
      if (age <= 0 || age >= p.lifetime) continue;
      const x = p.x * width + Math.sin(p.phase + p.frequency * age) * p.sway;
      const y = p.y + p.speed * age;
      context.save();
      context.globalAlpha = Math.min(1, age / 0.5, (p.lifetime - age) / 0.8);
      context.translate(x, y);
      context.rotate(p.rotation + p.spin * age);
      context.fillStyle = p.color;
      context.fillRect(-p.size / 2, -p.size / 2, p.size, p.size);
      context.restore();
    }
    frame = requestAnimationFrame(draw);
  };

  let frame = requestAnimationFrame(draw);
  return () => {
    cancelAnimationFrame(frame);
    clear();
  };
}
