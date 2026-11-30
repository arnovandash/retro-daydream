#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LIBRETRO_INC="${ROOT_DIR}/third_party/libretro"
JNILIBS_DIR="${ROOT_DIR}/platform/android_gvr/app/src/main/jniLibs/arm64-v8a"
BASE_URL="https://buildbot.libretro.com/nightly/android/latest/arm64-v8a"

mkdir -p "${LIBRETRO_INC}" "${JNILIBS_DIR}"

echo "Fetching libretro.h..."
curl -L --fail -o "${LIBRETRO_INC}/libretro.h" \
  "https://raw.githubusercontent.com/libretro/RetroArch/master/libretro-common/include/libretro.h"

CORES=(
  "fceumm"
  "snes9x"
  "genesis_plus_gx"
  "pcsx_rearmed"
)

for core in "${CORES[@]}"; do
  ZIP_URL="${BASE_URL}/${core}_libretro_android.so.zip"
  TMP_ZIP="/tmp/${core}_libretro_android.so.zip"
  echo "Fetching ${core} (arm64-v8a)..."
  curl -L --fail -o "${TMP_ZIP}" "${ZIP_URL}"
  unzip -o -q -j "${TMP_ZIP}" -d "${JNILIBS_DIR}"
  mv -f "${JNILIBS_DIR}/${core}_libretro_android.so" "${JNILIBS_DIR}/libretro_${core}.so"
  rm -f "${TMP_ZIP}"
done

echo "Done:"
ls -lh "${LIBRETRO_INC}/libretro.h" "${JNILIBS_DIR}"
