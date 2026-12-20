#!/usr/bin/env bash
# package-m5.sh — M5 packaging pipeline (REL-01): RayLink.app + staged Anomaly game data.
#
# Builds the macOS deliverable of RayLink b73 on the apple port:
#   staging/
#     RayLink.app/            the bundle: Contents/MacOS/<exe>, Contents/Resources/overlay (Monolith
#                             overlay + coop engine gamedata), Info.plist, icon
#     Anomaly/                the game data root: a copy of the Anomaly 1.5.3 install with the coop
#                             core gamedata layer (coop-b73) applied on top (loose gamedata wins over
#                             the bundled overlay, same priority as the Windows "Core" MO2 part)
#     package-m5-report/      coop-compat audit, bundle manifest (SHA-256), plan/verification notes
#     README-MAC.txt          how to point the app at Anomaly/ (one-time)
#
# The engine binary paths depend on the M1-A build, which is still pending: everything is parameterized
# in the header below with autodetection. The script is idempotent (rsync deltas for the ~17 GB game
# data, the bundle is rebuilt from scratch) and needs no Xcode; after a green M1-A build one command:
#   ../package-m5.sh            (or:  cmake --build --preset macos-arm64 && ../package-m5.sh)
#
# Usage: package-m5.sh [--dry-run] [--stage DIR] [--skip-data] [--no-sign] [--clean] [-h]
#   --dry-run    run every step except copying binaries and game data; print the plan
#   --stage DIR  staging root (default: <repo root>/staging-m5)
#   --skip-data  reuse the staged Anomaly/ as is (no rsync of the 16 GB source tree)
#   --no-sign    skip the best-effort ad-hoc codesign
#   --no-binaries  stage the data and the bundle shell without the engine binary (pre-M1-A staging)
#   --engine-overlay  layer the older engine-b73/gamedata over the port overlay (default off: apple's
#                     overlay is a newer superset; see docs/m5-packaging.md)
#   --clean      remove the staging root first
#
# Read-only inputs: anomaly/ (Anomaly 1.5.3), coop-b73/ (coop core gamedata + fomod), engine-b73/
# (coop engine gamedata layer), apple/gamedata (Monolith overlay), apple build products.

set -euo pipefail

# ---------------------------------------------------------------- configuration (overridable via env) --
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="${RAYLINK_ROOT:-$(cd "$SCRIPT_DIR/../.." && pwd)}"      # .../raylink-mac (script lives in apple/tools)

ANOMALY_DIR="${ANOMALY_DIR:-$REPO_ROOT/anomaly}"                    # Anomaly 1.5.3 install (read-only)
COOP_DIR="${COOP_DIR:-$REPO_ROOT/coop-b73}"                         # RayLink-Coop b73 (read-only)
ENGINE_DIR="${ENGINE_DIR:-$REPO_ROOT/engine-b73}"                   # RayLink-Engine b73 (read-only)
APPLE_DIR="${APPLE_DIR:-$REPO_ROOT/apple}"                          # the apple port repo
BUILD_PRESET="${BUILD_PRESET:-macos-arm64}"                         # cmake --preset name

STAGE_DIR="${STAGE_DIR:-$REPO_ROOT/staging-m5}"                     # packaging output
APP_NAME="RayLink.app"
EXECUTABLE_NAME="anomaly"                                           # CFBundleExecutable / binary name
BUNDLE_ID="${RAYLINK_BUNDLE_ID:-com.andriishafar.anomaly}"          # keep the port's id: the AnomalyDataRoot
                                                                    # preference (NSUserDefaults) carries over
DATA_DIR_NAME="Anomaly"                                             # staged game data root next to the bundle

# The engine bundle produced by `cmake --build --preset macos-arm64` (target `anomaly`, MACOSX_BUNDLE):
#   build/<preset>/src/Platform/App/anomaly.app
# Autodetected below; override with ANOMALY_APP=/path/to/anomaly.app if it moves.
ANOMALY_APP="${ANOMALY_APP:-}"

# --------------------------------------------------------------------------- state / helpers --
DRY_RUN=0; SKIP_DATA=0; DO_CLEAN=0; DO_SIGN=1; ENGINE_OVERLAY=0; NO_BIN=0
REPORT_DIR="$STAGE_DIR/package-m5-report"
LOG_TAG="[m5]"

say()  { printf '%s %s\n' "$LOG_TAG" "$*"; }
warn() { printf '%s WARN: %s\n' "$LOG_TAG" "$*" >&2; }
die()  { printf '%s ERROR: %s\n' "$LOG_TAG" "$*" >&2; exit 1; }
run()  { if [ "$DRY_RUN" = 1 ]; then say "[dry-run] $*"; else "$@"; fi; }

count_files() { find "$1" -type f 2>/dev/null | wc -l | tr -d ' '; }
dir_size()    { du -sh "$1" 2>/dev/null | cut -f1; }

# ----------------------------------------------------------------------------------------------- args --
while [ $# -gt 0 ]; do
    case "$1" in
        --dry-run) DRY_RUN=1 ;;
        --stage)   shift; STAGE_DIR="${1:?--stage needs a value}"; REPORT_DIR="$STAGE_DIR/package-m5-report" ;;
        --skip-data) SKIP_DATA=1 ;;
        --no-sign) DO_SIGN=0 ;;
        --no-binaries) NO_BIN=1 ;;
        --engine-overlay) ENGINE_OVERLAY=1 ;;
        --clean)   DO_CLEAN=1 ;;
        -h|--help) sed -n '2,30p' "${BASH_SOURCE[0]}"; exit 0 ;;
        *) die "unknown option: $1 (see --help)" ;;
    esac
    shift
done

if [ "$DO_CLEAN" = 1 ]; then
    say "clean: removing $STAGE_DIR"
    rm -rf "$STAGE_DIR"
fi

say "M5 packaging (REL-01): RayLink b73 -> macOS ARM64 .app"
[ "$DRY_RUN" = 1 ] && say "DRY RUN — nothing under the staging data/binary paths will be copied"

# -------------------------------------------------------------------------- 1. detect & validate inputs --
say "Step 1: detect inputs"
for d in "$ANOMALY_DIR" "$COOP_DIR/gamedata" "$APPLE_DIR/gamedata"; do
    [ -d "$d" ] || die "not found: $d (override via ANOMALY_DIR/COOP_DIR/APPLE_DIR)"
done
ANOMALY_GAMEDATA="$ANOMALY_DIR/gamedata"
[ -d "$ANOMALY_GAMEDATA" ] || die "no gamedata/ in $ANOMALY_DIR — not an Anomaly install root"
COOP_CORE_GAMEDATA="$COOP_DIR/gamedata"          # Windows "Anomaly Coop - Core" part (highest priority)
COOP_ENGINE_GAMEDATA="$ENGINE_DIR/gamedata"      # Windows "Anomaly Coop - Engine" gamedata layer
HAVE_ENGINE_GAMEDATA=0
if [ -d "$COOP_ENGINE_GAMEDATA" ]; then HAVE_ENGINE_GAMEDATA=1; fi

# RayLink build number (apple/src/xrCore/raylink_build.h, RAYLINK_BUILD 73 -> version 0.73.0)
RAYLINK_BUILD=0
RAYLINK_BUILD_H="$APPLE_DIR/src/xrCore/raylink_build.h"
if [ -f "$RAYLINK_BUILD_H" ]; then
    RAYLINK_BUILD="$(sed -n 's/^#define RAYLINK_BUILD \([0-9][0-9]*\)$/\1/p' "$RAYLINK_BUILD_H" | head -1)"
    [ -n "$RAYLINK_BUILD" ] || RAYLINK_BUILD=0
fi
RAYLINK_VERSION="0.${RAYLINK_BUILD:-0}.0"
say "  RayLink build: b${RAYLINK_BUILD:-?} (version $RAYLINK_VERSION, protocol 37)"

# Engine binary: the M1-A build product (target `anomaly` -> .app bundle). Preferred location first,
# then the newest anomaly.app anywhere in apple/build. Missing is fatal only outside --dry-run.
detect_app() {
    local preferred="$APPLE_DIR/build/$BUILD_PRESET/src/Platform/App/anomaly.app"
    if [ -d "$preferred" ]; then printf '%s' "$preferred"; return; fi
    local found
    found="$(find "$APPLE_DIR/build" -maxdepth 6 -type d -name anomaly.app -exec stat -f '%m %N' {} + 2>/dev/null \
             | sort -rn | head -1 | cut -d' ' -f2-)"
    [ -n "$found" ] && printf '%s' "$found"
}
if [ -z "$ANOMALY_APP" ]; then ANOMALY_APP="$(detect_app || true)"; fi
APP_BIN_DIR="$ANOMALY_APP/Contents/MacOS"
HAVE_BIN=0
if [ -n "$ANOMALY_APP" ] && [ -f "$APP_BIN_DIR/$EXECUTABLE_NAME" ]; then HAVE_BIN=1; fi
if [ "$HAVE_BIN" = 1 ]; then
    say "  engine bundle: $ANOMALY_APP"
elif [ "$NO_BIN" = 1 ]; then
    warn "--no-binaries: building the data staging and the bundle shell without the engine binary (M1-A pending)"
elif [ "$DRY_RUN" = 1 ]; then
    warn "engine binary not found yet (M1-A pending) — dry-run continues, binary steps stay in the plan"
else
    die "engine binary not found (expected $APPLE_DIR/build/$BUILD_PRESET/src/Platform/App/anomaly.app after M1-A); set ANOMALY_APP=<path> or use --no-binaries"
fi

# App icon: the generated icns from the build tree, else the repo fallback png (converted without Xcode).
ICON_ICNS="$(find "$APPLE_DIR/build" -maxdepth 4 -type f -name AppIcon.icns 2>/dev/null | head -1 || true)"
ICON_FALLBACK="$APPLE_DIR/platform/icon/fallback.png"

say "  anomaly data:    $ANOMALY_DIR ($(count_files "$ANOMALY_DIR") files, $(dir_size "$ANOMALY_DIR"))"
say "  coop core layer: $COOP_CORE_GAMEDATA ($(count_files "$COOP_CORE_GAMEDATA") files)"
if [ "$HAVE_ENGINE_GAMEDATA" = 1 ]; then
    say "  coop engine layer: $COOP_ENGINE_GAMEDATA ($(count_files "$COOP_ENGINE_GAMEDATA") files)"
else
    warn "engine-b73/gamedata not found — bundling the Monolith overlay only"
fi
say "  staging:         $STAGE_DIR"

# --------------------------------------------------------------------- 2. audit coop_compat_* (R9/NET-03) --
# Platform-path audit of the coop compatibility files: literal backslashes, drive letters, the Windows
# registry, Win32 loader APIs. Read-only; the report is written even on a dry run.
say "Step 2: audit coop_compat_* (platform paths / backslashes / registry)"
COMPAT_FILES="$(find "$COOP_DIR/gamedata" -type f -iname '*compat*' | sort)"
[ -n "$COMPAT_FILES" ] || warn "no *compat* files found under $COOP_DIR/gamedata"
AUDIT_PATTERNS='\\\\|[A-Za-z]:\\\\|HKEY|HKLM|RegOpen|RegQuery|RegCreate|RegSetValue|GetModuleFileName|LoadLibrary'
AUDIT_TOTAL=0
mkdir -p "$REPORT_DIR"
AUDIT_OUT="$REPORT_DIR/coop-compat-audit.txt"
{
    echo "# coop_compat_* platform-path audit (RayLink-Mac M5, $(date -u '+%Y-%m-%d %H:%M:%SZ'))"
    echo "# patterns: backslash, C:\\, HKEY/HKLM/RegOpen/RegQuery/RegCreate, GetModuleFileName, LoadLibrary"
    echo "# source: $COOP_DIR/gamedata (read-only)"
    echo
    for f in $COMPAT_FILES; do
        rel="${f#"$COOP_DIR"/}"
        hits="$(grep -inE "$AUDIT_PATTERNS" "$f" || true)"
        n="$(printf '%s' "$hits" | grep -c . || true)"
        echo "== $rel — $n hit(s)"
        [ -n "$hits" ] && printf '%s\n' "$hits"
        echo
        AUDIT_TOTAL=$((AUDIT_TOTAL + n))
    done
    echo "# summary: $AUDIT_TOTAL hit(s) in coop_compat_* files"
} > "$AUDIT_OUT"
say "  coop_compat_* platform-path hits: $AUDIT_TOTAL (report: $AUDIT_OUT)"

# Bonus context for the report: the whole coop gamedata layer (not only the compat files).
# Each grep may legitimately match nothing (rc 1); "|| true" keeps set -e/pipefail from aborting.
ALL_BS="$(grep -rlE '\\\\' "$COOP_DIR/gamedata" 2>/dev/null | wc -l | tr -d ' ' || true)"
ALL_BS_LINES="$(grep -rnE '\\\\' "$COOP_DIR/gamedata" 2>/dev/null | wc -l | tr -d ' ' || true)"
ALL_REG="$(grep -rniE 'HKEY|HKLM|RegOpen|RegQuery|RegCreate|RegSetValue' "$COOP_DIR/gamedata" 2>/dev/null | wc -l | tr -d ' ' || true)"
ALL_WINPATH="$(grep -rnE "[A-Za-z]:\\\\" "$COOP_DIR/gamedata" 2>/dev/null | wc -l | tr -d ' ' || true)"
say "  whole coop gamedata: $ALL_BS files with literal backslashes ($ALL_BS_LINES lines), $ALL_WINPATH windows drive paths, $ALL_REG registry refs"

# Case-collision check: the staged game data may sit on a case-insensitive volume.
CASE_CLASH="$(comm -12 \
    <(cd "$ANOMALY_DIR" && find . -type f | tr 'A-Z' 'a-z' | sort) \
    <(cd "$COOP_CORE_GAMEDATA" && find . -type f | tr 'A-Z' 'a-z' | sort) | wc -l | tr -d ' ')"
say "  case collisions anomaly vs coop core layer: $CASE_CLASH"

# --------------------------------------------------------------------- 3. stage the game data root (Anomaly/) --
say "Step 3: stage game data -> $STAGE_DIR/$DATA_DIR_NAME"
if [ "$SKIP_DATA" = 0 ]; then
    # rsync (openrsync on stock macOS) = idempotent delta copy; --delete keeps the copy faithful to the source.
    run rsync -a --delete "$ANOMALY_DIR/" "$STAGE_DIR/$DATA_DIR_NAME/"
    # Coop core layer on top: loose gamedata wins over the bundled overlay (same priority as the
    # Windows Core MO2 part). No --delete: it only adds/overwrites coop files.
    run rsync -a "$COOP_CORE_GAMEDATA/" "$STAGE_DIR/$DATA_DIR_NAME/gamedata/"
else
    say "  --skip-data: leaving $STAGE_DIR/$DATA_DIR_NAME as is"
    [ -d "$STAGE_DIR/$DATA_DIR_NAME" ] || die "--skip-data but no staged game data at $STAGE_DIR/$DATA_DIR_NAME"
fi

# --------------------------------------------------------------------------- 4. build the RayLink.app bundle --
say "Step 4: build $STAGE_DIR/$APP_NAME"
BUNDLE="$STAGE_DIR/$APP_NAME"
CONTENTS="$BUNDLE/Contents"
PLIST="$CONTENTS/Info.plist"
run rm -rf "$BUNDLE"
run mkdir -p "$CONTENTS/MacOS" "$CONTENTS/Resources"
if [ "$DRY_RUN" = 1 ]; then
    say "[dry-run] write $CONTENTS/PkgInfo (APPL????)"
else
    printf 'APPL????' > "$CONTENTS/PkgInfo"
fi

# PkgInfo + Info.plist (mirrors platform/macos/Info.plist.in of the port). $1 = "with-icon" adds CFBundleIconFile.
write_plist() {
    local icon_block=''
    if [ "${1:-}" = "with-icon" ]; then
        icon_block=$'\t<key>CFBundleIconFile</key>\n\t<string>AppIcon</string>\n'
    fi
    cat > "$PLIST" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>CFBundleDevelopmentRegion</key>
	<string>en</string>
	<key>CFBundleExecutable</key>
	<string>${EXECUTABLE_NAME}</string>
	<key>CFBundleIdentifier</key>
	<string>${BUNDLE_ID}</string>
	<key>CFBundleInfoDictionaryVersion</key>
	<string>6.0</string>
	<key>CFBundleName</key>
	<string>RayLink</string>
	<key>CFBundleDisplayName</key>
	<string>RayLink</string>
	<key>CFBundlePackageType</key>
	<string>APPL</string>
	<key>CFBundleShortVersionString</key>
	<string>${RAYLINK_VERSION}</string>
	<key>CFBundleVersion</key>
	<string>${RAYLINK_BUILD:-0}</string>
	<key>LSMinimumSystemVersion</key>
	<string>14.0</string>
	<key>LSApplicationCategoryType</key>
	<string>public.app-category.games</string>
	<key>NSHighResolutionCapable</key>
	<true/>
	<key>NSSupportsAutomaticGraphicsSwitching</key>
	<true/>
	<key>GCSupportsControllerUserInteraction</key>
	<true/>
${icon_block}</dict>
</plist>
PLIST
}
if [ "$DRY_RUN" = 1 ]; then
    say "[dry-run] write $PLIST (CFBundleExecutable=$EXECUTABLE_NAME, CFBundleIdentifier=$BUNDLE_ID, version $RAYLINK_VERSION)"
else
    write_plist
    say "  Info.plist written (id $BUNDLE_ID, version $RAYLINK_VERSION)"
fi

# 4a. engine binaries (skipped on --dry-run per the task): every Mach-O from the built bundle's MacOS,
# so future dylibs ride along. The Monolith overlay (apple/gamedata + coop engine layer) is rebuilt
# from sources below, never taken from the built bundle's Resources.
say "Step 5: engine binaries -> Contents/MacOS/"
if [ "$HAVE_BIN" = 1 ]; then
    if [ "$DRY_RUN" = 1 ]; then
        say "[dry-run] copy $APP_BIN_DIR/* -> $CONTENTS/MacOS/ ($(count_files "$APP_BIN_DIR") entries)"
    else
        ditto "$APP_BIN_DIR" "$CONTENTS/MacOS"
        say "  copied: $(ls "$CONTENTS/MacOS" | tr '\n' ' ')"
    fi
else
    say "  SKIPPED (no build yet) — after M1-A this copies Contents/MacOS from $APPLE_DIR/build/$BUILD_PRESET/src/Platform/App/anomaly.app"
fi

# 4b. overlay: the port's Monolith gamedata overlay (apple/gamedata). It is a newer superset of the
# engine-b73 gamedata layer (156 of 156 engine files exist there; 140 byte-identical, 16 where the
# apple tree carries port fixes — LuaJIT guards, callback registration), so layering the b73 files
# over it would REGRESS the port: off by default, opt-in with --engine-overlay.
say "Step 6: overlay -> Contents/Resources/overlay (Monolith overlay of the port)"
run mkdir -p "$CONTENTS/Resources/overlay"
run rsync -a "$APPLE_DIR/gamedata/" "$CONTENTS/Resources/overlay/"
if [ "$ENGINE_OVERLAY" = 1 ]; then
    # Overlapping paths (the older engine-b73 layer wins) are counted for the report, so nothing is silent.
    OVERLAP="$(comm -12 \
        <(cd "$APPLE_DIR/gamedata" && find . -type f | sort) \
        <(cd "$COOP_ENGINE_GAMEDATA" && find . -type f | sort) | wc -l | tr -d ' ')"
    say "  engine-b73 layer overwrites $OVERLAP overlay file(s) (--engine-overlay, not the default)"
    run rsync -a "$COOP_ENGINE_GAMEDATA/" "$CONTENTS/Resources/overlay/"
fi
if [ "$DRY_RUN" = 1 ]; then
    say "  overlay: $(count_files "$APPLE_DIR/gamedata") files (dry-run: counted from sources)"
else
    say "  overlay: $(count_files "$CONTENTS/Resources/overlay") files"
fi

# 4c. icon: generated AppIcon.icns if the build made one; otherwise make one from the repo fallback
# png with sips+iconutil (both ship with macOS, no Xcode needed).
say "Step 7: app icon"
if [ "$DRY_RUN" = 1 ]; then
    if [ -n "$ICON_ICNS" ]; then say "[dry-run] copy $ICON_ICNS -> $CONTENTS/Resources/AppIcon.icns"
    elif [ -f "$ICON_FALLBACK" ]; then say "[dry-run] generate AppIcon.icns from $ICON_FALLBACK (sips + iconutil)"
    else warn "no icon source found (build app_icon or platform/icon/fallback.png) — bundle ships without an icon"
    fi
else
    if [ -n "$ICON_ICNS" ]; then
        cp "$ICON_ICNS" "$CONTENTS/Resources/AppIcon.icns"
        write_plist with-icon
        say "  icon: $ICON_ICNS"
    elif [ -f "$ICON_FALLBACK" ]; then
        iconset="$STAGE_DIR/package-m5-report/AppIcon.iconset"
        mkdir -p "$iconset"
        for spec in "16 icon_16x16.png" "32 icon_16x16@2x.png" "32 icon_32x32.png" "64 icon_32x32@2x.png" \
                    "128 icon_128x128.png" "256 icon_128x256.png" "256 icon_256x256.png" "512 icon_512x512.png" "1024 icon_512x512@2x.png"; do
            size="${spec%% *}"; name="${spec#* }"
            sips -z "$size" "$size" "$ICON_FALLBACK" --out "$iconset/$name" >/dev/null
        done
        iconutil -c icns "$iconset" -o "$CONTENTS/Resources/AppIcon.icns"
        write_plist with-icon
        say "  icon: generated from fallback.png"
    else
        warn "no icon source — shipping without CFBundleIconFile"
    fi
fi

# -------------------------------------------------------------------------- 5. verify, sign, manifest --
say "Step 8: verification (REL-01) and manifest"
if [ "$HAVE_BIN" = 1 ] && [ "$DRY_RUN" = 0 ]; then
    EXE_PATH="$CONTENTS/MacOS/$EXECUTABLE_NAME"
    {
        echo "# bundle verification, $(date -u '+%Y-%m-%d %H:%M:%SZ')"
        echo "== file -L"; file -L "$CONTENTS/MacOS/"* 2>&1
        echo "== architecture"; lipo -archs "$EXE_PATH" 2>&1
        echo "== otool -L (external deps)"; otool -L "$EXE_PATH" 2>&1 | sed -n '2,40p'
    } > "$REPORT_DIR/bundle-verify.txt"
    file -L "$EXE_PATH" | grep -q arm64 || die "engine binary is not arm64: $(file -L "$EXE_PATH")"
    say "  arch: $(lipo -archs "$EXE_PATH" 2>/dev/null || echo '?'); verify report: $REPORT_DIR/bundle-verify.txt"
    if [ "$DO_SIGN" = 1 ] && command -v codesign >/dev/null 2>&1; then
        if codesign --force --deep --sign - "$BUNDLE" >/dev/null 2>&1; then
            say "  codesign: ad-hoc signature applied (local run; unsigned distribution is documented in docs/m5-packaging.md)"
        else
            warn "ad-hoc codesign failed (non-fatal)"
        fi
    fi
    {
        echo "# SHA-256, $(date -u '+%Y-%m-%d %H:%M:%SZ')"
        shasum -a 256 "$CONTENTS/MacOS/"* "$CONTENTS/Info.plist" 2>/dev/null
    } > "$REPORT_DIR/bundle-manifest.txt"
    say "  SHA-256 manifest: $REPORT_DIR/bundle-manifest.txt"
else
    say "  skipped in dry-run / without binaries — after M1-A: file/lipo/otool -L checks, ad-hoc codesign, SHA-256 manifest"
fi

# --------------------------------------------------------------------------------- 6. README for the player --
say "Step 9: README-MAC.txt (data root setup)"
if [ "$DRY_RUN" = 0 ]; then
    cat > "$STAGE_DIR/README-MAC.txt" <<README
RayLink (Anomaly Coop b73) for macOS ARM64 — M5 package.

Layout:
  RayLink.app   the game (Metal, arm64)
  Anomaly/      the game data (Anomaly 1.5.3 + RayLink coop core gamedata)

First run — point the app at the Anomaly folder (any one):
  1. In the launcher (first screen of the app), select the game folder; or
  2. Terminal:  defaults write $BUNDLE_ID AnomalyDataRoot "<absolute path to this Anomaly folder>"; or
  3. Run from Terminal with an explicit path:
     ./RayLink.app/Contents/MacOS/$EXECUTABLE_NAME --data-root "<absolute path to this Anomaly folder>"

Profiles, saves and logs live separately (~/Library/Application Support/Anomaly), DATA-01.
Multiplayer: UDP 27960, host builds the world, client enters the host address in the Co-op menu.
README
    say "  written $STAGE_DIR/README-MAC.txt"
else
    say "[dry-run] would write $STAGE_DIR/README-MAC.txt"
fi

# ----------------------------------------------------------------------------------------------- summary --
say "Step 10: summary"
say "  staging root: $STAGE_DIR"
say "  bundle:       $BUNDLE (exec $EXECUTABLE_NAME, id $BUNDLE_ID, v$RAYLINK_VERSION)"
say "  data root:    $STAGE_DIR/$DATA_DIR_NAME ($(count_files "$ANOMALY_DIR") source files + coop core layer)"
say "  audit:        coop_compat_* platform-path hits = $AUDIT_TOTAL"
if [ "$DRY_RUN" = 1 ]; then
    say "DRY RUN complete — real run: package-m5.sh (after the M1-A build: build-m1a.sh)"
else
    say "DONE — run: open \"$BUNDLE\"  (first run: set the data root, see README-MAC.txt)"
fi
