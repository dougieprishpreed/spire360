#!/usr/bin/env bash
# Spire360's own xsdk and vulkan4xenon checkouts, with xsdk/patches/ on top and their libraries built;
# tools/xsdk/build.sh then builds with XSDK and VULKAN4XENON pointing at them. glslang and the toolchain stay the
# shared ones (/opt/ctr360-xsdk in the CTR360-XSDK distro, read only: other projects build against its xsdk and
# vulkan4xenon).
#
#   [DEPS=/opt/spire360-xsdk/deps TOOLCHAIN=/opt/ctr360-xsdk/toolchain/bin/powerpc-xsdk-elf-] tools/xsdk/deps.sh
#
# Each checkout starts as a clone of the shared one (or of github.com/xenosworks where there's none) at the same
# commit. Patches, in the order of their names:
# - xsdk-interlaced-output (clover360's): 1280x720 scaled onto interlaced outputs, which kept the kernel's 640x480 and
#   so failed vulkan4xenon's swapchain. Right at 1080i; it stopped the display at 480i and 576i.
# - xsdk-output-size, on top of it, and vulkan4xenon-output-size (isaac360's): a display of the output's own size
#   shown 1:1, a 1080p output's 1920x1080, for a title that asks (spire360.ini's resolution=1080); 1280x720 as before
#   for one that doesn't.
# - xsdk-standard-definition, on top of both (balatro360's 480i-576i-output, from xenosworks/xsdk#25's measurements):
#   480i and 576i have the kernel set the scaler, a 4:3 screen's picture letterboxed by the output's window; every scaled
#   output resets that window. Not seen on a 480i screen yet.
# A checkout is matched against its HEAD with the first k patches applied and the rest are applied in order (a patch on
# top of another can't be reverse-checked alone); other changes in it, or a patch that no longer applies, stop here.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SHARED=/opt/ctr360-xsdk
DEPS="${DEPS:-/opt/spire360-xsdk/deps}"
TOOLCHAIN="${TOOLCHAIN:-/opt/ctr360-xsdk/toolchain/bin/powerpc-xsdk-elf-}"
for repo in xsdk vulkan4xenon; do
  dir="$DEPS/$repo"
  if [ ! -d "$dir/.git" ]; then
    mkdir -p "$DEPS"
    if [ -d "$SHARED/$repo/.git" ]; then
      git clone -q "$SHARED/$repo" "$dir"
      git -C "$dir" checkout -q --detach "$(git -C "$SHARED/$repo" rev-parse HEAD)"
      git -C "$dir" remote set-url origin "https://github.com/xenosworks/$repo.git"
    else
      git clone -q "https://github.com/xenosworks/$repo.git" "$dir"
    fi
  fi
  patches=("$ROOT"/xsdk/patches/"$repo"-*.patch)
  index="$(mktemp -u)"
  applied=-1
  for ((k = ${#patches[@]}; k >= 0 && applied < 0; k--)); do
    GIT_INDEX_FILE="$index" git -C "$dir" read-tree HEAD
    fits=1
    for ((i = 0; i < k; i++)); do
      GIT_INDEX_FILE="$index" git -C "$dir" apply --cached "${patches[i]}" 2>/dev/null || { fits=0; break; }
    done
    if [ "$fits" = 1 ] && GIT_INDEX_FILE="$index" git -C "$dir" diff --quiet; then applied=$k; fi
  done
  rm -f "$index"
  head="$(git -C "$dir" rev-parse --short HEAD)"
  [ "$applied" -ge 0 ] || { echo "$repo $head has changes other than spire360's patches" >&2; exit 1; }
  for ((i = applied; i < ${#patches[@]}; i++)); do
    git -C "$dir" apply "${patches[i]}" || { echo "$(basename "${patches[i]}") no longer applies to $repo $head" >&2; exit 1; }
    echo "applied $(basename "${patches[i]}")"
  done
done
make -C "$DEPS/xsdk" -s -j2 TOOLCHAIN="$TOOLCHAIN" build/libxsdk.a build/host/libxsc.so
make -C "$DEPS/vulkan4xenon" -s -j2 TOOLCHAIN="$TOOLCHAIN" XSDK="$DEPS/xsdk" build/libvulkan4xenon.a
