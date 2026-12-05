# Validation artifacts

This directory separates current gates from historical reports and visual evidence.

## Current gates

| File | Purpose |
| --- | --- |
| `acceptance.json` | Real-account, camera, liveness, rollback, DPI and signed-distribution gate. `not_run`/`failed` must block a stable release. |
| `build-report.json` | Last recorded build metadata and installer hashes. |
| `native-tests.xml` | CTest XML snapshot. |
| `release-readiness.json` | Current branch, draft release, assets and publication blockers. |

## Reports

`reports/` contains dated or feature-specific validation JSON, including:

- `service-smoke.json`
- `camera-capture.json`
- `reference-buffalo_l.json` / `reference-antelopev2.json`
- `console-*.json`
- `resident-*.json`
- `process-chain-review.json`
- performance, preview and UI iteration reports

## Evidence

`evidence/` contains screenshots used as visual evidence. Images document a point-in-time UI state; they are not acceptance proof by themselves. Do not add personal face images, passwords, tokens or account identifiers.

## Rules

1. Do not mark `acceptance.json` items `passed` from mocked tests or screenshots alone.
2. Every release report should identify the build/commit, OS, hardware, scenario and binary/model hashes.
3. Keep machine-specific local captures out of the release unless they have been reviewed for personal data.
4. The draft release currently includes both unsigned installers for review; the bundled-model installer must remain unpublished until model redistribution is cleared.
