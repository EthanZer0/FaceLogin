# FaceLogin 3.0 development delivery

This is a functioning implementation baseline, not a production-accepted authentication release. The old repository is unchanged. The new repository contains independent native components, Vue/TypeScript source, installer, model tooling, CI and tracked tests.

## Implemented

- SID-based Local/AD/MSA identity resolution, explicit unsupported Entra state, verified offline cache and Windows user-array reconciliation.
- Negotiate packing for native login/unlock, protected passwords, MSA packing and move-only transient secret ownership. The issue #26 defect is addressed in code and regression tests; live AD acceptance remains outstanding.
- Separate broker/management/authentication/vision boundaries, token/session authorization, local-only versioned IPC, one-use enrollment nonces, cancellation/terminal-state checks, SYSTEM-only one-time automatic initial attempts, and session-change invalidation.
- SQLite transactions, DPAPI-protected credentials/identity/templates, explicit empty-password state and model compatibility exclusion.
- MF/DirectShow capture, SCRFD-10GF, five-point ArcFace alignment, buffalo_l/antelopev2 CPU recognition, quality gates, two-frame identity consensus, identity-bound blink and the bundled InsightFace 80x80 five-point liveness addon.
- Non-elevated WebView2/Vue console, native credential dialog, face management, model/settings controls, three UI languages and redacted diagnostic export.
- Program Files installation with protected ACLs, separate ProgramData, staged model import, native recovery independent of DLL loadability, legacy provider registry backup/restore, signed-release tooling and unsigned development installer.

## Evidence

- `../../validation/native-tests.xml`: CTest results, including actual Windows password-protection and credential-packing APIs with dummy secrets. No authentication attempts are made by these tests.
- `../../validation/reports/reference-buffalo_l.json` and `../../validation/reports/reference-antelopev2.json`: independent Python/scikit-image/OpenCV/ONNX comparison of native alignment/normalization/features on a public upstream fixture crop. This does not establish recognition accuracy.
- `../../validation/reports/service-smoke.json`: actual SYSTEM broker install/start, model import/verification, token-authenticated diagnostics, restricted worker device enumeration, and service removal. No provider registration or video capture is performed.
- `../../validation/reports/camera-capture.json`: subsequent on-device regression for the enrollment camera initialization failure. The original restricted worker enumerated the device but camera activation failed with 0x80070005 in both MF and DirectShow. A dedicated trusted capture host now supplies read-only shared-memory frames to the still SID-restricted inference process. Three consecutive diagnostics runs each acquired three 1280x720 frames, verified that the model process cannot map pixels writable or open the private DB, and ran detection on a real frame. No frames or embeddings were saved. This covers this device's basic capture path; enrollment completion, unplug/reconnect, other cameras and Windows authentication remain pending.
- Frontend build, locale tests and dependency audit are run before packaging. The artifact build records and signing inventory live under `dist`.
- The actual native WebView2 window was inspected using computer-use: face/settings pages, service-offline messaging, navigation hover contrast, scrolling and sidebar visibility. `../../validation/evidence/console.png` records the window; this does not replace the full DPI/language matrix.

## Outstanding release acceptance

`../../validation/acceptance.json` deliberately remains `not_run` for the full real-account and machine matrix. Needed evidence includes Local/MSA/AD actual sign-in/unlock, offline AD, password-policy cases, 100 cycles, physical-camera capture/compatibility, consenting held-out face/attack samples, performance P95, installer interruption/legacy rollback, DPI/languages and SAC with trusted signed distribution.

This host has Windows 11 Pro and a camera, but no Hyper-V PowerShell commands were available during delivery. No guest OS media, domain test identity, consented multi-session biometric dataset or code-signing certificate has been supplied. `scripts/new-ad-lab.ps1` prepares a private lab when Hyper-V and licensed ISOs are available; it has not been executed here.

Workers currently load model sessions per attempt. Warm inference numerical checks must not be reported as end-to-end warm unlock performance. Recognition and optional liveness thresholds are explicitly uncalibrated development values. GPU, adaptive learning and unknown-face photo archives remain outside this version.

The service smoke check preserves its Program Files and ProgramData artifacts, identified in its report, after removing the test service. Automatic approval review rejected both recursive and individually enumerated cleanup attempts with `blocked by policy` and supplied no further reason. No attempt was made to bypass that restriction. These retained directories contain test binaries/models and an empty test account DB, not an activated sign-in component.

## Console iteration, 2026-10-25

The former developer panel has been replaced with an instrument-style four-page Console, live preview, scoped asynchronous capture/cancel sessions, rename/delete confirmation, readable device selection and native model import. See `../console/CONSOLE_IMPLEMENTATION.md`, `../../validation/reports/console-redesign.json` and `../../validation/evidence/console-enrollment.png`. Native tests now total 29 and frontend tests total 5. These results do not replace full Windows account, DPI/language, camera compatibility or recognition-quality acceptance.
