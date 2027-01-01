#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VM_DIR="${ROOT_DIR}/vm"
IMG_URL="https://cloud-images.ubuntu.com/noble/current/noble-server-cloudimg-amd64.img"
BASE_IMG="${VM_DIR}/noble-server-cloudimg-amd64.img"
DISK_IMG="${VM_DIR}/ubuntu-dsa.qcow2"
SEED_ISO="${VM_DIR}/seed.iso"
SSH_KEY="${VM_DIR}/id_ed25519"

mkdir -p "${VM_DIR}/cidata"

if [ ! -f "${BASE_IMG}" ]; then
    echo "Downloading Ubuntu 24.04 (noble) amd64 cloud image..."
    curl -fSL -o "${BASE_IMG}" "${IMG_URL}"
fi

if [ ! -f "${SSH_KEY}" ]; then
    ssh-keygen -t ed25519 -N "" -f "${SSH_KEY}" -C "qebui-dsa-vm"
fi
PUB_KEY="$(cat "${SSH_KEY}.pub")"

if [ ! -f "${DISK_IMG}" ]; then
    qemu-img create -f qcow2 -F qcow2 -b "${BASE_IMG}" "${DISK_IMG}" 20G
fi

cat > "${VM_DIR}/cidata/meta-data" <<EOF
instance-id: qebui-dsa-01
local-hostname: qebui-dsa
EOF

cat > "${VM_DIR}/cidata/user-data" <<EOF
#cloud-config
users:
  - name: ubuntu
    sudo: ALL=(ALL) NOPASSWD:ALL
    groups: [sudo]
    shell: /bin/bash
    lock_passwd: true
    ssh_authorized_keys:
      - ${PUB_KEY}
write_files:
  - path: /etc/default/grub.d/99-qebui-dsa.cfg
    content: |
      GRUB_CMDLINE_LINUX_DEFAULT="console=ttyS0 intel_iommu=on,sm_on iommu=pt"
      GRUB_TERMINAL=serial
runcmd:
  - update-grub
  - reboot
EOF

if command -v hdiutil >/dev/null 2>&1; then
    rm -f "${SEED_ISO}"
    hdiutil makehybrid -iso -joliet -default-volume-name cidata -o "${SEED_ISO}" "${VM_DIR}/cidata"
elif command -v cloud-localds >/dev/null 2>&1; then
    cloud-localds "${SEED_ISO}" "${VM_DIR}/cidata/user-data" "${VM_DIR}/cidata/meta-data"
elif command -v xorriso >/dev/null 2>&1; then
    xorriso -as mkisofs -output "${SEED_ISO}" -volid cidata -joliet -rock "${VM_DIR}/cidata"
else
    echo "ERROR: need hdiutil, cloud-localds, or xorriso to create seed.iso"
    exit 1
fi

echo "VM prepared:"
echo "  Disk: ${DISK_IMG}"
echo "  Seed: ${SEED_ISO}"
echo "  SSH key: ${SSH_KEY}"
