# RayLink b73 on Apple Silicon

This branch combines the Apple renderer and SwiftUI launcher with RayLink b73 gameplay and networking.
Use your own clean Anomaly 1.5.3 install. The repository excludes game archives, saves, local settings and compiled apps.
The native launcher is part of the Apple port. The Windows launcher is a separate project.

A Russian step-by-step guide, from a clean Mac to a running client and back to a clean Mac
(uninstall included), is in [SETUP-FROM-SCRATCH.md](SETUP-FROM-SCRATCH.md).

## First build

Use an Apple Silicon Mac, full Xcode with the macOS SDK, CMake 3.28 or newer, Ninja, Git and Python 3.
The development machine used Xcode 27.3. Clone with Git so that the pinned submodules are available.
Allow space for the build and up to 17 GB for the game data copy.

```bash
git clone --branch raylink-b73 https://github.com/punxi99/stalker-anomaly-arm64.git raylink-mac
cd raylink-mac
tools/raylink-mac.sh data "/absolute/path/to/Anomaly"
tools/raylink-mac.sh build
open build/raylink/RayLink.app
```

The data command needs the directory containing `db`, `gamedata` and `fsgame.ltx`. It copies the installation
into `build/raylink/Anomaly` once, using an APFS clone when possible. It overlays only the pinned RayLink-Coop
`gamedata` files and refuses to replace an existing staging directory. The original installation stays intact.

The build command updates the native submodules, configures `macos-arm64-release` with
`ANOMALY_BUILD_ALL_MODULES`, `RAYLINK_COOP` and `RAYLINK_GAME` enabled, builds the `anomaly` target,
then packages and ad-hoc signs the local app. Adjust parallelism with `JOBS=4 tools/raylink-mac.sh build`.
The app keeps the staged data's absolute path. After moving the checkout, reconfigure with a fresh CMake build
directory and rebuild. For a moved data folder under the same checkout, restore it at `build/raylink/Anomaly`
and run `tools/raylink-mac.sh package` to repackage the built app.

The app uses the Apple port's normal state location. Back up your saves before trying a new engine revision.
For an isolated run, set `ANOMALY_STATE_ROOT` and `ANOMALY_DATA_ROOT` explicitly when starting the executable directly.

## Update the local client

Close the app and commit local work first. This keeps the staged game data and reuses compiled objects.

```bash
git switch raylink-b73
git pull --ff-only origin raylink-b73
tools/raylink-mac.sh build
```

To reproduce the first snapshot, use `git switch --detach raylink-b73-mac-v1` before building.
Return to the moving branch with `git switch raylink-b73`.

## Bring in upstream changes

Add the Apple upstream once in a new clone. Review incoming changes in a topic branch.

```bash
git remote add upstream https://github.com/Reidond/stalker-anomaly-arm64.git
git fetch upstream main
git switch -c update/apple-main raylink-b73
git merge --no-ff --no-commit upstream/main
```

Resolve any conflicts, review the staged changes, build, and check the launcher, menu, repeated save loads,
window transitions and render scale across both presets. Commit the reviewed merge and fast-forward
`raylink-b73` to the tested branch before pushing it. Use `git merge --abort` to abandon a pending merge.

| Component | Revision used here | How to update |
| --- | --- | --- |
| [Apple port](https://github.com/Reidond/stalker-anomaly-arm64) | `316e17fab03f7d0533c5c8c0380d237e67ea2d5e` | Merge upstream on a topic branch. |
| [RayLink-Engine](https://github.com/stormie-labs/RayLink-Engine) | `d93cb50cddead4ecfb1858665d47d0975586f3c3` | Compare the b73 tree with the target version in a separate clone. Port the relevant changes to xrCoop and gameplay hooks. |
| [RayLink-Coop](https://github.com/stormie-labs/RayLink-Coop) | `070dc7d5a5fd1504f6781e21ea8ec9aeb740b41d` | Update the pin in the script together with the engine, then stage from clean data in a new checkout. |

The engine and co-op repositories have separate Git histories. Check the build number, protocol, content manifest
and save compatibility together before moving beyond b73. Protocol 37 loopback tests cover the local session.
A live session with a Windows peer remains unverified.

## Changes and checks

- The b73 integration keeps Apple-specific platform code and addresses load-time failures in animation state and ALife initialization.
  Quickload now drains pending object destruction while rendering is paused.
- RayLink menu bindings, texture dimensions, clipping and text rendering restore the co-op interface on Retina displays.
- Borderless mode uses the current display bounds and drawable size. Both graphics presets keep the selected render scale.
- The [network core PR](https://github.com/stormie-labs/RayLink-Engine/pull/3) and [graphics and window PR](https://github.com/Reidond/stalker-anomaly-arm64/pull/54)
  contain the independently reviewable upstream changes and test instructions.

Keep the upstream [license](../License.txt) and third-party notices when redistributing sources. The engine is for noncommercial use.
