// Deterministic synthetic timing/coordinates only: no camera, biometric data, UI, or service changes.
import { build } from "../web/node_modules/esbuild/lib/main.js";
import { mkdir, writeFile } from "node:fs/promises";
import { fileURLToPath } from "node:url";
const root = new URL("../", import.meta.url);
const compiled = await build({ entryPoints: [fileURLToPath(new URL("web/src/preview-overlay.ts", root))],
  bundle: true, write: false, format: "esm", platform: "node" });
const { PreviewOverlay } = await import("data:text/javascript;base64," + Buffer.from(compiled.outputFiles[0].text).toString("base64"));
const packet = (id, x, age = 80, interval = 160, latency = 60) => ({ overlayFrameId: id,
  overlayWidth: 640, overlayHeight: 480, overlayAgeMs: age, overlayIntervalMs: interval,
  overlayAnalysisMs: latency, boxes: [[x,100,100,100]], landmarks: [[x+20,120]] });
class Fixed45 {
  x = 100; target = 100; tick = 0;
  update(p) { this.target = p.boxes[0][0]; }
  sample(now) {
    const dt = this.tick ? now - this.tick : 16; this.tick = now;
    this.x += (this.target-this.x)*(1-Math.exp(-dt/45));
    return { boxes: [[this.x,100,100,100]] };
  }
}
function step(Type, fps, shift) {
  const o = new Type(); o.update(packet(1,100),0);
  let updated = false, at;
  for (let n=0;n<Math.ceil(fps*0.4);n++) {
    const now = n*1000/fps;
    if (!updated && now >= 200-0.001) { o.update(packet(2,100+shift),now); updated = true; at = now; }
    const x = o.sample(now,100,640,480).boxes[0]?.[0];
    if (updated && Math.abs(100+shift-x) <= shift*0.1) return Math.round((now-at)*100)/100;
  }
  throw Error("Step did not converge");
}
function continuous(Type) {
  const o = new Type(), errors = [];
  const inference=220, cadence=240, fps=60, speed=50/1000;
  let id=0;
  for(let now=0;now<=5000;now+=1000/fps) {
    if(now>=id*cadence) { const captured=id*cadence-inference;
      o.update(packet(++id,100+speed*captured,inference,cadence,inference),now); }
    const x=o.sample(now,id+100,640,480).boxes[0]?.[0];
    if(now>=1000 && Number.isFinite(x)) errors.push((100+speed*now-x)/speed);
  }
  return Math.round(errors.reduce((a,b)=>a+b,0)/errors.length);
}
const results = {
  scope: "Synthetic presentation benchmark; no actual camera, model inference, DOM paint or Windows authentication",
  step_response_90_percent_ms: [30,60,120].map(fps=>({fps,move_pixels:10,face_size_pixels:100,
    baseline_fixed_45:step(Fixed45,fps,10),adaptive:step(PreviewOverlay,fps,10)})),
  large_motion_90_percent_ms: { move_pixels:20, baseline_fixed_45:step(Fixed45,60,20), adaptive:step(PreviewOverlay,60,20)},
  continuous_motion_estimated_position_lag_ms: {assumed_inference_ms:220,analysis_interval_ms:240,display_fps:60,
    motion_pixels_per_second:50,baseline_fixed_45:continuous(Fixed45),adaptive:continuous(PreviewOverlay)},
};
if(results.step_response_90_percent_ms.some(v=>v.adaptive>=v.baseline_fixed_45)) throw Error("Adaptive response regression");
if(results.large_motion_90_percent_ms.adaptive!==0) throw Error("Large movement did not snap");
await mkdir(new URL("out/",root),{recursive:true});
await writeFile(new URL("out/overlay-latency-benchmark.json",root),JSON.stringify(results,null,2)+"\n");
console.log(JSON.stringify(results,null,2));
