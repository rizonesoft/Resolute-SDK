# AGENTS.md

This repository follows the Conclave-SDK 3-agent conventions. Adapt this file to the project: say where the code lives and which commands verify it.

## Goal

Give the Resolute launcher and every Resolute tool one shared UI library, framework, repair contract, build policy and pinned toolchain, consumed by commit pin so no tool carries a copy.

## This project

Resolute-SDK is the shared code of Rizonesoft's Resolute suite of Windows system utilities. The launcher (`rizonesoft/Resolute`, `D:\GitHub\Resolute`) and every tool (one repository each under `D:\GitHub\Resolute_Bin\<Tool>`) pin this repository by commit in their `sdk.json` and build against `sdk/`, which is this repository at that commit. Windows only: C++23 on llvm-mingw (clang on MinGW-w64, UCRT), CMake and Ninja, Catch2 v3 for tests, one statically linked executable per consumer.

| Path | Purpose |
| ---- | ------- |
| `shared/resolute-ui/` | The Direct2D UI library: `rui::`, includes under `resolute/`, target `ResoluteUI_static` |
| `shared/lucide/` | The embedded icon set, target `Lucide_static`. Lucide's files are ISC |
| `cmake/ResoluteSdk.cmake` | The one include a consumer needs: platform, link, job-pool and warning policies |
| `toolchain.json` | The pinned toolchain: every version, URL and SHA-256, here and nowhere else |
| `scripts/bootstrap.ps1` | Downloads the pinned toolchain into `reskit/` (ignored), hash-checked |
| `scripts/cpp-env.ps1` | Reports each toolchain component; fails by name when one is missing or off the pin |
| `brand/`, `DESIGN.md` | The SDK's identity and the suite's interface design contract (from the design step) |
| `CHANGELOG.md`, `CONTRIBUTING.md` | Consumer-visible change log and breaking-change recording rules |
| `todo/` | The plan. Read `todo/README.md` before authoring or implementing |

Rules that are this project's own:

- **Every change here reaches every tool.** A consumer takes it only when it bumps its pin, so a commit never breaks a tool silently, and every consumer-visible change is recorded in [CHANGELOG.md](./CHANGELOG.md) following [CONTRIBUTING.md](./CONTRIBUTING.md).
- **Shared means shared at build time.** Nothing here may become a runtime dependency: no DLL, no suite-wide file. Every consumer ships as one executable.
- **A tool never copies from here.** If a tool needs something shared, it is added here with a plan section that says so, and the tool bumps its pin.
- **No external dependency** beyond the pinned toolchain, lunasvg (pinned by commit in `shared/lucide/CMakeLists.txt`) and Catch2. Adding one is a recorded decision.
- **Every surface answers to `DESIGN.md`.** A control never hardcodes a colour, a size or a spacing value.
- **Verify with:** `pwsh scripts/cpp-env.ps1` for the toolchain, `pwsh scripts/check-all.ps1` for the full 20-gate suite (Debug and Release builds, clang-tidy ratchet, 108-case Debug and Release CTest suites, plan/design/brand-assets/review/agent-tier/profile/conformance/smoke/elevated-smoke/hardening/asan checks, and `scripts/tests`), and after a push `python scripts/ci_status.py --commit <full-sha>` (plus `python scripts/ci_status.py` for branch status).
- **Licence:** MIT. The tools and the launcher are GPL v3 and may include this; the reverse is not true, so nothing GPL is copied in.

## Working rules

- Verify files, routes, schemas, tools, and commands before relying on them. A path someone mentions is a hypothesis until it is on disk.
- Inspect existing patterns, imports, the package manager, the framework, and the test commands before editing. Do not infer architecture or tool schemas from memory when the repository can answer.
- Resolve a tool by capability before path. Prefer explicit config, then discovery, then a setup-required state. Store discovered paths only in ignored local config and never hardcode user-specific absolute paths.
- Prefer global or user-level tool installs. Add repo-scoped wrappers only when they encode project-specific behavior or reproducible commands.
- Real data only. Demo or seed data stays behind an explicit demo mode and is labeled as such.
- Run the relevant typecheck, lint, and tests after a change.
- Fix at the owning layer: a setting in its setting, behaviour in the code that produces it, data in the data. No output filters that hide a problem. Code changes end the report with a `Layer:` line.
- A review gap reopened twice is redesigned, not patched again. When a reconciliation reopens an in-scope gap that an earlier pass already reopened (the same gap returned open twice), stop patching the cases the reviewer names: find the mechanism that keeps producing them and replace it so the whole class closes, record the redesign under the completion review, and add a regression for the class, not only the latest case. The obligation stays as the completion review read it.
- Markdown prose is never hard-wrapped: one line per paragraph and per list item. Every Markdown table row stays `<= 120` characters so raw `.md` files never wrap.
- Never use em dashes or en dashes anywhere: prose, code, comments, commit messages and generated files.
- Temporary files and full logs go to scratch, never the repository: the session scratchpad when one is given, otherwise the folder `paths.scratch` names in `.conclave/local.toml` or `.private/local.toml`, otherwise the operating system's temporary folder.
- Local ops and deploy secrets (1Password fallback) live in `.conclave/.env.local` (ignored by `.conclave/.gitignore`), with committed template `.conclave/.env.example`, so they never collide with a live site's or app's root `.env`. Precedence: process environment -> `.conclave/.env.local` -> 1Password `Conclave` vault.

## Operating directive

How to work without waiting to be told. When to ask the operator is listed under Safety, and only there.

- A task assigned is a task authorised: do it, then report what was done, with the evidence.
- Never end a turn with a question or an offer when the next step is known and unblocked: take the step.
- Finish the follow-ups this session can do safely (a config value, a setup step, a check to run again) and report them done, never as a list left for the operator.
- Ask the operator only for what Safety lists: once, with the options and the one you recommend, and keep working on everything the answer does not change.
- Fix forward: a risk found later is filed as ordinary work that blocks nothing, and a red check is fixed at its cause, never skipped or bypassed.
- Build the simplest design that meets the request in full, and add a check, gate or prerequisite only for a failure that has happened or one that would lose data, spend money or expose something.
- An unattended run never asks the operator: it takes the industry-standard option, records the decision and what reversing it would cost in the run file and files an owner item; it halts only through the run's own pause mechanism, and pauses instead of proceeding only for data loss, a credential, shared infrastructure or a calculation that looks wrong.

## Safety

- Local reversible work in the repository needs no confirmation, and neither does work outside it that the task authorised and that can be undone (a config value, a setup step, a deploy the task asked for).
- Ask the operator once before anything that destroys or exposes something, or that needs business context the repository lacks: dropping or overwriting data, a force-push, deleting outside the repository, creating, rotating or exposing a credential, sending mail or a message to a person, a SQL write or a production change with real blast radius.
- When a command needs sudo, give the operator the exact command to run with `! sudo ...`. Never store the sudo password.
- Never print, log, or commit a secret value.

## Git

A project with a branch workflow replaces the first rule with its own; the others hold everywhere.

- Develop on the main branch: commit there, with no feature branch, unless the operator asks for a branch in that task.
- Before staging, read `git status --short` and enough of the diff to understand every dirty file: another session or a person may be editing.
- Commit a safe side change (small, not secret, not generated, not in conflict) with the next coherent commit; stop and say why before touching one that conflicts, holds a secret or looks unsafe or generated.
- Never discard changes with `git reset`, `checkout`, `restore` or `clean` unless asked for that exact cleanup.
- After a commit, confirm it landed with `git log --oneline -1` and `git status --short`, and never filter hook output in a way that hides an error.
- When work is finished, remove the worktrees you or a subagent created, delete branches that are merged or whose content is verifiably on main, and prune dead worktree records.
- Never delete an unmerged branch whose content is not verifiably on main without asking.

## Skills

- Antigravity skills live in `.agents/skills/<name>/`, Claude skills in `.claude/skills/<name>/`, and Codex skills in `.codex/skills/<name>/`, all as real files, never symlinks. Change all three together.
- Follow [Agent Skills and Rules Structure](./docs/agent-skills-and-rules-structure.md) before adding or moving skills.
- Name a skill for its capability, not with a project prefix.
- Each agent reads and runs only its own directory (`.agents/` for Antigravity, `.claude/` for Claude Code, `.codex/` for Codex) and never edits another agent's skills unless asked.

## Subagents

- Delegate mechanical subtasks to subagents. Claude subagents pin an explicit `model:`: Sonnet by default, and Opus (with a `model_rationale:`) only where judgment quality needs it.
- Subagents read and run; they never write. Every Claude subagent declares an explicit `tools:` list without Edit, Write, MultiEdit, NotebookEdit or `*`. The main loop makes every change and verifies what subagents return.
- Antigravity runs Gemini 4 Neon (`gemini-4-neon-medium`) at an explicit `--effort` (for example `agy --model gemini-4-neon-medium --effort=medium`), plans and builds each section in one session, and provides built-in subagents (`self`, `research`, `image-generator`) without custom `.agents/agents/*.md` files or wrapper scripts. Codex has no subagent definitions: it runs mechanical subtasks in the main session.
- Haiku is only for near-mechanical work, at least 90% mechanical (read-only lookups, inventories, structural checks), whose output a script or the main loop verifies. Pin `claude-haiku-5-5` or later, declare `mechanical_share:` (90 to 100), point `haiku_replay:` at a record of a known-answer replay that showed no loss against Sonnet, and give it no edit tools. Never use Haiku for review, audit, research, security, debugging, diagnosis, planning or design.
- Run `node scripts/verify-agent-tiers.mjs` after adding or changing a Claude agent definition in `.claude/agents/`; it enforces these rules.

## TODO workflow

Plan and build through the TODO system: [docs/todo-workflow.md](./docs/todo-workflow.md).

- **Design contract rule:** always read `.agents/rules/design-contract.md` (mirrored at `.claude/rules/design-contract.md`) before UI edits, and run `python scripts/design-lint.py` before committing.
