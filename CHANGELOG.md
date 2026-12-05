# Changelog

## 3.0.0 — unreleased preview

FaceLogin 3.0 is a complete, independent rewrite of the 2.x implementation, not an incremental upgrade. It introduces a new source line, process model, IPC protocol, DPAPI-protected storage, Credential Provider and WebView2 Console.

### Added

- Independent Windows x64 C++20 FaceLogin 3 implementation.
- SID-based Local/AD/Microsoft Account identity handling with explicit unsupported Entra state.
- Separate LocalSystem Broker, restricted Vision worker, trusted Capture host and LogonUI Credential Provider boundaries.
- DPAPI-protected SQLite account, password and face-template storage.
- buffalo_l and antelopev2 model packs with manifest and SHA-256 verification.
- ArcFace five-point alignment, quality gates, two-frame identity consensus and InsightFace passive liveness.
- Resident model-only Vision mode with per-authentication Capture.
- Vue/WebView2 Console with enrollment, face management, settings, diagnostics, recovery and three UI languages.
- Program Files installation, custom-directory migration, legacy provider backup/restore and native recovery.
- Explicit `AttemptFailed` / `AttemptResultAck` terminal delivery, failure classification and one authentication budget.
- Automated native and frontend tests, model reference checks, installer tooling and a release-candidate workflow.

### Changed

- Authentication status is localized through a provider-side allowlist; internal IPC text is not shown on the lock screen.
- The automatic login entry is claimed from both `GetCredentialCount` and `GetSerialization`, covering LogonUI ordering where automatic serialization arrives before `SetSelected`/`Advise`. Real cold-boot acceptance is still required.
- Unlock attempts are bound to the current session owner; automatic cold-boot/logout entry is a one-shot service claim.
- Resident sessions release Capture before confirming session end and invalidate a reusable worker after teardown failures.
- Management IPC uses bounded first-frame handling and scoped diagnostics.

### Security

- Provider, Broker, Vision, Capture and Console have explicit data/authority boundaries.
- Auth pipe accepts only SYSTEM. Management operations are scoped to the caller SID; settings and model activation require administrator.
- Passwords and embeddings are encrypted at rest with DPAPI; transient secrets are wiped.
- Credential packing uses per-machine Negotiate IDs and scenario-specific native messages.

### Known release blockers

- `validation/acceptance.json` is intentionally still incomplete: real Windows accounts, camera compatibility, anti-spoof samples, rollback, DPI and signed-distribution acceptance remain outstanding.
- No production code-signing certificate is configured; the prepared installer is unsigned.
- InsightFace model and liveness-addon redistribution terms still require review before publishing the full offline installer.
- The 3.0 source history has no common ancestor with the 2.x `main` branch; publish it as an independent branch/tag rather than force-pushing `main`.
