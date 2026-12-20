#!/bin/bash
# Build the b73 Mac client from a Git checkout. Keep game data outside the app.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd -P)
cd "$root"
preset=macos-arm64-release
out="$root/build/raylink"
data="$out/Anomaly"
coop=070dc7d5a5fd1504f6781e21ea8ec9aeb740b41d
mkdir -p "$out"
if [[ -z "${DEVELOPER_DIR:-}" && -d /Applications/Xcode.app/Contents/Developer ]]; then
    export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
fi

fail() { echo "$*" >&2; exit 1; }

stage_data() {
    [[ -d "$1/db" && -d "$1/gamedata" && -f "$1/fsgame.ltx" ]] ||
        fail "Pass the root of a clean Anomaly 1.5.3 install."
    [[ ! -e "$data" && ! -L "$data" ]] || fail "Already staged at $data. Run the build command to reuse it."
    local source cache
    source=$(cd "$1" && pwd -P)
    [[ "$out/" != "$source/"* ]] || fail "The data source must be outside the build output."
    cache="$out/coop.git"
    if [[ ! -d "$cache" ]]; then git init --bare -q "$cache"; fi
    if ! git -C "$cache" cat-file -e "$coop^{commit}" 2>/dev/null; then
        git -C "$cache" fetch --no-tags --depth=1 https://github.com/stormie-labs/RayLink-Coop.git "$coop"
    fi
    git -C "$cache" update-ref refs/heads/b73 "$coop"
    stage=$(mktemp -d "$out/data.XXXXXXXX")
    trap 'rm -rf "$stage"' EXIT
    # APFS can copy the install without duplicating all the archives.
    if ! cp -cR "$source" "$stage/Anomaly"; then
        ditto "$source" "$stage/Anomaly"
    fi
    git -C "$cache" archive "$coop" gamedata | tar -xf - -C "$stage/Anomaly"
    mv "$stage/Anomaly" "$data"
    echo "Staged b73 at $data"
}

configure_client() {
    git submodule update --init --depth 1 --jobs 5 external/{SDL,openal-soft,LuaJIT,ogg,vorbis,theora,SPIRV-Cross,vkd3d,sse2neon,libarchive,xz}
    cmake --preset "$preset" -DANOMALY_GAME_DIR="$data" -DANOMALY_BUILD_ALL_MODULES=ON -DRAYLINK_COOP=ON -DRAYLINK_GAME=ON
}

package_client() {
    local src plist
    src="${ANOMALY_APP:-$root/build/$preset/src/Platform/App/anomaly.app}"
    [[ -x "$src/Contents/MacOS/anomaly" ]] || fail "Build the anomaly target first."
    [[ -d "$data/db" && -d "$data/gamedata" ]] || fail "Run tools/raylink-mac.sh data /path/to/Anomaly first."
    stage=$(mktemp -d "$out/app.XXXXXXXX")
    trap 'rm -rf "$stage"' EXIT
    ditto "$src" "$stage/RayLink.app"
    plist="$stage/RayLink.app/Contents/Info.plist"
    /usr/libexec/PlistBuddy -c 'Set :CFBundleName RayLink' "$plist"
    plutil -replace CFBundleDisplayName -string RayLink "$plist"
    plutil -replace LSEnvironment -json '{}' "$plist"
    plutil -insert LSEnvironment.ANOMALY_DATA_ROOT -string "$data" "$plist"
    codesign --force --deep --sign - "$stage/RayLink.app"
    codesign --verify --deep --strict "$stage/RayLink.app"
    if [[ -e "$out/RayLink.app" ]]; then mv "$out/RayLink.app" "$stage/previous.app"; fi
    if ! mv "$stage/RayLink.app" "$out/RayLink.app"; then
        trap - EXIT
        if [[ -d "$stage/previous.app" ]]; then mv "$stage/previous.app" "$out/RayLink.app"; fi
        fail "Could not install RayLink.app"
    fi
    echo "Ready to launch with open \"$out/RayLink.app\""
}

case "${1:-build}" in
    data) stage_data "${2:?Give the absolute path to Anomaly 1.5.3}" ;;
    configure) configure_client ;;
    build)
        [[ -d "$data/db" ]] || fail "Run tools/raylink-mac.sh data /path/to/Anomaly first."
        configure_client
        cmake --build "build/$preset" --target anomaly --parallel "${JOBS:-5}"
        package_client ;;
    package) package_client ;;
    *) fail "Usage: tools/raylink-mac.sh {data /path/to/Anomaly|configure|build|package}" ;;
esac
