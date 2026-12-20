# UniXNU-tegra234-common

Shared SoC profile for NVIDIA Tegra234 (Jetson AGX Orin series, 12x Cortex-A78AE `r0p1`).

## Ownership

- `soc.toml`: `schema_version = 2` SoC metadata and default components.
- `configs/tegra234.config`: shared kernel configuration fragment.
- `dts/tegra234.dtsi`: CPU topology (12x MPIDR across Aff2=0..2), generic timer (`31250000` Hz), `/psci` (`smc`), GICv3 (`/arm-io/intc`), Tegra TCU HSP mailbox, SMMU-500 (`smmu_niso0`), and NVMe BAR0 (`0x2428000000`).
- `patches/xnu-12377/`: ordered XNU `12377.121.6` SoC patches (`series`).

## Boundaries

- Do not put board-specific RAM maps, partition LBAs, display reservations, or `os_overrides` here; those belong in the device repository (`UniXNU-orin`).
- Keep `intc` `compatible` strictly equal to `"arm,gic-v3"` (11 bytes including NUL) as required by `ArmCpu::mapGic()`.
- Keep exported `/arm-io` child physical addresses >= `0x01000000` as required by `scripts/unixnu/devicetree.py`.
- See `../UniXNU/docs/porting/soc-support.md` and `../UniXNU/reports/jetson-agx-orin-64g-porting.md`.
