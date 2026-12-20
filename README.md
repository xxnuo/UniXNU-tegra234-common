# UniXNU-tegra234-common

Shared UniXNU format-2 SoC support for NVIDIA Tegra234 (`p3701-0005` / Cortex-A78AE `r0p1`).

## Verified Hardware Baseline

- CPU: 12x ARM Cortex-A78AE `r0p1` (`MIDR_EL1 = 0x410fd421`), 3 DSU clusters (`Aff2=0..2`, 4 cores each: `0x000000..0x000300`, `0x010000..0x010300`, `0x020000..0x020300`).
- Features: `paca pacg` (QARMA5 `APA`/`GPA`); lacks `FEAT_SHA3`, `FEAT_JSCVT`, `FEAT_FRINTTS`.
- Interrupts/Timer/PSCI: GICv3 (`GICD = 0x0f400000` size `0x10000`, `GICR = 0x0f440000` size `0x200000`, stride `0x20000`), `CNTFRQ_EL0 = 31250000`, PSCI `method = "smc"`. Both UEFI and `PSCI CPU_ON` secondary cores enter at EL2 (`CurrentEL == 8`).
- Serial: Tegra234 TCU HSP mailbox TX `0x0c168000` / RX `0x03c10000`.
- Storage/IOMMU: NVMe WD Blue SN580 (`0004:01:00.0`) BAR0 `0x2428000000` (size `0x4000`) behind `iommu@12000000` (`nvidia,smmu-500`, stream `0x13`).

## XNU 12377.121.6 Patch Series (`patches/xnu-12377/series`)

1. `0001-arm64-el2-to-el1-reset.patch`: drops EL2 (`CurrentEL == 8`) to EL1h (`SPSR_EL2 = 0x3c5`) in `reset_vector` (`LowResetVectorBase`) and `start_first_cpu`, preserving `x0`, configuring `HCR_EL2` (`RW|APK|API`), `CPTR_EL2`, `HSTR_EL2`, `CNTHCTL_EL2`, `CNTVOFF_EL2`, `VPIDR_EL2`/`VMPIDR_EL2`, `ICC_SRE_EL2`/`ICH_HCR_EL2`, and `SCTLR_EL1`.
2. `0002-arm64-commpage-pauth-any-algo.patch`: reports `FEAT_PAuth`/`PAuth2`/`FPAC`/`FPACCOMBINE` and `kHasArmv8GPI` from the highest of `API`/`APA`/`APA3` and `GPI`/`GPA`/`GPA3`.
3. `0003-arm64-emulate-sha3-fjcvtzs-frintts.patch`: scalar EL0 emulation in `handle_uncategorized()` for `EOR3`/`BCAX`/`RAX1`/`XAR`, `FJCVTZS`, and `FRINT32/64{Z,X}` directly over `thread->machine.uNeon->ns_64` (spilled/restored by XNU `SPILL_REGISTERS` / `exception_return`).
4. `0004-pexpert-tegra-tcu-serial.patch`: `tegra-tcu=1` polling `pe_serial` backend mapping `0x0c168000` (TX) and `0x03c10000` (RX) via `ml_io_map()`.

## Notes / Parameterized Items

- `ID_AA64MMFR0_EL1` (`TGran16`/`PARange`) and `ID_AA64ISAR0/1/2_EL1` live values from Phase 1 hardware probe (`orin-hw`) should be cross-checked before enabling 16 KiB CPU pages; default remains 4 KiB (`CONFIG_XNU_ARM64_16K_PAGES=n`).
- `arm64-aff2-mpidr-and-16cpus.patch` (in `UniXNU/patches/xnu-12377/`) sets `MAX_CPUS = 16` and `MAX_CPU_CLUSTERS = 2`; Tegra234 has 3 physical DSU clusters (`Aff2=0..2`), so bump `MAX_CPU_CLUSTERS` to `3` during Phase 2 SMP bring-up if `ml_get_cluster_number()` exposes 3 clusters.
- Patches are authored against `xnu-12377.121.6` (`ac9718fb1af618d5ce8678d0dc6e8a58f252216f`) after `arch:patches/xnu/series` and require remote dry-run validation on the Mac build host before first kernel build.
