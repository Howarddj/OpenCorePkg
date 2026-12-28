#!/bin/bash
# Apply the picker-mods branch to an OpenCorePkg release and build OpenCanopy.
#
# usage: build.sh <release tag> <mods git ref> <output dir>
# Run from a clone of the fork that has the release tag and the mods ref.
# Exit code 2 means the mods no longer apply and need updating by hand.
set -euo pipefail

TAG="$1"
MODS="$2"
mkdir -p "$3"
OUT="$(cd "$3" && pwd)"
REPO="$(pwd)"
WORK="$(mktemp -d)"

# The mods branch records which release it is based on.
BASE="$(git show "$MODS:.mods-base" | tr -d '[:space:]')"
git diff --binary "$BASE" "$MODS" -- . ':!.mods-base' > "$OUT/picker-mods-$TAG.patch"

git worktree add --detach "$WORK/OpenCorePkg" "refs/tags/$TAG"
if ! git -C "$WORK/OpenCorePkg" apply --3way "$OUT/picker-mods-$TAG.patch"; then
  git -C "$WORK/OpenCorePkg" status --short | tee "$OUT/conflicts.txt"
  git -C "$REPO" worktree remove --force "$WORK/OpenCorePkg"
  exit 2
fi

# Releases up to 1.0.8 do not link this library into OpenCanopy. Newer OpenCorePkg
# does, so the patch no longer carries the line.
INF="$WORK/OpenCorePkg/Platform/OpenCanopy/OpenCanopy.inf"
grep -qE '^[[:space:]]*OcBootManagementLib[[:space:]]*$' "$INF" \
  || sed -i 's/^\([[:space:]]*\)OcCompressionLib[[:space:]]*$/\1OcBootManagementLib\n&/' "$INF"

git clone --depth 1 https://github.com/acidanthera/audk "$WORK/audk"
cd "$WORK/audk"
git submodule update --init --depth 1
# audk carries its own OpenCorePkg submodule. Replace it with the patched
# tree, otherwise the unmodified copy is what gets built.
rm -rf OpenCorePkg
ln -s "$WORK/OpenCorePkg" OpenCorePkg
make -C BaseTools -j"$(nproc)"

export WORKSPACE="$PWD" PACKAGES_PATH="$PWD"
# edksetup.sh reads the positional parameters and unset variables.
set --
set +u
source ./edksetup.sh
set -u

for TARGET in RELEASE DEBUG; do
  build -a X64 -t CLANGPDB -b "$TARGET" -p OpenCorePkg/OpenCorePkg.dsc \
    -m OpenCorePkg/Platform/OpenCanopy/OpenCanopy.inf -n "$(nproc)"
  EFI="Build/OpenCorePkg/${TARGET}_CLANGPDB/X64/OpenCanopy.efi"
  # Never publish a build that does not contain the mods.
  python3 -I -c 'import sys; sys.exit("Verbose safe mode".encode("utf-16le") not in open(sys.argv[1], "rb").read())' "$EFI" \
    || { echo "error: $TARGET OpenCanopy.efi does not contain the mods" >&2; exit 1; }
  cp "$EFI" "$OUT/OpenCanopy-$TAG-$TARGET.efi"
done

git -C "$REPO" worktree remove --force "$WORK/OpenCorePkg"
