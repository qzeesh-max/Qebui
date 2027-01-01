#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
QEMU_DIR="${ROOT_DIR}/third_party/qemu"
BUILD_DIR="${QEMU_DIR}/build-x86"
QEMU_TAG="${QEMU_TAG:-v11.1.1}"
PYTHON_BIN="${PYTHON_BIN:-$(command -v python3)}"

if [ ! -d "${QEMU_DIR}" ]; then
    echo "Cloning QEMU ${QEMU_TAG}..."
    git clone --depth 1 --branch "${QEMU_TAG}" https://github.com/qemu/qemu.git "${QEMU_DIR}"
fi

echo "Copying Qebui Intel DSA adapter & core into QEMU..."
mkdir -p "${QEMU_DIR}/hw/misc/qebui_core" "${QEMU_DIR}/include/qebui"
cp "${ROOT_DIR}/adapters/qemu/intel_dsa_portal.h" "${QEMU_DIR}/include/hw/misc/"
cp "${ROOT_DIR}/adapters/qemu/intel_dsa_portal.c" "${QEMU_DIR}/hw/misc/"
cp "${ROOT_DIR}/adapters/qemu/intel_dsa.c" "${QEMU_DIR}/hw/misc/"
cp "${ROOT_DIR}/core/"*.c "${ROOT_DIR}/core/"*.h "${QEMU_DIR}/hw/misc/qebui_core/"
cp "${ROOT_DIR}/include/qebui/"*.h "${QEMU_DIR}/include/qebui/"

echo "Applying Qebui patches..."
for p in "${ROOT_DIR}/adapters/qemu/patches/"*.patch; do
    if git -C "${QEMU_DIR}" apply --check "${p}" >/dev/null 2>&1; then
        git -C "${QEMU_DIR}" apply "${p}"
        echo "  Applied $(basename "${p}")"
    else
        echo "  Skipped $(basename "${p}") (already applied?)"
    fi
done

mkdir -p "${BUILD_DIR}"
cd "${BUILD_DIR}"
if [ ! -f build.ninja ]; then
    ../configure \
        --target-list=x86_64-softmmu \
        --disable-docs --disable-gtk --disable-sdl --disable-vnc --disable-curses \
        --disable-werror --disable-libssh --disable-curl \
        --disable-bzip2 --disable-snappy --disable-lzo --disable-zstd \
        --python="${PYTHON_BIN}"
fi

ninja qemu-system-x86_64
echo "Built: ${BUILD_DIR}/qemu-system-x86_64"
