<p align="center">
  <img src="docs/assets/qebui-logo.png" alt="Qebui — Intel DSA Emulator Plugin Suite" width="520">
</p>

# Qebui — Intel Data Streaming Accelerator (DSA) Emulator Plugin Suite

Qebui is a modular **Intel Data Streaming Accelerator (DSA 1.0/2.0, PCIe `8086:0b25`)** emulator plugin suite designed to run unmodified Linux `idxd`, `accel-config`, and **Intel Data Mover Library (`intel/DML`)** on strict hardware mode (`DML_PATH_HW`).

## Why "Qebui"?

In ancient Egyptian mythology, **Qebui** is the god of the **North Wind**, traditionally depicted as a winged four-headed ram (or a winged figure with four ram heads) who brings cool, swift, steady winds sweeping down the Nile valley. That imagery fits an emulator for **Intel Data Streaming Accelerator (DSA)** — a hardware engine built to move and transform parallel streams of data across memory (copy, fill, compare, delta, CRC32C, T10-DIF) with minimal CPU overhead, echoing Qebui's fourfold currents channeling swift, unimpeded flow across multiple engines and work queues.

## Significance of Intel DSA & Its Lineage

Moving, zeroing, comparing, and checksumming memory — often called the *"data-center tax"* — consumes a substantial fraction of CPU cycles in modern cloud, storage, and networking workloads. For more than four decades, Intel has repeatedly explored offloading this work from general-purpose execution cores to dedicated data-movement engines:

- **Intel 8089 I/O Processor (1979)** — Intel's landmark early programmable I/O and DMA coprocessor for 8086/8088 systems. It featured two independent DMA channels, its own instruction set executing channel programs out of shared memory, memory-to-memory transfers, and asynchronous completion interrupts so the host CPU did not have to babysit bulk transfers. Though ahead of its time and eventually eclipsed by cheaper fixed-function PC DMA (`8237`) and bus-mastering PCI controllers, the 8089 established the blueprint of delegating structured data movement to an autonomous engine.
- **Intel I/OAT / QuickData / CBDMA (mid-2000s–2010s)** — Integrated PCIe DMA engines in Xeon chipsets and uncore (Linux `ioatdma`) aimed at TCP/IP copy offload and storage RAID (`XOR`/`PQ`). While effective inside the kernel, I/OAT depended on kernel-managed descriptor rings and pinned physical DMA buffers, lacking user-space virtual addressing and lightweight direct submission from unprivileged applications.
- **Intel Data Streaming Accelerator (DSA, 4th Gen Xeon Scalable "Sapphire Rapids" onward)** — The modern culmination of this lineage. Implemented as an on-die PCIe RCiEP (`8086:0b25`) paired with Intel VT-d Scalable Mode **SVA/PASID** and the `ENQCMD` instruction, DSA lets unprivileged user-space applications submit 64-byte descriptors directly to Shared Work Queues using ordinary virtual addresses — with no syscalls on the hot path and no buffer pinning. Beyond plain copies, DSA executes inline transformations and integrity checks (`MEMMOVE`, `MEMFILL`, `COMPARE`/`COMPVAL`, `DUALCAST`, `CR_DELTA`/`AP_DELTA` for VM live migration and checkpointing, `CRCGEN`/`COPY_CRC` for networking/iSCSI/NVMe, T10-DIF end-to-end storage protection, `BATCH`, and `CFLUSH`), serving as the hardware foundation for Intel DML, SPDK, DPDK, and Linux `idxd`.

## Why This Project Is Needed

- **Hardware scarcity & cost** — Physical Intel DSA silicon only ships in 4th/5th/6th-Gen Intel Xeon Scalable server CPUs, keeping it out of reach on developer laptops (Apple Silicon macOS, consumer x86 systems), standard CI runners (GitHub Actions, GitLab CI), and small cloud instances.
- **No upstream emulator support** — Stock QEMU (even `v11.1.1`), Bochs, and VirtualBox do not emulate an Intel DSA PCIe device. Furthermore, QEMU's x86 TCG backend lacked the full instruction and IOMMU stack (`ENQCMD`/`ENQCMDS`/`MOVDIR64B`, `IA32_PASID`, compacted `XRSTOR`, `VTD_ECAP_SMPWC`, and PASID-tagged DMA) required for unmodified Linux `idxd`, `accel-config`, and `intel/DML` (`DML_PATH_HW`) to discover and submit to hardware work queues.
- **Accessible development, debugging & CI** — Qebui brings deterministic, spec-accurate Intel DSA emulation to commodity developer machines and CI pipelines so kernel maintainers, storage/networking engineers (`idxd`, `accel-config`, DML, SPDK, DPDK), and researchers can build, debug, and run real `DML_PATH_HW` regression suites anywhere before deploying to Xeon hardware.

## Architecture

Qebui separates Intel DSA device semantics from any single hypervisor via a small, emulator-agnostic C11 core library and a versioned `dlopen()`-able plugin ABI:

- **`include/qebui/dsa_spec.h`** — PCIe IDs (`8086:0b25`), BAR0 (16 KiB) / BAR2 (4 pages per WQ = `0x4000`/WQ) register offsets, 64-byte descriptor, 32-byte completion record, all 17 opcodes, CRC32C and T10-DIF descriptor flags, with compile-time `_Static_assert` layout checks.
- **`include/qebui/dsa_device.h`** — Core lifecycle, `qebui_dsa_host_ops_t` DMA/MSI-X/log callbacks, BAR0 MMIO, BAR2 SWQ (`enqcmd`) / DWQ (`movdir64b` & byte-streamed 64-byte accumulation), and telemetry APIs.
- **`include/qebui/dsa_plugin.h` & `core/dsa_plugin_abi.c`** — Versioned C plugin ABI (`ABI v1`, magic `0x51454244`), exported via `qebui_dsa_get_plugin_v1()` from `libqebui_dsa_plugin`.
- **`core/`** — `libqebui_dsa`:
  - `dsa_device.c` — BAR0 capabilities (`GENCAP`, `WQCAP` w/ 64-byte WQCFG stride, `GRPCAP`, `ENGCAP`, `OPCAP = 0x1003f03ff`, `TABLE_OFFSET`, `CMDCAP`), command state machine, `SWERR`, `INTCAUSE`, and per-WQ `op_config`.
  - `dsa_portal.c` — Shared Work Queue (`ENQCMD`, returning `ZF=0` accepted / `ZF=1` retry) and Dedicated Work Queue (`MOVDIR64B` & partial-write accumulation).
  - `dsa_engine.c` — Execution engine implementing all 17 DSA 1.0/2.0 opcodes with 64 KiB chunked streaming, overlap-safe `MEMMOVE`, completion record writeback, MSI-X `RCI`, and page-fault reporting.
  - `dsa_crc_dif.c` — Castagnoli CRC32C (`"123456789"` → `0xE3069283`, RFC 3720) and T10-DIF CRC-16 (polynomial `0x8BB7`).

### Supported Opcodes

`NOOP`, `BATCH`, `DRAIN`, `MEMMOVE`, `MEMFILL`, `COMPARE`, `COMPVAL`, `CR_DELTA`, `AP_DELTA`, `DUALCAST`, `CRCGEN`, `COPY_CRC`, `DIF_CHECK`, `DIF_INS`, `DIF_STRP`, `DIF_UPDT`, `CFLUSH`.

## Emulator Support Matrix

| Target | Adapter | Status |
|---|---|---|
| **QEMU `v11.1.1` (x86_64 TCG)** | `adapters/qemu/intel_dsa.c`, `intel_dsa_portal.{h,c}`, 3 patches in `adapters/qemu/patches/` | End-to-end verified with Linux `idxd`, `accel-config`, SVA/PASID, and real `intel/DML` (`DML_PATH_HW`) |
| **`vfio-user` (Linux QEMU 10.1+ / Cloud Hypervisor)** | `adapters/vfio-user/dsa_vfio_user.c` (`qebui-dsa-vfio-user`) | Built & verified via `test_vfio_user` over UNIX socket (`SCM_RIGHTS` DMA & IRQ fds) |
| **Bochs** | `adapters/bochs/intel_dsa_bochs.cc` | PCI plugin adapter, behavioral host test verified (`test_bochs_adapter`) |
| **VirtualBox PDM** | `adapters/virtualbox/intel_dsa_vbox.c` | PDM PCIe adapter, behavioral host test verified (`test_vbox_adapter`) |
| **Generic / Custom Emulators** | `libqebui_dsa_plugin` (`include/qebui/dsa_plugin.h`) | Verified via `dlopen()` in `test_plugin_abi` |

### QEMU Patches (`adapters/qemu/patches/`)

Stock QEMU `v11.1.1` lacks several x86/VT-d features required by Linux `idxd` and `intel/DML` (which only uses Shared Work Queues via `ENQCMD`):

1. `0001-target-i386-enqcmd-movdir64b-pasid.patch` — TCG implementations of `ENQCMD`, `ENQCMDS`, `MOVDIR64B` (with BQL locking around `qebui_portal_submit()`), `IA32_PASID` (`0xD93`), `MSR_IA32_XSS` (`0xDA0`), `XFEATURE_PASID` (XSAVE bit 10), `XSAVEC`/`XSAVES`/`XRSTORS`, and compacted-format `XRSTOR`.
2. `0002-intel-iommu-pasid-dma.patch` — `vtd_pasid_dma_rw()` using `vtd_find_add_as()` and `VTD_ECAP_SMPWC` (bit 48) required by Linux `intel_svm_check()` to expose `pasid_enabled == 1`.
3. `0003-hw-misc-intel-dsa.patch` — `intel-dsa` PCIe device registration with ATS, PRI (`PCI_PRI_STATUS_PASID`), PASID (20-bit), and MSI-X (9 vectors).

## Build & Tests

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build

# Full regular test target (6 host tests + QEMU/Intel DML e2e test):
ctest --test-dir build --output-on-failure

# Fast host-only tests:
ctest --test-dir build -L host --output-on-failure

# End-to-end QEMU + official Intel DML hardware-path tests only:
ctest --test-dir build -L dml --output-on-failure
```

All core and adapter targets compile cleanly with `-Wall -Wextra -Werror`. The regular CTest target registers 7 tests:
- `test_core_regs` (`host`) — BAR0 capability registers, table offsets, `CMD` state machine, `WQCFG`.
- `test_core_ops` (`host`) — All 17 DSA opcodes (including 4096B T10-DIF with inverted CRC seed/result, `BATCH`, `DUALCAST`, `COMPVAL`, delta roundtrip, page fault reporting, SWQ `enqcmd`, DWQ streamed writes).
- `test_plugin_abi` (`host`) — Dynamic `dlopen()` loading of `libqebui_dsa_plugin`.
- `test_vfio_user` (`host`) — UNIX socket `vfio-user` v0 handshake, BAR0/BAR2, DMA mmap, and IRQ signaling.
- `test_bochs_adapter` (`host`) — Bochs PCI plugin adapter against mock guest RAM & MSI-X sink (`init`, PCI config, BAR0/BAR2 DWQ `MEMMOVE`/`MEMFILL`/`COPY_CRC`, `RCI`, PASID rejection, reset).
- `test_vbox_adapter` (`host`) — VirtualBox PDM adapter against mock guest RAM & MSI-X sink (`construct`, BAR0/BAR2 DWQ `MEMMOVE`/`MEMFILL`/`COPY_CRC`, `RCI`, page-fault reporting, PASID rejection, reset).
- `test_qemu_dml` (`qemu;dml;e2e`) — Runs [tests/test_qemu_dml.sh](tests/test_qemu_dml.sh), which boots the patched QEMU VM with `-snapshot` (idempotent, read-only base disk), asserts `pasid_enabled == 1` and `numa_node == 0`, runs `dml_smoke_test`, executes **all 20 upstream `intel/DML` functional `hw_path` CTest binaries**, and executes **upstream `intel/DML`'s `tools/tests/tests --path=hw` suite** (GoogleTest across core, Job API, and High-Level C++ API). Automatically skips (`SKIP_RETURN_CODE 77`) when QEMU or `vm/` artifacts are not built locally; disable explicitly with `-DQEBUI_ENABLE_QEMU_DML_TEST=OFF`.

## Reproducing QEMU & Linux VM Verification with Real Intel DML

1. **Build patched QEMU `v11.1.1`**:
   ```bash
   ./adapters/qemu/build_qemu.sh
   ```
   (Clones QEMU `v11.1.1` into `third_party/qemu/`, copies core sources and `adapters/qemu/intel_dsa*.{c,h}`, applies `adapters/qemu/patches/*.patch`, and builds `third_party/qemu/build-x86/qemu-system-x86_64`.)

2. **Provision Ubuntu 24.04 cloud image**:
   ```bash
   ./guest/setup_linux_vm.sh
   ```

3. **Boot VM**:
   ```bash
   ./guest/run_vm.sh
   ```
   Important VM flags included in `guest/run_vm.sh`:
   - `-cpu max,-la57,+enqcmd,+movdir64b,+xsaves,+xsavec` — exposes `enqcmd`/`movdir64b`/compacted XSAVE while disabling `la57` to match `intel-iommu` `aw-bits=48`.
   - `-object memory-backend-ram,id=mem0,size=2G -numa node,nodeid=0,cpus=0-3,memdev=mem0` + `-device pxb-pcie,id=pxb0,bus=pcie.0,bus_nr=0x10,numa_node=0` + `-device pcie-root-port,id=rp0,bus=pxb0,slot=1` + `-device intel-dsa,id=dsa0,bus=rp0,...` — emits ACPI `_PXM = 0` so Linux reports `/sys/bus/dsa/devices/dsa0/numa_node == 0`. Unmodified `intel/DML` (`hw_device.cpp::is_matching_user_numa_policy`) has a `uint64_t` vs `uint32_t` sentinel mismatch (`UINT64_MAX == UINT32_MAX`) that skips any DSA device reporting `numa_node == -1`; attaching `intel-dsa` to a NUMA-local `pxb-pcie` root bus matches real Xeon topology and allows unmodified DML to discover and submit to `dsa0`.

4. **Install `idxd`, `accel-config`, build `intel/DML` (with submodules & test suites), and verify inside the guest**:
   ```bash
   ./guest/guest_verify_dml.sh
   ```

## Verified Results

### Regular CTest Suite (`ctest --test-dir build --output-on-failure`)
All **7/7 (`100%`)** test targets are registered (6 fast host tests + `test_qemu_dml`): `test_core_regs`, `test_core_ops`, `test_plugin_abi`, `test_vfio_user`, `test_bochs_adapter`, `test_vbox_adapter`, and `test_qemu_dml`.

### Guest Linux (`Ubuntu 24.04`, kernel `6.8.0-155-generic`)
- `x86/fpu: Supporting XSAVE feature 0x400: 'PASID state'`
- `idxd` probes `8086:0b25` (`11:00.0`) as `Intel(R) Accelerator Device (v200)` with zero SVA warnings
- `/sys/bus/dsa/devices/dsa0/pasid_enabled` = `1`
- `/sys/bus/dsa/devices/dsa0/numa_node` = `0`
- `accel-config load-config -c guest/dsa_setup.conf -e` enables shared `wq0.0` (`/dev/dsa/wq0.0`) and dedicated `wq0.1` (`/dev/dsa/wq0.1`)

### Real `intel/DML` (`DML_PATH_HW` & `DML_PATH_AUTO`)
- **Upstream `intel/DML` functional `hw_path` CTest suite** — **20/20 (`100%`) PASSED** (C & C++ APIs across `mem_move`, `fill`, `compare`, `compare_pattern`, `create_delta`, `apply_delta`, `dualcast`, `crc`, `copy_crc`, `cache_flush`, including `dont_block_on_fault` page-fault checks; excludes `block_on_fault` subtests via `GTEST_FILTER='-*page_fault.*/1:*create_delta_page_fault.*/2:*create_delta_page_fault.*/3'` because guest `intel-iommu` has no PRI paging and `GENCAP.block_on_fault=0`).
- **Upstream `intel/DML` `tools/tests/tests --path=hw`** (core, Job API, High-Level C++ API) — **624/624 (`100%`) PASSED** (excludes `BATCH` via `--gtest_filter='-*batch*:*Batch*'` due to Ubuntu 6.8 `idxd`'s `user_submission_safe` mask on PCI `8086:0b25`).
- **`guest/dml_smoke_test`** — **10/10 PASSED** on both strict `DML_PATH_HW` and `DML_PATH_AUTO`:
  `DML_OP_NOP`, `DML_OP_MEM_MOVE` (64 KiB across multiple guest virtual pages), `DML_OP_FILL`, `DML_OP_COMPARE` (equal + mismatch @ 1234), `DML_OP_COMPARE_PATTERN`, `DML_OP_DUALCAST`, `DML_OP_CRC` (`0xE3069283`), `DML_OP_COPY_CRC`, `DML_OP_DELTA_CREATE` + `DML_OP_DELTA_APPLY`, `DML_OP_CACHE_FLUSH`.
- **Unmodified upstream `intel/DML` low-level examples (`hardware_path`)** — **11/12 PASSED (`EXIT=0`)**:
  - Passed: `ll_cache_flush_example`, `ll_compare_example`, `ll_compare_pattern_example`, `ll_copy_crc_example` (`0xd2ee2cd7`), `ll_crc_example` (`0xd2ee2cd7`), `ll_delta_example` (reports delta unsupported on HW path, exits `0`), `ll_dif_example` (insert → check → update → strip on 4096B/4104B block), `ll_dualcast_example`, `ll_fill_example`, `ll_move_example`, `ll_multi_socket_example`.
  - Known guest-kernel limitation: `ll_batch_example` exits with status `46` (`DML_STATUS_NOT_SUPPORTED_BY_WQ`) because Ubuntu `6.8.0-155-generic`'s `idxd` driver explicitly clears bit 1 (`BATCH`) in `op_cap_show_common` (`lock andb $0xfd`) when `user_submission_safe == 0` for PCI `8086:0b25`. Qebui's BAR0 `OPCAP` advertises `0x1003f03ff` (bit 1 `BATCH` enabled), and `BATCH` execution is verified directly in host `test_core_ops`.

## License

Apache License 2.0 — see [LICENSE](LICENSE).
