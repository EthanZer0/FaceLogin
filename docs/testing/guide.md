# Validation guide

## Automated baseline

`scripts/build.ps1` builds all binaries and runs CTest. `npm test` in web checks locale contracts. Tests use dummy credentials only, never submit Windows authentication or register providers. Tests cover native login/unlock packing, Negotiate failure, protection failure, UPN/domain separation, trusted offline cache, envelope bounds/version, cross-session authorization, terminal-state uniqueness, incompatible-model exclusion, account ambiguity, encrypted DB round trips, corruption, ten-face transactional limit and alignment.

Offline model reference validation uses `scripts/reference-check.py` after test-only Python requirements are installed. It runs pinned ONNX weights with a public test fixture or a locally consented image, compares native features to the upstream preprocessing contract, and writes numerical results. This is separate from product installation and does not establish face accuracy or liveness resistance.

## Real Windows/account matrix

Create an isolated internal virtual switch, a licensed Windows Server VM with AD DS/DNS, and a Windows 10/11 Pro client joined to the test domain. Use dummy test accounts and snapshots. Do not connect the test domain to a production network. A vTPM is not a substitute for camera passthrough: test face capture with a passed-through USB webcam, then repeat on physical hardware.

For Local, MSA and AD: enroll from the ordinary user's own session, test lock/unlock, sign-out/sign-in, reboot sign-in, wrong/changed/expired passwords, account policy rejection and switching away from the FaceLogin tile. Check the submitted identity matches the intended SID. For AD additionally disconnect the virtual network after a successful ordinary domain login and confirm cached unlock. With no trusted cached identity, require a clear refusal, not MSA fallback. Reconnect the DC and retest.

Run at least 100 lock/unlock cycles while collecting process handle/thread counts and service health. Exercise camera occupied/unplugged, sleep/resume, model corruption, worker termination and service restart. Confirm system password/PIN is always available and no rejected submission automatically retries.

Run install/upgrade interruption and uninstall from snapshots. Verify loaded DLL replacement is deferred to reboot where necessary. Recover with the native tool and verify the prior v2 service/provider state. Test 100/125/150/200/250% DPI in all three languages. On a SAC enforcing machine, inspect actual Code Integrity events for the final signed files.

## Accuracy/performance release evidence

Collect consented enrollment, calibration and held-out samples in separate sessions. Include glasses/no-glasses, day/night, backlight, different rooms, distance changes and multiple unrelated subjects. Never calibrate against the held-out set. Compare v2/buffalo_l/antelopev2 at matched impostor acceptance criteria. Record genuine rejection, impostor acceptance, sample counts, confidence intervals and failure stages. Do not infer a population FAR from a handful of attempts or claim face-authentication certification.

Performance reference: four-core low-power CPU, 8 GB RAM, 720p RGB camera, CPU provider, liveness off. Report cold and model-loaded P50/P95 plus camera startup, model initialization, inference, matching and serialization separately. Targets are loaded P95 <=3 s and cold P95 <=8 s for buffalo_l. Report antelopev2 independently. Current worker startup reloads sessions for each attempt; loaded-path figures must be measured inside the worker and not mislabeled as end-to-end warm latency.

Update each field of `../../validation/acceptance.json` to `passed` only with a dated report containing OS/build/hardware, binary hashes, model hashes, scenario and observations. `not_run`/`failed` block release packaging. Never mark issue #26 resolved from mocked packing tests alone.
