#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VM_DIR="${ROOT_DIR}/vm"
QEMU_BIN="${QEMU_BIN:-${ROOT_DIR}/third_party/qemu/build-x86/qemu-system-x86_64}"
SSH_PORT="${SSH_PORT:-2222}"

exec "${QEMU_BIN}" \
    -machine q35,kernel-irqchip=split \
    -cpu max,-la57,+enqcmd,+movdir64b,+xsaves,+xsavec \
    -smp 4 \
    -m 2G \
    -object memory-backend-ram,id=mem0,size=2G \
    -numa node,nodeid=0,cpus=0-3,memdev=mem0 \
    -nographic \
    -serial mon:stdio \
    -device intel-iommu,intremap=on,device-iotlb=on,scalable-mode=on,fsts=on,pasid-bits=20,svm=on \
    -drive id=disk0,file="${VM_DIR}/ubuntu-dsa.qcow2",format=qcow2,if=none \
    -device virtio-blk-pci,drive=disk0,bus=pcie.0 \
    -drive id=seed0,file="${VM_DIR}/seed.iso",format=raw,if=none,readonly=on \
    -device virtio-blk-pci,drive=seed0,bus=pcie.0 \
    -netdev user,id=net0,hostfwd=tcp:127.0.0.1:${SSH_PORT}-:22 \
    -device virtio-net-pci,netdev=net0,bus=pcie.0 \
    -device pxb-pcie,id=pxb0,bus=pcie.0,bus_nr=0x10,numa_node=0 \
    -device pcie-root-port,id=rp0,bus=pxb0,slot=1 \
    -device intel-dsa,id=dsa0,bus=rp0,version=2,wqs=8,groups=4,engines=4
