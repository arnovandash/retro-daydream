#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
GVR_DIR="${ROOT_DIR}/third_party/gvr"
ZIP_URL="https://github.com/googlevr/gvr-android-sdk/releases/download/v1.200/gvr-android-sdk-1.200.zip"
ZIP_PATH="/tmp/gvr-android-sdk-1.200.zip"

mkdir -p "${GVR_DIR}"

if [ ! -f "${ZIP_PATH}" ]; then
  echo "Downloading gvr-android-sdk-1.200.zip..."
  curl -L --fail -o "${ZIP_PATH}" "${ZIP_URL}"
fi

TMP_EXTRACT="/tmp/gvr-extract-$$"
rm -rf "${TMP_EXTRACT}"
mkdir -p "${TMP_EXTRACT}"
unzip -q "${ZIP_PATH}" -d "${TMP_EXTRACT}"

AAR_FILE="$(find "${TMP_EXTRACT}" -name "sdk-base-*.aar" | head -n 1)"
if [ -z "${AAR_FILE}" ]; then
  echo "ERROR: Could not find sdk-base-*.aar in ${ZIP_PATH}"
  rm -rf "${TMP_EXTRACT}"
  exit 1
fi

cp "${AAR_FILE}" "${GVR_DIR}/"
rm -rf "${GVR_DIR}/headers" "${GVR_DIR}/jni"
unzip -q "${AAR_FILE}" "headers/*" -d "${GVR_DIR}/"
unzip -q "${AAR_FILE}" "jni/arm64-v8a/libgvr.so" -d "${GVR_DIR}/"

rm -rf "${TMP_EXTRACT}"
echo "GVR SDK v1.200 installed into ${GVR_DIR}"
ls -la "${GVR_DIR}" "${GVR_DIR}/jni/arm64-v8a"
