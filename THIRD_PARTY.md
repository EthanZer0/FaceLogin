# Third-party components and model terms

FaceLogin's MIT license covers its new source code. Model weights and dependencies retain their own terms.

| Component | Pinned version | Terms |
| --- | --- | --- |
| ONNX Runtime official Windows CPU binaries | 1.23.2 | MIT; ship LICENSE and ThirdPartyNotices.txt |
| OpenCV minimal static modules | 4.12.0 | Apache-2.0 and bundled third-party notices |
| SQLite amalgamation | 3.50.4 | Public domain; https://sqlite.org/copyright.html |
| nlohmann/json | 3.12.0 | MIT |
| GoogleTest (tests only) | 1.17.0 | BSD-3-Clause |
| WebView2 SDK static loader | 1.0.3124.44 | Microsoft redistribution terms and NOTICE.txt |
| Vue and frontend tooling | web/package-lock.json | MIT and dependency-specific licenses |
| Inno Setup compiler | 6.5.4 | See compiler LICENSE.TXT; compiler installed separately |
| InsightFace liveness addon | `liveness.onnx` (80×80 RGB) | Upstream repository declares no explicit LICENSE; weight provenance and redistribution review required |

InsightFace buffalo_l and antelopev2 pretrained weights are **non-commercial research only** under upstream terms, regardless of manual versus automatic downloading. No commercial or unrestricted redistribution right is asserted. See https://github.com/deepinsight/insightface/blob/master/python-package/README.md . Model manifests preserve source, license, archive provenance, and individual SHA-256 hashes. The development installer bundles the pinned buffalo_l and antelopev2 task models, presents models/MODEL_TERMS.txt, and includes provenance and file hashes. Bundling does not expand upstream model rights. Production release remains blocked until the model-license acceptance gate is satisfied.

SCRFD, landmark and recognition preprocessing are implemented against the published InsightFace reference behavior. New FaceLogin code is not copied wholesale from FaceLogin 2.x. The issue #26 attachment is reviewed as regression material; tests are newly written around the independent serialization API. Microsoft Credential Provider examples inform the Windows contract; no sample source files are vendored.

The installer bundles the pinned InsightFace liveness addon `liveness.onnx` (SHA-256 87a9ac1dbb16a61eec212957e5095e62a8769c1e188af9b0198f253302c4afdb) under the explicit `insightface-80-rgb-prob-v1` adapter. The upstream insightface-model-addons repository did not declare an explicit LICENSE when reviewed; no MIT/Apache/commercial redistribution right is asserted. Confirm weight provenance and redistribution rights with the rights holder before release. Photo, screen-replay and virtual-camera resistance still needs a separate held-out evaluation. A package containing any additional liveness model must record that model's applicable notices.

Signing: preserve valid upstream signatures. Building a DLL locally does not grant permission to use a third-party signing service. No SignPath approval is assumed. Release remains blocked until dependency/weight eligibility, notices, signing and SAC acceptance are recorded.
