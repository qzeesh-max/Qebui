#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VM_DIR="${ROOT_DIR}/vm"
QEMU_BIN="${QEMU_BIN:-${ROOT_DIR}/third_party/qemu/build-x86/qemu-system-x86_64}"
DISK_IMG="${VM_DIR}/ubuntu-dsa.qcow2"
SEED_ISO="${VM_DIR}/seed.iso"
SSH_KEY="${VM_DIR}/id_ed25519"
SSH_PORT="${QEBUI_TEST_SSH_PORT:-2223}"

# Skip gracefully (CTest SKIP_RETURN_CODE 77) when QEMU or VM artifacts are absent
for req in "${QEMU_BIN}" "${DISK_IMG}" "${SEED_ISO}" "${SSH_KEY}"; do
    if [ ! -e "${req}" ]; then
        echo "SKIP: missing ${req}"
        echo "Run ./adapters/qemu/build_qemu.sh && ./guest/setup_linux_vm.sh first."
        exit 77
    fi
done

SERIAL_LOG="$(mktemp -t qebui-dml-serial.XXXXXX)"
QEMU_PID=""

SSH_OPTS=(
    -i "${SSH_KEY}"
    -o StrictHostKeyChecking=no
    -o UserKnownHostsFile=/dev/null
    -o LogLevel=ERROR
    -o ConnectTimeout=5
    -p "${SSH_PORT}"
)

cleanup() {
    local rc=$?
    if [ -n "${QEMU_PID}" ] && kill -0 "${QEMU_PID}" 2>/dev/null; then
        ssh "${SSH_OPTS[@]}" ubuntu@127.0.0.1 'sudo poweroff' >/dev/null 2>&1 || true
        for _ in $(seq 1 15); do
            if ! kill -0 "${QEMU_PID}" 2>/dev/null; then
                break
            fi
            sleep 1
        done
        if kill -0 "${QEMU_PID}" 2>/dev/null; then
            kill "${QEMU_PID}" 2>/dev/null || true
            wait "${QEMU_PID}" 2>/dev/null || true
        fi
    fi
    rm -f "${SERIAL_LOG}"
    exit "${rc}"
}
trap cleanup EXIT INT TERM

"${QEMU_BIN}" \
    -snapshot \
    -machine q35,kernel-irqchip=split \
    -cpu max,-la57,+enqcmd,+movdir64b,+xsaves,+xsavec \
    -smp 4 \
    -m 2G \
    -object memory-backend-ram,id=mem0,size=2G \
    -numa node,nodeid=0,cpus=0-3,memdev=mem0 \
    -nographic \
    -serial "file:${SERIAL_LOG}" \
    -device intel-iommu,intremap=on,device-iotlb=on,scalable-mode=on,fsts=on,pasid-bits=20,svm=on \
    -drive id=disk0,file="${DISK_IMG}",format=qcow2,if=none \
    -device virtio-blk-pci,drive=disk0,bus=pcie.0 \
    -drive id=seed0,file="${SEED_ISO}",format=raw,if=none,readonly=on \
    -device virtio-blk-pci,drive=seed0,bus=pcie.0 \
    -netdev user,id=net0,hostfwd=tcp:127.0.0.1:${SSH_PORT}-:22 \
    -device virtio-net-pci,netdev=net0,bus=pcie.0 \
    -device pxb-pcie,id=pxb0,bus=pcie.0,bus_nr=0x10,numa_node=0 \
    -device pcie-root-port,id=rp0,bus=pxb0,slot=1 \
    -device intel-dsa,id=dsa0,bus=rp0,version=2,wqs=8,groups=4,engines=4 \
    >/dev/null 2>&1 &
QEMU_PID=$!

echo "Waiting for guest SSH on 127.0.0.1:${SSH_PORT} (QEMU pid=${QEMU_PID})..."
READY=0
for _ in $(seq 1 90); do
    if ! kill -0 "${QEMU_PID}" 2>/dev/null; then
        echo "ERROR: QEMU exited early. Serial log tail:"
        tail -n 30 "${SERIAL_LOG}" || true
        exit 1
    fi
    if ssh "${SSH_OPTS[@]}" ubuntu@127.0.0.1 'true' >/dev/null 2>&1; then
        READY=1
        break
    fi
    sleep 1
done

if [ "${READY}" -ne 1 ]; then
    echo "ERROR: Timed out waiting for guest SSH. Serial log tail:"
    tail -n 30 "${SERIAL_LOG}" || true
    exit 1
fi

echo "Running Intel DML hardware-path verification suite in guest..."
ssh "${SSH_OPTS[@]}" ubuntu@127.0.0.1 bash -s <<'EOF'
set -euo pipefail

sudo modprobe idxd
sleep 1

PASID_EN="$(cat /sys/bus/dsa/devices/dsa0/pasid_enabled)"
NUMA_NODE="$(cat /sys/bus/dsa/devices/dsa0/numa_node)"
echo "dsa0: pasid_enabled=${PASID_EN} numa_node=${NUMA_NODE}"
test "${PASID_EN}" = "1"
test "${NUMA_NODE}" = "0"

sudo accel-config load-config -c /home/ubuntu/dsa_setup.conf -e

echo "=== 1. Qebui dml_smoke_test (DML_PATH_HW + DML_PATH_AUTO) ==="
sudo /home/ubuntu/dml_smoke_test

echo "=== 2. Upstream Intel DML functional hw_path CTest suite (20 binaries) ==="
# Exclude block_on_fault subtests because guest intel-iommu has no PRI paging (GENCAP.block_on_fault=0).
sudo env GTEST_FILTER='-*page_fault.*/1:*create_delta_page_fault.*/2:*create_delta_page_fault.*/3' ctest --test-dir /home/ubuntu/DML/build -L hw_path --output-on-failure --timeout 120

echo "=== 3. Upstream Intel DML core + job_api + high-level-api suite (--path=hw) ==="
# Exclude BATCH because Ubuntu 6.8.0-155 idxd masks bit 1 in op_cap_show_common for 8086:0b25.
sudo /home/ubuntu/DML/build/tools/tests/tests --path=hw --gtest_filter='-*batch*:*Batch*' --gtest_brief=1
EOF

echo "SUCCESS: test_qemu_dml passed."
