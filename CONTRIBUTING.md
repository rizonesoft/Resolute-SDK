# Contributing to Resolute-SDK

Every change pushed to Resolute-SDK can reach the launcher and every tool when consumers bump their commit pin in `sdk.json`. Keep `CHANGELOG.md` accurate so a maintainer bumping a pin can see every observable change and any required migration in one place.

## Changelog rule

Every consumer-visible change must be recorded in [CHANGELOG.md](./CHANGELOG.md), newest first. A change is consumer-visible when it touches anything a consumer compiles, links, runs, or follows as a contract: `shared/`, `cmake/`, `toolchain.json`, `scripts/bootstrap.ps1`, `scripts/cpp-env.ps1`, `brand/`, or `DESIGN.md`.

- **Compatible changes:** Add one bullet to `CHANGELOG.md` naming the date (`YYYY-MM-DD`), the resolved short commit hash of the change commit, the affected area, and a concise summary of what changed for consumers.
- **Breaking changes:** A change is breaking when a consumer must edit code, CMake/build files, scripts, or assets to build or keep the previous behavior after bumping its pin. For every breaking change:
  1. Include `Breaking:` (or `[Breaking]`) in the change commit's subject line.
  2. Mark the `CHANGELOG.md` entry with **Breaking** right after the commit hash.
  3. State explicitly in the `CHANGELOG.md` entry what a consumer must change to migrate.

## Recording the commit hash (two-commit sequence)

A git commit cannot contain its own SHA hash: editing `CHANGELOG.md` inside the change commit changes that commit's hash. Always use the two-commit sequence when recording a new consumer-visible change:

1. Commit the SDK change itself (with `Breaking` in the subject if it is a breaking change) and capture the exact short commit hash printed by that `git commit` output.
2. Confirm that captured hash resolves to your change commit (for example `git show --stat <hash>`) rather than reading mutable `HEAD`, which could have moved if another session committed in between.
3. Add the new entry at the top of `CHANGELOG.md` naming that exact captured hash, and commit it in a follow-up `docs:` commit (subject starting with `docs:`, such as `docs: record <hash> in CHANGELOG.md`).
4. Push both commits together so the changelog entry and the commit it cites land on `main` together and `git cat-file -e <hash>^{commit}` resolves to the change commit itself.
