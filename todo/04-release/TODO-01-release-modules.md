---
schema_version: 1
id: release-modules
domain: 04-release
status: active
title: "TODO-01 -- Opt-in release modules: version, layout, identity"
---

# TODO-01 -- Opt-in release modules: version, layout, identity

> **Goal:** Every program on Resolute-SDK, in C++ with CMake or in .NET with MSBuild, takes the release layer from the SDK by naming modules in its `sdk.json` (`"modules": ["version", "layout", "identity", "installer"]`) and gets only those. `version` gives one `VERSION` file that becomes the executable's version info and the release tag. `layout` gives one build shape: `Bin\Debug\x64\` for the debug build, `Bin\Release\x64\` holding only the shipped executable (the self-contained single file for .NET), `Obj\` for every intermediate and `Dist\` for setup, portable zip, checksums and the winget manifest. `identity` gives one `product.json` holding the product name, publisher, copyright and links (homepage, support, repository, updates feed), read by the version info, the About box, the installer and winget. `ui` and `toolchain-cpp` stay C++ only, and a .NET program never loads them. Berth (.NET 11 WPF) and the Resolute launcher (C++) prove both adapters.

> **Current state:** Measured 2026-11-21. Every SDK feature is CMake-only: `cmake/ResoluteSdk.cmake` applies platform, link, warning and job-pool policy to every includer and `resolute_sdk_add_libraries()` adds `ResoluteUI_static` and `Lucide_static`; there is no module list and no MSBuild entry point. `sdk.json` in consumers (`D:\GitHub\Resolute\sdk.json`, `D:\GitHub\Busview\sdk.json`) holds `about`, `repository` and `commit` only. Berth (`D:\GitHub\Berth`) is .NET 11 WPF (`global.json` SDK `11.0.100`, `src\Berth\Berth.csproj` `net11.0-windows`, `win-x64`, single-file self-contained publish), has no `sdk.json`, types `<Version>0.1.0</Version>` by hand in `Directory.Build.props`, builds to `src\Berth\bin\<Config>\net11.0-windows\win-x64\` (Release carrying 13 satellite language folders), keeps intermediates in each project's `obj\`, and `scripts\publish.ps1` copies the single-file `berth.exe` and its `.sha256` into `artifacts\`. It carries no publisher, homepage, support or update link anywhere. The launcher (`D:\GitHub\Resolute\CMakeLists.txt:9`) sets `VERSION 0.1.0` in `project()` and writes executables to `Bin/Release` and `Bin/Debug` (`CMakeLists.txt:30-31`) with no architecture folder, and its presets put intermediates in `build/debug` and `build/release`. The planned `installer.json` (D03 T01 §5) carries `publisher`, `homepage` and `feedUrl` itself. The operator decided on 2026-11-21, in session: modules are declared in `sdk.json` and loaded from the installed SDK line (D03 T02), never vendored; the build shape is `Bin\<Config>\x64` (architecture kept for arm64 later); `Bin\Release\x64` holds the published self-contained single file for .NET, a longer Release build accepted so the folder holds exactly what the installer packs; identity and links live in one `product.json`, and `installer.json` keeps only installer settings.

## Inputs

- `cmake/ResoluteSdk.cmake`: the one include a CMake consumer has today, which §3 splits by module.
- `toolchain.json` and `cmake/ResolutePlatform.cmake`: what `toolchain-cpp` names; unchanged here, only gated.
- `D:\GitHub\Berth\Directory.Build.props`, `src\Berth\Berth.csproj`, `scripts\publish.ps1`: the .NET pilot's current version, output and publish, replaced in §11.
- `D:\GitHub\Resolute\CMakeLists.txt`: the C++ pilot's `project(VERSION)` and `Bin/<Config>` output, moved in §12.
- MSBuild property functions (https://learn.microsoft.com/visualstudio/msbuild/property-functions): the evaluation-time `System.IO.File::ReadAllText` and `System.Text.RegularExpressions.Regex` calls §2 uses to read `sdk.json`.
- MSBuild output properties (https://learn.microsoft.com/visualstudio/msbuild/common-msbuild-project-properties): `BaseOutputPath`, `BaseIntermediateOutputPath`, `OutputPath`, `PublishDir`, `AppendTargetFrameworkToOutputPath`, `AppendRuntimeIdentifierToOutputPath`, cited by §8.
- .NET assembly attributes from MSBuild (https://learn.microsoft.com/dotnet/core/project-sdk/msbuild-props#assembly-attribute-properties): `Version`, `FileVersion`, `InformationalVersion`, `Company`, `Product`, `Copyright`, cited by §6 and §10.
- Windows `VERSIONINFO` resource (https://learn.microsoft.com/windows/win32/menurc/versioninfo-resource): the fields §5 and §10 fill for C++.
- -> XREF: D03 T02 §2 -- the installed layout and package config the CMake entry point (§3) and the MSBuild entry point (§2) load modules from
- -> XREF: D03 T02 §8 -- the `sdk.json` format change this file extends with `modules`
- -> XREF: D03 T01 §5 -- `installer.json` drops `publisher`, `homepage` and `feedUrl` in favour of `product.json` (§9)
- -> XREF: D03 T01 §11 -- `scripts/package.ps1` reads the executable from `Bin\Release\x64` (§7, §8) and writes to `Dist\`
- -> XREF: D03 T02 §1 -- the SDK's own `VERSION` and `sdk-version.py`, which §4 generalises into the one checker every repository runs
- -> XREF: D00 T01 §1 -- the SDK's standalone presets, whose `build/` binary directories §13 moves to `Obj/`
- -> XREF: D00 T01 §4 -- the SDK's gate script, which runs the `VERSION` check §13 wires

## Outcome

- A consumer's `sdk.json` lists its modules; an unknown name fails configure or evaluation naming it, and a module left out contributes no file, flag, target or property.
- `VERSION` at a consumer's root is the only place its version is written; the built executable's file and product version and the `v<version>` tag agree with it.
- `Bin\Debug\x64\` and `Bin\Release\x64\` hold the runnable builds, `Bin\Release\x64\` holds only the shipped executable, `Obj\` holds every intermediate and `Dist\` every release file, for C++ and .NET alike.
- `product.json` is the only place a program's name, publisher, copyright and links are written; the executable's version info and the generated product constants match it.
- Berth and the launcher build to that shape from a clean clone and `git status` stays clean after a build.

**Adjacency:** list=not-applicable (no records are kept); document=not-applicable (nothing is printed or carried beyond the build outputs); settings=applicable @ D04 T01 §1; reporting=not-applicable (no data is summarised); notifications=not-applicable (build-time only, no user is notified); permissions=not-applicable (nothing elevates or refuses a user); audit=applicable @ D04 T01 §4; exchange=applicable @ D04 T01 §9; reverse=applicable @ D04 T01 §1

**Adjacency rationale:** The one setting is the `modules` list, consumed by both entry points (§1 owns the contract). Audit is the version trail: the `VERSION` check against the last tag and the changelog section per release (§4). Exchange is `product.json`, the file the installer, winget and the About box read (§9). The reverse of adopting a module is removing it from `sdk.json`, which §1 requires to leave no residue.

## Implementation Order

| Order | Section | Deliverable | Depends On | Status |
| ----- | ------- | ----------- | ---------- | ------ |
| 1 | §1 | Module contract and the sdk.json modules list | D03 T02 §8 | [ ] |
| 2 | §2 | MSBuild entry point that loads declared modules | §1, D03 T02 §2, D03 T02 §7 | [ ] |
| 3 | §3 | CMake entry point that loads declared modules | §1, D03 T02 §2 | [ ] |
| 4 | §4 | Version module: VERSION file, tag and changelog rule | §1, D03 T02 §1 | [ ] |
| 5 | §5 | Version CMake adapter: VERSIONINFO resource | §3, §4 | [ ] |
| 6 | §6 | Version MSBuild adapter: assembly versions | §2, §4 | [ ] |
| 7 | §7 | Layout module contract and its CMake adapter | §3 | [ ] |
| 8 | §8 | Layout MSBuild adapter: Release is the published exe | §2, §7 | [ ] |
| 9 | §9 | Identity module: product.json schema and validator | §1 | [ ] |
| 10 | §10 | Identity adapters: version strings and constants | §5, §6, §9 | [ ] |
| 11 | §11 | Berth adopts version, layout and identity | §6, §8, §10 | [ ] |
| 12 | §12 | Launcher adopts version, layout and identity | §5, §7, §10 | [ ] |
| 13 | §13 | The SDK adopts its own version, layout and identity | §4, §7, §9, D00 T01 §3 | [ ] |
| 14 | §14 | Rollout of the release modules to every consumer | §11, §12, D03 T02 §14 | [ ] |
| 15 | §15 | Updates module: the .NET notify-only update check | §2, §10, D03 T01 §13 | [ ] |

## 1. Module Contract and the sdk.json Modules List

One contract says what a module is and how a consumer names the ones it wants, so the two entry points (§2, §3) load the same set and nothing a consumer did not ask for.

**Phase:** 5
**Needs:** none
**Surface:** no

**Build order:**

1. Write the contract and the catalogue. Done when: `modules/README.md` and one `modules/<name>/module.json` per module exist and validate.
2. Extend `sdk.json` with `modules` and validate it. Done when: an unknown module, a duplicate, or a C++-only module in a .NET consumer is refused by name.

- [ ] Write `modules/README.md`: a module is `modules/<name>/` holding `module.json` (`name`, `summary`, `languages` of `cpp` and or `dotnet`, `requires` naming other modules) plus a `cmake/` and or `msbuild/` adapter folder, one per language it lists. Done when: the file states each rule and the seven names `version`, `layout`, `identity`, `installer`, `updates`, `ui`, `toolchain-cpp`.
- [ ] Add `modules/module.schema.json` and one `module.json` per module: `ui` and `toolchain-cpp` list `cpp` only and `ui` requires `toolchain-cpp`; `version`, `layout`, `identity`, `installer` and `updates` list both, and `updates` requires `identity` and `version`. Done when: each file validates against the schema. Cheaper substitute: a hard-coded name list in each entry point, which lets the two drift.
- [ ] Extend the `sdk.json` schema in `docs/sdk-install.md` (D03 T02 §8) with `modules`, an array of module names, and `language`, `cpp` or `dotnet`. Done when: the schema and two examples (Berth, the launcher) are in the doc.
- [ ] Add `scripts/sdk_modules.py resolve <consumer>` printing the enabled modules in dependency order, and exiting 2 naming the module for an unknown name, a duplicate, a module whose `languages` omit the consumer's `language`, or a missing `requires`. Done when: each refusal names its module. Cheaper substitute: silently skipping an unknown name, which hides a typo until release.
- [ ] Keep `resolve` the single answer both entry points check against: `sdk doctor` (D03 T02 §5) prints its output. Done when: `sdk doctor` in a fixture consumer lists the enabled modules.
- [ ] Add `scripts/tests/test_sdk_modules.py` with a valid fixture per language, one fixture per refusal, and a fixture whose module was removed from `sdk.json` proving the resolved set no longer names it. Done when: it passes.
- [ ] Commit: `modules: the module contract and the sdk.json modules list`

**Test checkpoint:** `python -m unittest scripts.tests.test_sdk_modules` passes, and fails when the `languages` check is removed (the .NET fixture then resolves `ui`).

## 2. MSBuild Entry Point That Loads Declared Modules

A .NET consumer imports one file and gets the modules its `sdk.json` names, from the installed SDK line or the dev checkout, with no copied MSBuild files.

**Phase:** 5
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Write `msbuild/Resolute.props` and `msbuild/Resolute.targets`. Done when: a fixture .NET consumer importing them from `Directory.Build.props` and `Directory.Build.targets` gets exactly its declared modules' properties.

- [ ] Write `msbuild/Resolute.props`, read at evaluation time: it finds the consumer's `sdk.json` with `$([MSBuild]::GetPathOfFileAbove('sdk.json', '$(MSBuildProjectDirectory)'))`, reads it with `System.IO.File::ReadAllText`, and takes `version` and the `modules` array with `System.Text.RegularExpressions.Regex::Match` (both on the property-function allow list, MSBuild property functions doc). Done when: `dotnet msbuild -getProperty:ResoluteModules` in the fixture prints `version;layout;identity`.
- [ ] Resolve the SDK folder as `$(RESOLUTE_SDK_DEV)` when set (D03 T02 §7), else `$(RESOLUTE_SDK)\sdk\ResoluteSDK-<line>\` (D03 T02 §2). Done when: `-getProperty:ResoluteSdkRoot` prints the installed line, and the dev checkout when `RESOLUTE_SDK_DEV` is set.
- [ ] Fail evaluation with an `<Error>` naming the line when the resolved folder does not exist, and naming the module when a declared module has no `msbuild/` adapter. Done when: the fixture with line `9.9` fails naming `9.9`. Cheaper substitute: a warning, which builds against nothing.
- [ ] Import `modules/<name>/msbuild/<name>.props` for each declared module, and only those, conditioned on `ResoluteModules` containing the name as a whole item. Done when: removing `identity` from the fixture's `sdk.json` leaves `-getProperty:Company` empty.
- [ ] Write `msbuild/Resolute.targets` importing each declared module's `<name>.targets` the same way. Done when: the fixture's `-targets` listing shows only declared modules' targets.
- [ ] Add a consistency test in `scripts/tests/test_msbuild_entry.py` comparing `ResoluteModules` with `scripts/sdk_modules.py resolve` (§1) for every fixture, so the evaluation-time read can never disagree with the validator. Done when: it passes, and fails when the fixture's `modules` array is written across several lines and the regex is changed to single-line only.
- [ ] Commit: `msbuild: the entry point that loads declared modules`

**Test checkpoint:** `bosun run -- python -m unittest scripts.tests.test_msbuild_entry` passes, and fails when the module import condition is removed (an undeclared module's property then appears).

## 3. CMake Entry Point That Loads Declared Modules

A C++ consumer's one `find_package(ResoluteSDK)` applies only the modules its `sdk.json` names, so a program that does not use the UI library does not compile it.

**Phase:** 5
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Split `cmake/ResoluteSdk.cmake` by module. Done when: a fixture consumer declaring only `version` and `layout` configures without `ResoluteUI_static`.

- [ ] Read `sdk.json` in `cmake/ResoluteSDKConfig.cmake` (D03 T02 §2) with `file(READ)` and `string(JSON ... GET modules)`, setting `RESOLUTE_SDK_MODULES`. Done when: a configure prints `Resolute-SDK modules: version;layout`.
- [ ] Move the current `cmake/Resolute*.cmake` policy files under `modules/toolchain-cpp/cmake/` and the library targets under `modules/ui/cmake/`, including each only when declared. Done when: the fixture declaring no `ui` has no `ResoluteUI_static` target. Cheaper substitute: an `if()` around `resolute_sdk_add_libraries()` only, which still applies every policy file.
- [ ] Keep `resolute_sdk_add_libraries()` working for one release as a shim that fails with a message naming `"ui"` in `sdk.json` when `ui` is not declared. Done when: the fixture calling it without `ui` fails naming `ui`.
- [ ] Fail configure naming the module when a declared module has no `cmake/` adapter. Done when: the fixture declaring a fake module fails naming it.
- [ ] Add `scripts/tests/test_cmake_entry.py` configuring fixtures with and without `ui`, and comparing `RESOLUTE_SDK_MODULES` with `scripts/sdk_modules.py resolve`. Done when: it passes.
- [ ] Commit: `cmake: the entry point that loads declared modules`

**Test checkpoint:** `bosun run -- python -m unittest scripts.tests.test_cmake_entry` passes, and fails when the `ui` gate is removed (the no-`ui` fixture then has `ResoluteUI_static`).

## 4. Version Module: VERSION File, Tag and Changelog Rule

A program writes its version once, in `VERSION`, and a release cannot ship with a version that the tags or the changelog contradict.

**Phase:** 5
**Needs:** none
**Surface:** no

**Build order:**

1. Write the rule and its check. Done when: `scripts/release-version.py check` refuses each contradiction by name.

- [ ] Write `modules/version/README.md`: `VERSION` at the consumer root holds `MAJOR.MINOR.PATCH` and nothing else; a release is tagged `v<VERSION>`; `CHANGELOG.md` has a `## <VERSION>` section before the tag. Done when: the rule and an example are in the file.
- [ ] Generalise the SDK's own `scripts/sdk-version.py check` (D03 T02 §1) into `scripts/release-version.py check <repo> [--watch <paths>]`, exiting 1 naming `VERSION` when it is not valid `MAJOR.MINOR.PATCH`, when it is not newer than the last `v*` tag on a commit that changed a watched path (default `src/`; the SDK passes `shared/ cmake/ modules/ msbuild/ toolchain.json`), or when `CHANGELOG.md` has no section for it, and leave `sdk-version.py` as a one-line call into it. Done when: each case exits 1 with its reason, and `rg "def check" scripts/sdk-version.py` finds nothing. Cheaper substitute: a second checker for consumers, which lets the SDK's rule and the programs' rule drift; or reading the version from the latest tag, which differs between clones and before the tag exists.
- [ ] Add `scripts/release-version.py tag <consumer>` creating the annotated `v<VERSION>` tag only after `check` passes. Done when: a fixture with a failing check gets no tag.
- [ ] Add `scripts/tests/test_release_version.py` with newer, equal, older, malformed and missing-changelog fixtures. Done when: it passes.
- [ ] Commit: `version: the VERSION file, tag and changelog rule`

**Test checkpoint:** `python -m unittest scripts.tests.test_release_version` passes, and fails when the changelog check is removed.

## 5. Version CMake Adapter: VERSIONINFO Resource

A C++ executable's file and product version come from `VERSION`, so Explorer's Details tab and the installer read the same number.

**Phase:** 5
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Write `modules/version/cmake/version.cmake`. Done when: the fixture executable's `VERSIONINFO` shows the `VERSION` value.

- [ ] Read `VERSION` into `RESOLUTE_PRODUCT_VERSION` and its parts in `modules/version/cmake/version.cmake`, failing configure naming `VERSION` when it is missing or malformed. Done when: a configure prints the version. Cheaper substitute: `project(VERSION x.y.z)` typed in `CMakeLists.txt`, a second copy.
- [ ] Add `resolute_add_version_info(<target>)` generating a `version.rc` from `modules/version/cmake/version.rc.in` with `configure_file` into the build tree and adding it to the target (`VERSIONINFO` fields `FILEVERSION`, `PRODUCTVERSION`, `FileVersion`, `ProductVersion`, Microsoft VERSIONINFO doc). Done when: `(Get-Item <exe>).VersionInfo.FileVersion` equals `VERSION` plus `.0`.
- [ ] Add the short commit to `ProductVersion` as `<VERSION>+<commit>` from `git rev-parse --short HEAD` at configure, `+nogit` outside a clone. Done when: the fixture's `ProductVersion` carries the commit.
- [ ] Add `scripts/tests/test_version_cmake.py` building the fixture and reading its version info back. Done when: it passes, and fails when `VERSION` is changed without a reconfigure being triggered (`CMAKE_CONFIGURE_DEPENDS` on `VERSION`).
- [ ] Commit: `version: the CMake adapter`

**Test checkpoint:** `bosun run -- python -m unittest scripts.tests.test_version_cmake` passes, and fails when `VERSION` is removed from `CMAKE_CONFIGURE_DEPENDS`.

## 6. Version MSBuild Adapter: Assembly Versions

A .NET executable's assembly, file and informational versions come from `VERSION`, replacing the hand-typed `<Version>`.

**Phase:** 5
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Write `modules/version/msbuild/version.props`. Done when: the fixture's `berth.exe`-like output shows the `VERSION` value in its file version.

- [ ] Read `VERSION` with `System.IO.File::ReadAllText` and `Trim()` into `Version` in `modules/version/msbuild/version.props`, and set `FileVersion` to `<VERSION>.0` (MSBuild assembly attribute properties doc). Done when: `-getProperty:Version` prints the file's value.
- [ ] Fail evaluation naming `VERSION` when the file is missing or not `MAJOR.MINOR.PATCH`. Done when: the malformed fixture fails naming it. Cheaper substitute: a `0.0.0` default, which ships an unversioned build.
- [ ] Fail evaluation when a project in the consumer also sets `Version` itself, naming the file, so `VERSION` stays the only copy. Done when: a fixture with `<Version>` in its `Directory.Build.props` fails naming that file.
- [ ] Keep the .NET SDK's own commit suffix on `InformationalVersion` (`IncludeSourceRevisionInInformationalVersion`, default true) and set `SourceRevisionId` from `git rev-parse --short HEAD` when Source Link is not present. Done when: the built assembly's `InformationalVersion` reads `<VERSION>+<commit>`.
- [ ] Add `scripts/tests/test_version_msbuild.py` building the fixture and reading `FileVersion` and `ProductVersion` back with PowerShell's `VersionInfo`. Done when: it passes.
- [ ] Commit: `version: the MSBuild adapter`

**Test checkpoint:** `bosun run -- python -m unittest scripts.tests.test_version_msbuild` passes, and fails when the duplicate-`Version` check is removed.

## 7. Layout Module Contract and Its CMake Adapter

One build shape for every program: `Bin\<Config>\x64\` for what runs, `Obj\` for what does not, `Dist\` for what ships.

**Phase:** 5
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Write the contract. Done when: `modules/layout/README.md` names every folder and what may be in it.
2. Write the CMake adapter. Done when: a fixture's executables land in `Bin\<Config>\x64\` and its build tree in `Obj\`.

- [ ] Write `modules/layout/README.md`: `Bin\Debug\x64\` the runnable debug build; `Bin\Release\x64\` the shipped executable and nothing else; `Bin\Tests\<Config>\x64\` test executables; `Obj\<preset>\` every intermediate; `Dist\` setup, portable zip, `.sha256` files and `winget\`; the architecture folder is `x64` today and `arm64` when that target lands; all four are git-ignored. Done when: the file lists each folder with its owner.
- [ ] Set `CMAKE_RUNTIME_OUTPUT_DIRECTORY_<CONFIG>` to `${CMAKE_SOURCE_DIR}/Bin/<Config>/<arch>` in `modules/layout/cmake/layout.cmake`, with `<arch>` from `CMAKE_SYSTEM_PROCESSOR` mapped `AMD64` and `x86_64` to `x64`, `ARM64` and `aarch64` to `arm64`. Done when: the fixture's exe is at `Bin\Release\x64\`. Cheaper substitute: a literal `x64`, which an arm64 build would silently fill.
- [ ] Add `resolute_test_executable(<target>)` sending a test target to `Bin/Tests/<Config>/<arch>` instead. Done when: the fixture's test exe is not in `Bin\Release\x64\`.
- [ ] Fail configure naming the folder when the binary directory is not under `Obj/`, and give the consumer preset template `"binaryDir": "${sourceDir}/Obj/${presetName}"`. Done when: a fixture configured to `build/` fails naming `Obj`.
- [ ] Add `scripts/layout-check.py <consumer> <config>` listing any file in `Bin\Release\<arch>\` other than the declared executable, and any build output outside `Bin\`, `Obj\` and `Dist\` that `git status --porcelain` shows. Done when: an extra `.pdb` in `Bin\Release\x64\` exits 1 naming it.
- [ ] Add `scripts/tests/test_layout_cmake.py` building the fixture and running `layout-check.py`. Done when: it passes.
- [ ] Commit: `layout: the contract and the CMake adapter`

**Test checkpoint:** `bosun run -- python -m unittest scripts.tests.test_layout_cmake` passes, and fails when the test-target redirect is removed (the test exe then sits in `Bin\Release\x64\`).

## 8. Layout MSBuild Adapter: Release Is the Published Exe

A .NET program builds to the same shape, and its `Bin\Release\x64\` holds the self-contained single file the installer packs, with no satellite folders beside it.

**Phase:** 5
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Write `modules/layout/msbuild/layout.props` and `layout.targets`. Done when: `dotnet build -c Debug` fills `Bin\Debug\x64\` and `dotnet publish -c Release` leaves only the executable in `Bin\Release\x64\`.

- [ ] Set `BaseIntermediateOutputPath` and `BaseOutputPath` under `$(ResoluteRepoRoot)Obj\$(MSBuildProjectName)\` in `modules/layout/msbuild/layout.props` (MSBuild common project properties doc), so no project keeps a `bin\` or `obj\` of its own. Done when: a clean fixture build creates no `src\*\bin` or `src\*\obj`.
- [ ] Set `AppendTargetFrameworkToOutputPath` and `AppendRuntimeIdentifierToOutputPath` to `false`, and `OutputPath` to `$(ResoluteRepoRoot)Bin\Debug\$(ResoluteArch)\` for the executable project in Debug, with `ResoluteArch` mapped from `RuntimeIdentifier` (`win-x64` to `x64`, `win-arm64` to `arm64`). Done when: the fixture's Debug exe is at `Bin\Debug\x64\`. Cheaper substitute: a literal `x64`.
- [ ] Send test projects (`IsTestProject` true) to `Bin\Tests\$(Configuration)\$(ResoluteArch)\`. Done when: the fixture's test assembly is not under `Bin\Debug\x64\`.
- [ ] Keep the Release build output under `Obj\` and set `PublishDir` to `$(ResoluteRepoRoot)Bin\Release\$(ResoluteArch)\` for the executable project, so the published single file is the only thing in that folder. Done when: after `dotnet publish -c Release`, `layout-check.py` (§7) finds only the executable there.
- [ ] Refuse a Release publish that emits more than the executable, with an `<Error>` in `layout.targets` after `Publish` naming the extra files, so turning off `PublishSingleFile` fails loudly (Berth `scripts\publish.ps1` makes the same check today). Done when: the fixture with `PublishSingleFile` false fails naming its first extra file. Cheaper substitute: deleting the extra files, which ships a broken build.
- [ ] Clean `Bin\Release\<arch>\` before publish so a renamed executable never leaves its old file behind. Done when: renaming the fixture's `AssemblyName` leaves one file.
- [ ] Add `scripts/tests/test_layout_msbuild.py` building Debug, publishing Release and running `layout-check.py` on each. Done when: it passes.
- [ ] Commit: `layout: the MSBuild adapter`

**Test checkpoint:** `bosun run -- python -m unittest scripts.tests.test_layout_msbuild` passes, and fails when the extra-file refusal is removed and the fixture publishes with `PublishSingleFile` false.

## 9. Identity Module: product.json Schema and Validator

One file holds who made the program and where its links go, so the exe, the About box, the installer and winget never disagree.

**Phase:** 5
**Needs:** none
**Surface:** no

**Build order:**

1. Write `modules/identity/product.schema.json` and the validator. Done when: a valid file passes and each bad field is refused by name.

- [ ] Define `modules/identity/product.schema.json`: `name`, `exe`, `publisher` (default `Rizonesoft`), `copyright` (with `{year}` filled at build), `description`, `links` with `homepage`, `support`, `repository`, `releaseNotes` and `updatesFeed`, and `icon` (a path under `brand/` or `assets/`). Done when: the schema documents each field in one line.
- [ ] Add `scripts/product_config.py check <consumer>` validating `product.json`, refusing a non-`https` link and an `icon` path that does not exist. Done when: each refusal exits 2 naming the field. Cheaper substitute: accepting any string, which ships a dead link.
- [ ] Write `modules/identity/README.md` naming every consumer of each field: version info (§10), product constants for the About box (§10), `installer.json` (D03 T01 §5), winget (D03 T01 §12). Done when: every field has at least one named consumer.
- [ ] Add `scripts/tests/test_product_config.py` with a valid fixture and one fixture per refusal. Done when: it passes.
- [ ] Commit: `identity: the product.json schema and validator`

**Test checkpoint:** `python -m unittest scripts.tests.test_product_config` passes, and fails when the `https` check is removed.

## 10. Identity Adapters: Version Strings and Constants

The executable's company, product and copyright strings, and the constants code reads for its About box and links, are generated from `product.json`.

**Phase:** 5
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Write the CMake and MSBuild identity adapters. Done when: both fixtures' version info shows `product.json`'s publisher and name.

- [ ] Fill `CompanyName`, `ProductName`, `LegalCopyright` and `FileDescription` in the generated `version.rc` (§5) from `product.json` in `modules/identity/cmake/identity.cmake`, reconfiguring when the file changes. Done when: the C++ fixture's `VersionInfo.CompanyName` equals `publisher`.
- [ ] Generate `resolute/product_info.h` into the build tree with `constexpr` name, version and link strings. Done when: the C++ fixture prints `homepage` from the header. Cheaper substitute: links typed in source, a second copy.
- [ ] Set `Company`, `Product`, `Copyright`, `Description` and `AssemblyTitle` from `product.json` in `modules/identity/msbuild/identity.props` (MSBuild assembly attribute properties doc). Done when: the .NET fixture's `VersionInfo.CompanyName` equals `publisher`.
- [ ] Generate `ProductInfo.g.cs` into `$(IntermediateOutputPath)` as an `internal static class ProductInfo` with the same strings, added to `Compile` before `CoreCompile`. Done when: the .NET fixture prints `ProductInfo.Homepage`.
- [ ] Fail the build naming the field when `product.json` fails `scripts/product_config.py check` (§9). Done when: a fixture with an `http` link fails naming `links.homepage`.
- [ ] Add `scripts/tests/test_identity_adapters.py` building both fixtures and reading the version info and printed constants back. Done when: it passes.
- [ ] Commit: `identity: the CMake and MSBuild adapters`

**Test checkpoint:** `bosun run -- python -m unittest scripts.tests.test_identity_adapters` passes, and fails when `product.json` is removed from the CMake configure dependencies.

## 11. Berth Adopts Version, Layout and Identity

Berth is the .NET pilot: it names its modules and drops its hand-typed version, its `bin\`/`obj\` folders and its `artifacts\` copy step.

**Phase:** 5
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Move `D:\GitHub\Berth` onto the modules. Done when: from a clean clone, `dotnet publish -c Release` leaves only `berth.exe` in `Bin\Release\x64\` and `git status` is clean.

- [ ] Add `D:\GitHub\Berth\sdk.json` with the current SDK line, `"language": "dotnet"` and `"modules": ["version", "layout", "identity"]` (`installer` joins in D03 T01 §16). Done when: `scripts/sdk_modules.py resolve D:\GitHub\Berth` prints the three.
- [ ] Import `Resolute.props` and `Resolute.targets` from `Directory.Build.props` and a new `Directory.Build.targets`, and remove `<Version>0.1.0</Version>`. Done when: `dotnet msbuild src\Berth\Berth.csproj -getProperty:Version` prints `VERSION`'s value.
- [ ] Add `D:\GitHub\Berth\VERSION` holding `0.1.0` and `D:\GitHub\Berth\product.json` with Berth's name, `berth.exe`, `assets/icon/berth.ico` and its links. Done when: `scripts/product_config.py check D:\GitHub\Berth` exits 0.
- [ ] Reduce `scripts\publish.ps1` to `dotnet publish -c Release` plus the `.sha256` sidecar written into `Dist\`, dropping `artifacts\`. Done when: `Dist\berth.exe.sha256` matches `Bin\Release\x64\berth.exe`. Cheaper substitute: keeping the staging copy into `artifacts\`, a second output folder.
- [ ] Replace `bin/`, `obj/` and `artifacts/` in `.gitignore` with `Bin/`, `Obj/` and `Dist/`, and update every doc and script naming the old paths (`rg "artifacts[\\/]berth|bin[\\/](Debug|Release)" D:\GitHub\Berth`). Done when: the search finds nothing.
- [ ] Run Berth's own suite (`bosun run -- pwsh scripts\check-all.ps1`) on the new shape. Done when: it passes with test assemblies under `Bin\Tests\`.
- [ ] Commit: `build: Resolute-SDK version, layout and identity modules` (in `D:\GitHub\Berth`)

**Test checkpoint:** in `D:\GitHub\Berth`, `python <sdk>\scripts\layout-check.py . Release` exits 0 after `dotnet publish -c Release`, and `(Get-Item Bin\Release\x64\berth.exe).VersionInfo.CompanyName` prints `product.json`'s `publisher`.

## 12. Launcher Adopts Version, Layout and Identity

The launcher is the C++ pilot: it already builds to `Bin/<Config>`, and gains the architecture folder, `Obj\`, `VERSION` and `product.json`.

**Phase:** 5
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Move `D:\GitHub\Resolute` onto the modules. Done when: a clean configure and build puts `Resolute.exe` alone in `Bin\Release\x64\`.

- [ ] Add `"language": "cpp"` and `"modules": ["toolchain-cpp", "ui", "version", "layout", "identity"]` to `D:\GitHub\Resolute\sdk.json`. Done when: `scripts/sdk_modules.py resolve D:\GitHub\Resolute` prints the five.
- [ ] Move `VERSION 0.1.0` out of `project()` (`CMakeLists.txt:9`) into `D:\GitHub\Resolute\VERSION`, and remove the `CMAKE_RUNTIME_OUTPUT_DIRECTORY_*` lines (`CMakeLists.txt:30-31`) the layout module now owns. Done when: `rg "RUNTIME_OUTPUT_DIRECTORY|VERSION 0" CMakeLists.txt` finds nothing.
- [ ] Change the presets' `binaryDir` to `${sourceDir}/Obj/${presetName}`. Done when: a clean build creates no `build\`.
- [ ] Add `D:\GitHub\Resolute\product.json` and call `resolute_add_version_info(Resolute)`. Done when: `(Get-Item Bin\Release\x64\Resolute.exe).VersionInfo.ProductName` prints the launcher's name.
- [ ] Update `.gitignore`, the launcher's `scripts/build.ps1` and every doc naming `Bin/Release` or `build/` (`rg "Bin[\\/](Debug|Release)[\\/][^x]|build[\\/](debug|release)"`). Done when: the search finds nothing.
- [ ] Run the launcher's suite through `bosun run --`. Done when: it passes.
- [ ] Commit: `build: Resolute-SDK version, layout and identity modules` (in `D:\GitHub\Resolute`)

**Test checkpoint:** in `D:\GitHub\Resolute`, `python <sdk>\scripts\layout-check.py . Release` exits 0 after a Release build, and fails when a stray `.pdb` is copied into `Bin\Release\x64\`.

## 13. The SDK Adopts Its Own Version, Layout and Identity

The SDK holds itself to the shape it gives every program: one `VERSION` checked by the same tool, its standalone build in `Obj\` with test executables in `Bin\Tests\`, and a `product.json` its own setup (D03 T02 §6) and `sdk doctor` read.

**Phase:** 5
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Move the SDK's standalone build (D00 T01 §1) onto `Obj\` and `Bin\Tests\`. Done when: a clean `cmake --preset debug` and build leaves no `build\` and every test executable under `Bin\Tests\Debug\x64\`.
2. Add the SDK's `product.json`. Done when: `scripts/product_config.py check .` exits 0.

- [ ] Change `binaryDir` in the SDK's `CMakePresets.json` (D00 T01 §1) to `${sourceDir}/Obj/${presetName}`, including the `asan` preset (D00 T01 §11). Done when: `rg '"binaryDir": "\$\{sourceDir\}/build' CMakePresets.json` finds nothing.
- [ ] Include `modules/layout/cmake/layout.cmake` from the SDK's root `CMakeLists.txt` and mark every test target with `resolute_test_executable()` (§7). Done when: after `ctest --preset debug`, `Bin\Tests\Debug\x64\` holds the suite and `Bin\Release\` does not exist, since the SDK ships no executable of its own.
- [ ] Point `.conclave/lsp.json`'s `--compile-commands-dir` and every script and doc naming `build/debug` or `build\release` at `Obj/<preset>` (`rg "build[\\/](debug|release|asan)"`). Done when: the search finds nothing outside `docs/reviews/`. Cheaper substitute: a `build` junction to `Obj`, a second path to the same tree.
- [ ] Add `product.json` at the SDK root: name `Resolute SDK`, publisher `Rizonesoft`, the MIT copyright, `brand/` icon, and links to the repository, `README.md`, releases and the SDK's updates feed (D03 T02 §12). Done when: `scripts/product_config.py check .` exits 0.
- [ ] Run `scripts/release-version.py check . --watch shared/ cmake/ modules/ msbuild/ toolchain.json` (§4) from the SDK's gate script (D00 T01 §4). Done when: a fixture commit changing `modules/` with an unchanged `VERSION` fails the gate naming `VERSION`.
- [ ] Replace `build/` with `Bin/` and `Obj/` in the SDK's `.gitignore`, keeping `reskit/`. Done when: `git status --short` is empty after a clean build and test run.
- [ ] Commit: `sdk: the SDK builds to its own layout, version and identity`

**Test checkpoint:** `python scripts/layout-check.py . Debug` exits 0 after `bosun run -- reskit\cmake\bin\ctest.exe --preset debug`, and fails when one test target loses `resolute_test_executable()`.

## 14. Rollout of the Release Modules to Every Consumer

Once both pilots hold, every other program on the SDK moves the same way, by a script the session runs, never by hand per repository and never left to the operator.

**Phase:** 5
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Write `scripts/release-rollout.py`. Done when: a dry run over every consumer prints the change it would make to each and the reason it would skip any.
2. Run it and ship each consumer. Done when: every consumer passes `layout-check.py` and is pushed.

- [ ] Write `scripts/release-rollout.py --dry-run` finding every repository with an `sdk.json` under `D:\GitHub\Resolute_Bin\` plus `D:\GitHub\Busview`, and printing per repository its `language`, its current version source (`project(VERSION)`, `<Version>` or none) and its current output folders. Done when: the dry run lists all 78 tools and Busview with no write.
- [ ] Make the script write, per repository, `VERSION` from the version it found (`0.1.0` when none), `product.json` from the tool's `brand/` name and icon with the suite's publisher and links, and `"language"` and `"modules"` in `sdk.json` (`toolchain-cpp`, `ui` only when the tool links `ResoluteUI_static`, `version`, `layout`, `identity`). Each file is written to a temporary file and then replaced. Done when: a fixture repository gets all three and `scripts/product_config.py check` exits 0 on it. Cheaper substitute: one shared `product.json` copied unchanged, which names every tool alike.
- [ ] Make the script remove what the modules now own: `project(VERSION)`, `CMAKE_RUNTIME_OUTPUT_DIRECTORY_*`, `<Version>`, and `build/` binary directories in presets, replaced by `Obj/${presetName}`, as §12 did by hand for the launcher. Done when: `rg "RUNTIME_OUTPUT_DIRECTORY|binaryDir\": \"\$\{sourceDir\}/build"` finds nothing in the fixture.
- [ ] Skip, with a named reason, a repository with uncommitted changes or one whose build fails before the change, and never write to it. Done when: a dirty fixture is reported as skipped and left byte for byte as it was. Cheaper substitute: stashing the operator's work, which can lose it.
- [ ] Run the script, then per repository build Release, run `layout-check.py`, run its suite through `bosun run --`, commit `build: Resolute-SDK version, layout and identity modules` and push, checking `git status -sb` reads `## main...origin/main`. Done when: the script's summary lists every consumer as shipped or skipped with its reason.
- [ ] File each skipped repository in `todo/findings.md` with its path and reason. Done when: the count of findings equals the count of skips.
- [ ] Commit: `release: roll the release modules out to every consumer`

**Test checkpoint:** `python scripts/release-rollout.py --verify` exits 0 when every consumer's `sdk.json` names `version`, `layout` and `identity` and its Release build passes `layout-check.py`, and exits 1 naming the first that does not.

## 15. Updates Module: the .NET Notify-Only Update Check

A .NET program gets the same notify-only update check the C++ library has (D03 T01 §14): the same feed, the same signature check, the same throttle and dismissal, so Berth learns of a new release exactly as a C++ tool does. It never downloads or installs anything (operator, 2026-11-18).

**Phase:** 5
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Write `modules/updates/msbuild/` and its C# source. Done when: a fixture console consumer declaring `updates` reports a newer fixture feed and reports nothing for an equal or older one.
2. Share the test vectors with the C++ check. Done when: both clients pass the same fixture feeds.

- [ ] Add `modules/updates/msbuild/updates.props` adding `modules/updates/dotnet/*.cs` to the consumer's `Compile` items as `internal` source, so no package feed is needed. Done when: the fixture compiles `Resolute.Updates.UpdateCheck` only when `updates` is declared.
- [ ] Write `UpdateCheck.CheckAsync` fetching `ProductInfo.UpdatesFeed` (§10) for the selected channel and its `.sig` with `HttpClient`, at most once per 24 hours, returning no result on any network or parse failure. Done when: an offline fixture run returns no result and logs one line. Cheaper substitute: a feed URL typed in the consumer.
- [ ] Verify the feed's Ed25519 signature with .NET 11's built-in `System.Security.Cryptography` Ed25519 type against the public key embedded from `installer/feed/feed-ed25519.pub` (D03 T01 §13), and accept only `releaseUrl` values on `rizonesoft.com`. Done when: a tampered fixture feed returns no result and logs the refusal. Cheaper substitute: trusting HTTPS alone, or a third-party crypto package.
- [ ] Compare versions against `ProductInfo.Version`, report a yanked running version with its reason even when dismissed, and keep the dismissed version and last-check time in a small JSON state file the consumer names, written to a temporary file and then replaced. Done when: a dismissed version is never reported again, a newer one is, and the state reads back after restart.
- [ ] Expose `Enabled` and `Channel` (`Stable` default, `Beta`) as inputs the consumer binds to its own settings, with no request made when `Enabled` is false. Done when: the fixture with `Enabled` false makes no request.
- [ ] Move the fixture feeds (newer, equal, older, yanked, tampered, malformed) to `installer/feed/fixtures/` and run them from both `scripts/tests/test_updates_dotnet.py` and the C++ `ctest -L update` suite (D03 T01 §14). Done when: both pass on the same files. Cheaper substitute: a fixture set per client, which lets the two drift.
- [ ] Write `modules/updates/README.md`: what the module does and does not do, and that the consumer draws the notice in its own UI ("View release", "Dismiss"), as the C++ tools do with the library's notice control. Done when: the file names every input and result.
- [ ] Commit: `updates: the .NET notify-only update check`

**Test checkpoint:** `bosun run -- python -m unittest scripts.tests.test_updates_dotnet` passes all six shared fixtures, and fails when the signature check is removed (the tampered feed is then reported).

## Verification

- Every consumer under `D:\GitHub\Resolute_Bin\` declares its modules and passes `layout-check.py` (`python scripts/release-rollout.py --verify`).
- The SDK's own build passes `layout-check.py`, and its `VERSION` is checked by the same `release-version.py` as every program.
- Berth and the launcher each build from a clean clone to `Bin\<Config>\x64\`, `Obj\` and `Dist\`, `layout-check.py` passes on both, and `git status --short` is empty after the build.
- Each executable's file version, product name and company equal its `VERSION` and `product.json`.
- Removing `identity` from either pilot's `sdk.json` removes the generated constants and the build fails where code reads them, proving modules are opt-in.
- `python scripts/todo-graph.py validate` and `python scripts/todo-graph.py plan --check` pass.
