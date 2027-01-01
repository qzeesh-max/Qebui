#!/usr/bin/env bash
set -euo pipefail

echo "=== 1. CPU flags ==="
grep -oE 'enqcmd|movdir64b' /proc/cpuinfo | sort -u

echo "=== 2. PCI device ==="
lspci -nn -d 8086:0b25 -vv | head -n 40

echo "=== 3. Kernel DMAR / IOMMU / idxd ==="
sudo dmesg | grep -iE 'dmar|iommu|idxd|dsa|pasid|sva' | tail -n 50

echo "=== 4. Install tools ==="
sudo apt-get update -qq
sudo apt-get install -y -qq accel-config libaccel-config-dev build-essential cmake git uuid-dev "linux-modules-extra-$(uname -r)"

echo "=== 5. Configure DSA via accel-config ==="
sudo modprobe idxd || true
sleep 1
echo "pasid_enabled=$(cat /sys/bus/dsa/devices/dsa0/pasid_enabled)"
echo "numa_node=$(cat /sys/bus/dsa/devices/dsa0/numa_node)"
sudo accel-config load-config -c /home/ubuntu/dsa_setup.conf -e
sudo accel-config list
ls -la /dev/dsa/

echo "=== 6. Clone & build real Intel DML (with hardware-path test suites) ==="
if [ ! -d /home/ubuntu/DML ]; then
    git clone --depth 1 --recursive https://github.com/intel/DML.git /home/ubuntu/DML
else
    git -C /home/ubuntu/DML submodule update --init --recursive --depth 1 || \
        git -C /home/ubuntu/DML submodule update --init --recursive
fi
cmake -S /home/ubuntu/DML -B /home/ubuntu/DML/build \
    -DCMAKE_BUILD_TYPE=Release \
    -DDML_BUILD_TESTS=ON \
    -DDML_BUILD_EXAMPLES=ON \
    -DLOG_HW_INIT=OFF
cmake --build /home/ubuntu/DML/build -j3 --target \
    dml ll_move_example ll_dif_example tests \
    dml_test_functional_c_hw_mem_move \
    dml_test_functional_c_hw_fill \
    dml_test_functional_c_hw_compare \
    dml_test_functional_c_hw_compare_pattern \
    dml_test_functional_c_hw_create_delta \
    dml_test_functional_c_hw_apply_delta \
    dml_test_functional_c_hw_dualcast \
    dml_test_functional_c_hw_crc \
    dml_test_functional_c_hw_copy_crc \
    dml_test_functional_c_hw_cache_flush \
    dml_test_functional_cpp_hw_mem_move \
    dml_test_functional_cpp_hw_fill \
    dml_test_functional_cpp_hw_compare \
    dml_test_functional_cpp_hw_compare_pattern \
    dml_test_functional_cpp_hw_create_delta \
    dml_test_functional_cpp_hw_apply_delta \
    dml_test_functional_cpp_hw_dualcast \
    dml_test_functional_cpp_hw_crc \
    dml_test_functional_cpp_hw_copy_crc \
    dml_test_functional_cpp_hw_cache_flush
sudo cmake --install /home/ubuntu/DML/build

echo "=== 7. Build & run dml_smoke_test (strict DML_PATH_HW + DML_PATH_AUTO) ==="
gcc -O2 /home/ubuntu/dml_smoke_test.c -o /home/ubuntu/dml_smoke_test -ldml -laccel-config -lstdc++ -lm -ldl
sudo /home/ubuntu/dml_smoke_test

echo "=== 8. Run upstream Intel DML examples on hardware_path ==="
sudo /home/ubuntu/DML/build/examples/low-level-api/ll_move_example hardware_path
sudo /home/ubuntu/DML/build/examples/low-level-api/ll_dif_example hardware_path

echo "=== 9. Run upstream Intel DML functional hw_path CTest suite ==="
sudo env GTEST_FILTER='-*page_fault.*/1:*create_delta_page_fault.*/2:*create_delta_page_fault.*/3' ctest --test-dir /home/ubuntu/DML/build -L hw_path --output-on-failure --timeout 120

echo "=== 10. Run upstream Intel DML core + job_api + high-level-api suite (--path=hw) ==="
sudo /home/ubuntu/DML/build/tools/tests/tests --path=hw --gtest_filter='-*batch*:*Batch*' --gtest_brief=1
