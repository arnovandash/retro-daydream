#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
IMGUI_DIR="${ROOT_DIR}/third_party/imgui"
TAR_URL="https://github.com/ocornut/imgui/archive/refs/tags/v1.91.5.tar.gz"
TMP_TAR="/tmp/imgui-1.91.5.tar.gz"

mkdir -p "${IMGUI_DIR}/backends"

echo "Fetching Dear ImGui v1.91.5..."
curl -L --fail -o "${TMP_TAR}" "${TAR_URL}"

TMP_EX="/tmp/imgui-extract-$$"
rm -rf "${TMP_EX}"
mkdir -p "${TMP_EX}"
tar -xzf "${TMP_TAR}" -C "${TMP_EX}"

SRC="${TMP_EX}/imgui-1.91.5"
for f in imgui.h imconfig.h imgui_internal.h imstb_rectpack.h imstb_textedit.h imstb_truetype.h \
         imgui.cpp imgui_draw.cpp imgui_tables.cpp imgui_widgets.cpp; do
  cp "${SRC}/${f}" "${IMGUI_DIR}/"
done

cp "${SRC}/backends/imgui_impl_opengl3.h" "${IMGUI_DIR}/backends/"
cp "${SRC}/backends/imgui_impl_opengl3.cpp" "${IMGUI_DIR}/backends/"
cp "${SRC}/backends/imgui_impl_opengl3_loader.h" "${IMGUI_DIR}/backends/"

rm -rf "${TMP_EX}" "${TMP_TAR}"
echo "Dear ImGui v1.91.5 installed into ${IMGUI_DIR}"
ls -lh "${IMGUI_DIR}" "${IMGUI_DIR}/backends"
