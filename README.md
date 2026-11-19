# FaceLogin 3.0 rewrite

FaceLogin 3 is an independent C++20 implementation for Windows 10 21H2+/11 x64. The original `../FaceLogin` checkout is retained. This repository has no configured remote and does not update the original repository.

**Development build.** Automatic checks and offline model probes do not establish successful Windows sign-in. The release acceptance matrix is `validation/acceptance.json`; outstanding real-account, camera compatibility, accuracy and signed-distribution checks must pass before a production release. Installation never registers a Credential Provider automatically in this development build. `FaceLoginDeploy camera-test` explicitly opens the configured camera, checks three actual frames and inference isolation, and returns a nonzero exit code on failure; it does not save photographs or enroll an account.

## Build

Requires Visual Studio 2022 C++ Build Tools (Windows 10/11 SDK), Git, PowerShell 7 and Node 22.20+. No Go, Python or GPU is required to build the product.

```powershell
./scripts/build.ps1
Push-Location web
npm test
npm run build
Pop-Location
./scripts/get-inno.ps1
./scripts/package.ps1 -AcceptModelTerms
```

Native output: `out/build/bin/Release`. Installer: `dist/FaceLogin3Setup-dev-unsigned.exe`. Compiler/dependency downloads live in `.deps`/`out`, never in the old project. `dependencies.lock.json`, fixed source commits and `web/package-lock.json` pin build inputs.

## Model packs

Read THIRD_PARTY.md before using pretrained weights. InsightFace's pretrained models have non-commercial research restrictions independent of FaceLogin's MIT license.

```powershell
./scripts/prepare-model.ps1 -Model buffalo_l -AcceptModelTerms
./scripts/prepare-model.ps1 -Model antelopev2 -AcceptModelTerms
```

These commands download official, hash-pinned archives and prepare complete offline packs in `dist/models`, including the pinned InsightFace liveness addon `liveness.onnx` (80x80 RGB, five-point alignment, live probability). Recognition and liveness thresholds are development defaults explicitly marked uncalibrated. Do not claim a false-accept rate without held-out evaluation. The development installer includes both complete model packs, with shared detector/landmark/liveness bytes stored once in the compressed payload. Installation is offline; the default is buffalo_l, with antelopev2 selectable in Settings. Existing imported packs under ProgramData take precedence and are preserved. Bundled weights live under Program Files/FaceLogin3/bundled-models and retain their upstream restrictions. The InsightFace addon repository does not declare an explicit model LICENSE; redistribution review is required.

The bundled passive-liveness adapter uses the InsightFace addon's 80x80 RGB input, fixed five-point alignment, and a single live probability output. The product default threshold is 0.8, adjustable in Console from 0.05 to 0.99, with 0.05 as the hard floor. Photo, screen-replay and video-replay performance still requires separate validation. Blink uses the included 106-point landmark model and, when the pack provides it, the liveness addon as a second check. New installations default to passive anti-spoofing; administrators can still select off, blink or passive checking. Custom imported packs can be augmented with `./scripts/add-liveness.ps1 -PackDirectory <pack>`, which adds the same 80x80 addon.

## Install and activate on a test machine

Keep a working Windows password/PIN. Use a VM snapshot or dedicated test machine for Credential Provider acceptance.

1. Run the development installer as administrator. It installs and starts `FaceLoginBroker3` without activating its login provider.
2. Both models are already available after installation. Use Settings to choose buffalo_l or antelopev2. Offline import remains available for optional or separately licensed packs.
3. Open `FaceLoginConsole.exe` from the ordinary user's session. Open the camera, check the live preview, capture, name the profile and save. Windows prompts for that account's password; no password is exposed to JavaScript. Device settings can open a separate `--settings` administrator window, which cannot enroll or edit faces.
4. Use Diagnostics → Deploy and enable after enrollment and checks. This starts/configures the service, checks the chosen model, preserves the legacy provider state and registers the independent v3 CLSID.
5. Lock the test machine, select FaceLogin 3 and press a normal key to start recognition. Windows validates the resulting credentials.
6. Run `FaceLoginDeploy.exe recover` as administrator to unregister v3, stop its service and restore the old provider/service state.

User data lives in `%ProgramData%\FaceLogin3`, separate from installed programs and the original data. Uninstall preserves this data. Delete it explicitly only after recovery is complete and you no longer need templates or rollback metadata.

`scripts/service-smoke.ps1` tests the broker, model import, IPC and device enumeration without registering a provider or capturing video. It removes the temporary service and preserves the test files as evidence. See `validation/service-smoke.json` for retained paths. The optional AD lab creation script needs Hyper-V and separately supplied licensed Server/client ISOs; it creates powered-off guests on a private switch.

## Architecture and issue #26

See `docs/architecture.md`, `docs/testing.md` and `validation/acceptance.json`. The account resolver classifies Local/AD/MSA/Entra explicitly and never classifies an account from its UPN alone. Native credentials use Negotiate and scenario-specific logon/unlock messages. Entra is reserved and currently rejected rather than advertised as supported. Offline AD fallback requires a previously verified SID-bound identity.

New installations default to passive liveness using the bundled InsightFace liveness addon. Blink requires the pack's 106-point model and additionally uses the addon when present; passive liveness is also available separately. Existing settings are preserved. The Console disables modes unavailable in the active pack and the Broker rejects an unavailable selection. No automatic learning or unknown-face image archive is implemented. CPU is the only execution provider in this version.

## Console productization

See [docs/CONSOLE_IMPLEMENTATION.md](docs/CONSOLE_IMPLEMENTATION.md) for implemented interactions and validation boundaries. `FaceLoginDeploy preview-test` checks real preview, token isolation and cancellation without saving images or enrolling an account. Schema 2 adds creation dates while keeping historical dates unknown; downgrade requires restoring the matching protected database backup and old binaries together.
