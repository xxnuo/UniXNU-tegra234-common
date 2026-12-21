// SPDX-License-Identifier: BSD-2-Clause-Patent
// Tegra234 BPMP-Lite IVC and HSP doorbell client (pure C, no OS dependency).
// Layouts match Linux drivers/firmware/tegra/{bpmp-tegra186,ivc}.c,
// drivers/mailbox/tegra-hsp.c, and include/soc/tegra/bpmp-abi.h.

#ifndef UNIXNU_TEGRA234_BPMP_H
#define UNIXNU_TEGRA234_BPMP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Verified live Orin (tegra234) physical addresses from /sys/firmware/devicetree.
#define TEGRA234_HSP_TOP0_PHYS          0x03c00000ULL
#define TEGRA234_HSP_TOP0_SIZE          0x000a0000UL
#define TEGRA234_BPMP_SHMEM_TX_PHYS     0x40070000ULL
#define TEGRA234_BPMP_SHMEM_TX_SIZE     0x00001000UL
#define TEGRA234_BPMP_SHMEM_RX_PHYS     0x40071000ULL
#define TEGRA234_BPMP_SHMEM_RX_SIZE     0x00001000UL

// HSP registers and doorbell indices (dt-bindings/mailbox/tegra186-hsp.h).
#define TEGRA_HSP_INT_DIMENSIONING      0x380U
#define TEGRA_HSP_DB_TRIGGER            0x000U
#define TEGRA_HSP_DB_ENABLE             0x004U
#define TEGRA_HSP_DB_RAW                0x008U
#define TEGRA_HSP_DB_PENDING            0x00cU
#define TEGRA_HSP_DB_STRIDE             0x100U
#define TEGRA_HSP_DB_BPMP               3U
#define TEGRA_HSP_DB_MASTER_CCPLEX      17U
#define TEGRA_HSP_DB_MASTER_BPMP        19U

// BPMP IVC channel layout (frame_size=128, num_frames=1, queue_size=256).
#define TEGRA234_BPMP_CH_CPU_TX         3U
#define TEGRA234_BPMP_MSG_MIN_SZ        128U
#define TEGRA234_BPMP_MSG_DATA_MIN_SZ   120U
#define TEGRA234_BPMP_IVC_ALIGN         64U
#define TEGRA234_BPMP_IVC_HDR_SZ        128U
#define TEGRA234_BPMP_IVC_QUEUE_SZ      (TEGRA234_BPMP_IVC_HDR_SZ + TEGRA234_BPMP_MSG_MIN_SZ)

#define TEGRA_IVC_STATE_ESTABLISHED     0U
#define TEGRA_IVC_STATE_SYNC            1U
#define TEGRA_IVC_STATE_ACK             2U

// BPMP mail flags and MRQ codes (soc/tegra/bpmp-abi.h).
#define BPMP_MAIL_DO_ACK                (1U << 0)
#define BPMP_MAIL_RING_DB               (1U << 1)
#define BPMP_MAIL_CRC_PRESENT           (1U << 2)

#define BPMP_MRQ_PING                   0U
#define BPMP_MRQ_RESET                  20U
#define BPMP_MRQ_CLK                    22U
#define BPMP_MRQ_PG                     66U

#define BPMP_CMD_RESET_ASSERT           1U
#define BPMP_CMD_RESET_DEASSERT         2U
#define BPMP_CMD_RESET_MODULE           3U

#define BPMP_CMD_CLK_GET_RATE           1U
#define BPMP_CMD_CLK_SET_RATE           2U
#define BPMP_CMD_CLK_ENABLE             7U
#define BPMP_CMD_CLK_DISABLE            8U

#define BPMP_CMD_PG_SET_STATE           1U
#define BPMP_CMD_PG_GET_STATE           2U

#define BPMP_PG_STATE_OFF               0U
#define BPMP_PG_STATE_ON                1U

// Verified live Orin GA10B (gpu@17000000) power-domain, reset, and clock IDs.
#define TEGRA234_PD_GPU                 0x23U
#define TEGRA234_RESET_GPU              0x13U
#define TEGRA234_CLK_GPU_SYS            0x130U
#define TEGRA234_CLK_GPU_GPC0           0x29U
#define TEGRA234_CLK_GPU_GPC1           0xecU

typedef void (*tegra_bpmp_delay_us_fn)(void *arg, uint32_t us);

typedef struct tegra_bpmp_diag {
	uint32_t hsp_dimensioning;
	uint32_t db_offset;
	uint32_t db_enable;
	uint32_t db_raw;
	uint32_t db_pending;
	uint32_t tx_w_count;
	uint32_t tx_state;
	uint32_t tx_r_count;
	uint32_t rx_w_count;
	uint32_t rx_state;
	uint32_t rx_r_count;
	uint32_t synced;
	int32_t last_bpmp_err;
} tegra_bpmp_diag_t;

typedef struct tegra_bpmp {
	volatile uint8_t *hsp_base;
	size_t hsp_size;
	volatile uint32_t *db_regs;
	uint32_t hsp_dimensioning;
	uint32_t db_offset;
	volatile uint8_t *tx_queue;
	volatile uint8_t *rx_queue;
	uint32_t tx_pos;
	uint32_t rx_pos;
	uint32_t synced;
	int32_t last_bpmp_err;
	tegra_bpmp_delay_us_fn delay_us;
	void *delay_arg;
} tegra_bpmp_t;

// Negative return values from local transport checks.
#define TEGRA_BPMP_ERR_ARG              (-1)
#define TEGRA_BPMP_ERR_RANGE            (-2)
#define TEGRA_BPMP_ERR_BUSY             (-3)
#define TEGRA_BPMP_ERR_TIMEOUT          (-4)
#define TEGRA_BPMP_ERR_STATE            (-5)
#define TEGRA_BPMP_ERR_REMOTE           (-6)

int tegra_bpmp_init(
	tegra_bpmp_t *ctx,
	volatile uint8_t *hsp_base,
	size_t hsp_size,
	volatile uint8_t *shmem_tx_base,
	volatile uint8_t *shmem_rx_base,
	tegra_bpmp_delay_us_fn delay_us,
	void *delay_arg);

int tegra_bpmp_channel_sync(tegra_bpmp_t *ctx, uint32_t timeout_us);
void tegra_bpmp_snapshot(const tegra_bpmp_t *ctx, tegra_bpmp_diag_t *out);

int tegra_bpmp_transfer(
	tegra_bpmp_t *ctx,
	uint32_t mrq,
	const void *tx_data,
	size_t tx_len,
	void *rx_data,
	size_t rx_len,
	int32_t *bpmp_err,
	uint32_t timeout_us);

int tegra_bpmp_ping(tegra_bpmp_t *ctx, uint32_t challenge, uint32_t *reply);
int tegra_bpmp_pg_set_state(tegra_bpmp_t *ctx, uint32_t pd_id, uint32_t state);
int tegra_bpmp_pg_get_state(tegra_bpmp_t *ctx, uint32_t pd_id, uint32_t *state);
int tegra_bpmp_reset_assert(tegra_bpmp_t *ctx, uint32_t reset_id);
int tegra_bpmp_reset_deassert(tegra_bpmp_t *ctx, uint32_t reset_id);
int tegra_bpmp_reset_module(tegra_bpmp_t *ctx, uint32_t reset_id);
int tegra_bpmp_clk_enable(tegra_bpmp_t *ctx, uint32_t clk_id);
int tegra_bpmp_clk_disable(tegra_bpmp_t *ctx, uint32_t clk_id);
int tegra_bpmp_clk_get_rate(tegra_bpmp_t *ctx, uint32_t clk_id, int64_t *rate_hz);
int tegra_bpmp_clk_set_rate(tegra_bpmp_t *ctx, uint32_t clk_id, int64_t rate_hz, int64_t *actual_hz);

#ifdef __cplusplus
}
#endif

#endif /* UNIXNU_TEGRA234_BPMP_H */
