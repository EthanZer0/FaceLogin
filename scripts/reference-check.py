"""Numerical cross-check against InsightFace's published ONNX preprocessing.

Test-only requirements: onnxruntime==1.23.2 opencv-python-headless==4.12.0.88
scikit-image==0.25.2. No account credentials, services or camera are accessed.
Input must be a consented single-face image (or an upstream public test fixture).
"""
import argparse
import json
import subprocess
import hashlib
from pathlib import Path
import cv2
import numpy as np
import onnxruntime as ort
from skimage.transform import SimilarityTransform

parser = argparse.ArgumentParser()
parser.add_argument("image", type=Path)
parser.add_argument("pack", type=Path)
parser.add_argument("--native", type=Path, default=Path("out/build/bin/Release/FaceLoginVision.exe"))
parser.add_argument("--output", type=Path, default=Path("out/reference-result.json"))
args = parser.parse_args()
manifest = json.loads((args.pack / "manifest.json").read_text(encoding="utf-8-sig"))
native = json.loads(subprocess.check_output([str(args.native.resolve()), "--image", str(args.image.resolve()), str(args.pack.resolve())], text=True))
if native.get("status") != "vision.ready":
    raise SystemExit("A single usable face is required: " + native.get("status", "unknown"))
image = cv2.imdecode(np.frombuffer(args.image.read_bytes(), np.uint8), cv2.IMREAD_COLOR)
target = np.array([[38.2946, 51.6963], [73.5318, 51.5014], [56.0252, 71.7366], [41.5493, 92.3655], [70.7299, 92.2041]], dtype=np.float32)
transform = SimilarityTransform()
if not transform.estimate(np.array(native["landmarks"], dtype=np.float32), target):
    raise SystemExit("Reference alignment failed")
chip = cv2.warpAffine(image, transform.params[:2], (112, 112), borderValue=0.0)
blob = cv2.dnn.blobFromImage(chip, 1.0 / 127.5, (112,112), (127.5,127.5,127.5), swapRB=True)
session = ort.InferenceSession(str(args.pack / manifest["files"]["recognizer"]["name"]), providers=["CPUExecutionProvider"])
expected = session.run(None, {session.get_inputs()[0].name: blob})[0].flatten()
expected /= np.linalg.norm(expected)
actual = np.array(native["embedding"], dtype=np.float32)
similarity = float(expected @ actual)
maximum = float(np.max(np.abs(expected - actual)))
result = {"model":manifest["id"], "image_sha256":hashlib.sha256(args.image.read_bytes()).hexdigest(), "recognizer_sha256":manifest["files"]["recognizer"]["sha256"], "cosine":similarity, "maximum_absolute_difference":maximum, "passed":similarity > 0.99999 and maximum < 0.001, "scope":"alignment/normalization/inference numerical agreement, not population accuracy"}
args.output.parent.mkdir(parents=True, exist_ok=True)
args.output.write_text(json.dumps(result, indent=2), encoding="utf-8")
print(json.dumps(result, indent=2))
raise SystemExit(0 if result["passed"] else 1)
