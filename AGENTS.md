# AGENTS.md — Mandatory Engineering Rules for `hy320f-linux`

These rules apply to every human and AI agent working on the Magcubic HY320F Linux stack (`josb25/hy320f-linux` + `josb25/rusttv`).

## 1. Single Trunk Branch — Never Deploy Feature or PR Branches

- `josb25/hy320f-linux`: work **only** on `main`.
- `josb25/rusttv`: work **only** on `hy320f`.
- Never keep multiple overlapping feature branches or deploy binaries built from any branch other than `hy320f`.
- To send a coherent milestone PR upstream to `damienmiheev/rusttv`, cherry-pick or squash those commits onto a short-lived temporary branch off upstream `main`, open the PR, and delete the temporary branch after merge.

## 2. Deploy Only from Clean, Tested Git

- **Never live-patch the projector over SSH and "commit later".**
- Every change follows:
  1. Edit in git (`hy320f-linux` `main` / `rusttv` `hy320f`).
  2. Run local checks (`cargo fmt --all --check`, `cargo clippy`, `cargo test`, `bash -n`, `python3 -m py_compile`).
  3. Commit & push (or stage a clean commit), update `rusttv.rev` whenever `rusttv` changes.
  4. Cross-build via `~/dev/hy320f/build-env/hy320f-shell.sh ./tools/build-rusttv.sh` (when `rusttv` changed).
  5. Deploy using `./tools/deploy-to-device.sh root@192.168.1.125`, which refuses dirty trees and runs `/usr/local/bin/hy320f-smoke-test`.
  6. Verify matching items in `docs/REGRESSION_CHECKLIST.md` on the projector, then commit & push `hy320f-linux`.

## 3. Version Pinning & Stamping

- `rusttv.rev` in the root of `hy320f-linux` pins the exact verified `josb25/rusttv` (`hy320f`) commit SHA.
- `rusttv-launcher-linux --version` and `/etc/hy320f-version` must always report clean `hy320f@<sha>` / `main@<sha>` (never `-dirty` or another branch).

## 4. One Concern Per Commit + Regression Guard

- Never mix UI reorganizations, theme changes, and bug fixes into a single commit.
- Every fixed regression must add either an automated unit test, a check in `tools/smoke-test.sh`, or a verification item in `docs/REGRESSION_CHECKLIST.md`.
