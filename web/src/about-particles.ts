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
  const context = canvas.getContext("2d");
  if (!context) return;

  let frame: number | undefined;
  let opening = 0;
  let nextParticleAt = 0;
  let colorIndex = 0;
  let particles: ReturnType<typeof particle>[] = [];

  const clear = () => {
    context.resetTransform();
    context.clearRect(0, 0, canvas.width, canvas.height);
  };

  const draw = (now: number) => {
    const elapsed = now - opening;
    if (elapsed >= nextParticleAt) {
      particles.push(particle(palette[colorIndex], elapsed));
      colorIndex = (colorIndex + 1) % palette.length;
      // Skip missed emissions after a long frame to keep the density bounded.
      nextParticleAt = elapsed + spawnInterval;
    }

    const width = canvas.clientWidth;
    const height = canvas.clientHeight;
    const scale = devicePixelRatio || 1;
    const pixelWidth = Math.round(width * scale);
    const pixelHeight = Math.round(height * scale);
    if (canvas.width !== pixelWidth) canvas.width = pixelWidth;
    if (canvas.height !== pixelHeight) canvas.height = pixelHeight;
    clear();
    context.setTransform(scale, 0, 0, scale, 0, 0);

    let active = 0;
    for (const p of particles) {
      const age = (elapsed - p.startsAt) / 1000;
      if (age >= p.lifetime) continue;
      particles[active++] = p;
      if (age <= 0) continue;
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
    particles.length = active;
    frame = requestAnimationFrame(draw);
  };

  const stop = () => {
    if (frame !== undefined) cancelAnimationFrame(frame);
    frame = undefined;
    particles = [];
  };
  const syncPlayback = () => {
    if (motion.matches || document.hidden) {
      stop();
      clear();
    } else if (frame === undefined) {
      opening = performance.now();
      nextParticleAt = firstParticleAt + spawnInterval;
      colorIndex = Math.floor(Math.random() * palette.length);
      // Include both accent colors in the opening group on every run.
      particles = palette.map((color) => particle(color, firstParticleAt));
      frame = requestAnimationFrame(draw);
    }
  };

  motion.addEventListener("change", syncPlayback);
  document.addEventListener("visibilitychange", syncPlayback);
  syncPlayback();
  return () => {
    stop();
    motion.removeEventListener("change", syncPlayback);
    document.removeEventListener("visibilitychange", syncPlayback);
    // Let the last frame fade out with the dialog.
  };
}
