// SPDX-License-Identifier: BSD-2-Clause-Patent
// Tegra234 BPMP-Lite IVC and HSP doorbell client (pure C, no OS dependency).

#include "TegraBpmp.h"

#include <string.h>

// struct tegra_ivc_header (drivers/firmware/tegra/ivc.c):
//   tx.count @ +0x00, tx.state @ +0x04, padded to 64 B
//   rx.count @ +0x40 (no rx.state field), padded to 64 B
//   frame 0  @ +0x80
// Local state is tx_queue + 0x04; peer (BPMP) state is rx_queue + 0x04.
#define IVC_TX_COUNT_OFF        0x00U
#define IVC_TX_STATE_OFF        0x04U
#define IVC_RX_COUNT_OFF        0x40U
#define IVC_DATA_OFF            0x80U

#define BPMP_DEFAULT_TIMEOUT_US 500000U
#define BPMP_POLL_STEP_US       10U

struct bpmp_mrq_request {
	uint32_t mrq;
	uint32_t flags;
} __attribute__((packed));

struct bpmp_mrq_response {
	int32_t err;
	uint32_t flags;
} __attribute__((packed));

struct bpmp_mrq_ping_req {
	uint32_t challenge;
} __attribute__((packed));

struct bpmp_mrq_ping_resp {
	uint32_t reply;
} __attribute__((packed));

struct bpmp_mrq_reset_req {
	uint32_t cmd;
	uint32_t reset_id;
} __attribute__((packed));

struct bpmp_mrq_pg_req {
	uint32_t cmd;
	uint32_t id;
	uint32_t state;
} __attribute__((packed));

struct bpmp_mrq_pg_get_state_resp {
	uint32_t state;
} __attribute__((packed));

struct bpmp_mrq_clk_cmd_req {
	uint32_t cmd_and_id;
} __attribute__((packed));

struct bpmp_mrq_clk_set_rate_req {
	uint32_t cmd_and_id;
	int32_t unused;
	int64_t rate;
} __attribute__((packed));

struct bpmp_mrq_clk_rate_resp {
	int64_t rate;
} __attribute__((packed));

static inline void
bpmp_dmb_sy(void)
{
#if defined(__aarch64__)
	__asm__ volatile("dmb sy" ::: "memory");
#else
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

static inline void
bpmp_dsb_sy(void)
{
#if defined(__aarch64__)
	__asm__ volatile("dsb sy" ::: "memory");
#else
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

static inline uint32_t
bpmp_read32(volatile uint8_t *base, uint32_t off)
{
	volatile uint32_t *reg = (volatile uint32_t *)(volatile void *)(base + off);
	return *reg;
}

static inline void
bpmp_write32(volatile uint8_t *base, uint32_t off, uint32_t val)
{
	volatile uint32_t *reg = (volatile uint32_t *)(volatile void *)(base + off);
	*reg = val;
}

static void
bpmp_copy_to_io(volatile uint8_t *dst, const void *src, size_t len)
{
	const uint8_t *s = (const uint8_t *)src;
	for (size_t i = 0; i < len; i++) {
		dst[i] = s[i];
	}
}

static void
bpmp_copy_from_io(void *dst, volatile const uint8_t *src, size_t len)
{
	uint8_t *d = (uint8_t *)dst;
	for (size_t i = 0; i < len; i++) {
		d[i] = src[i];
	}
}

static void
bpmp_zero_io(volatile uint8_t *dst, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		dst[i] = 0;
	}
}

static volatile uint32_t g_bpmp_lock = 0U;

static void
bpmp_pause(const tegra_bpmp_t *ctx)
{
	if (ctx != NULL && ctx->delay_us != NULL) {
		ctx->delay_us(ctx->delay_arg, BPMP_POLL_STEP_US);
	}
#if defined(__aarch64__)
	else {
		__asm__ volatile("yield" ::: "memory");
	}
#endif
}

static void
bpmp_lock(const tegra_bpmp_t *ctx)
{
	while (__atomic_exchange_n(&g_bpmp_lock, 1U, __ATOMIC_ACQUIRE) != 0U) {
		bpmp_pause(ctx);
	}
}

static void
bpmp_unlock(void)
{
	__atomic_store_n(&g_bpmp_lock, 0U, __ATOMIC_RELEASE);
}

static inline void
bpmp_ring_doorbell(const tegra_bpmp_t *ctx)
{
	bpmp_dsb_sy();
	ctx->db_regs[TEGRA_HSP_DB_TRIGGER / 4U] = 1U;
	bpmp_dsb_sy();
}

static inline uint32_t
bpmp_ivc_tx_free(const tegra_bpmp_t *ctx)
{
	uint32_t st_tx = bpmp_read32(ctx->tx_queue, IVC_TX_STATE_OFF);
	if (st_tx != TEGRA_IVC_STATE_ESTABLISHED) {
		return 0U;
	}
	uint32_t w = bpmp_read32(ctx->tx_queue, IVC_TX_COUNT_OFF);
	uint32_t r = bpmp_read32(ctx->tx_queue, IVC_RX_COUNT_OFF);
	return (uint32_t)(w - r) < 1U ? 1U : 0U;
}

static inline uint32_t
bpmp_ivc_rx_ready(const tegra_bpmp_t *ctx)
{
	uint32_t st_tx = bpmp_read32(ctx->tx_queue, IVC_TX_STATE_OFF);
	if (st_tx != TEGRA_IVC_STATE_ESTABLISHED) {
		return 0U;
	}
	uint32_t w = bpmp_read32(ctx->rx_queue, IVC_TX_COUNT_OFF);
	uint32_t r = bpmp_read32(ctx->rx_queue, IVC_RX_COUNT_OFF);
	uint32_t avail = (uint32_t)(w - r);
	return (avail >= 1U && avail <= 1U) ? 1U : 0U;
}

void
tegra_bpmp_snapshot(const tegra_bpmp_t *ctx, tegra_bpmp_diag_t *out)
{
	if (out == NULL) {
		return;
	}
	memset(out, 0, sizeof(*out));
	if (ctx == NULL) {
		return;
	}
	out->hsp_dimensioning = ctx->hsp_dimensioning;
	out->db_offset = ctx->db_offset;
	out->synced = ctx->synced;
	out->last_bpmp_err = ctx->last_bpmp_err;
	if (ctx->db_regs != NULL) {
		out->db_enable = ctx->db_regs[TEGRA_HSP_DB_ENABLE / 4U];
		out->db_raw = ctx->db_regs[TEGRA_HSP_DB_RAW / 4U];
		out->db_pending = ctx->db_regs[TEGRA_HSP_DB_PENDING / 4U];
	}
	if (ctx->tx_queue != NULL) {
		out->tx_w_count = bpmp_read32(ctx->tx_queue, IVC_TX_COUNT_OFF);
		out->tx_state = bpmp_read32(ctx->tx_queue, IVC_TX_STATE_OFF);
		out->tx_r_count = bpmp_read32(ctx->tx_queue, IVC_RX_COUNT_OFF);
	}
	if (ctx->rx_queue != NULL) {
		out->rx_w_count = bpmp_read32(ctx->rx_queue, IVC_TX_COUNT_OFF);
		out->rx_state = bpmp_read32(ctx->rx_queue, IVC_TX_STATE_OFF);
		out->rx_r_count = bpmp_read32(ctx->rx_queue, IVC_RX_COUNT_OFF);
	}
}

int
tegra_bpmp_init(
	tegra_bpmp_t *ctx,
	volatile uint8_t *hsp_base,
	size_t hsp_size,
	volatile uint8_t *shmem_tx_base,
	volatile uint8_t *shmem_rx_base,
	tegra_bpmp_delay_us_fn delay_us,
	void *delay_arg)
{
	if (ctx == NULL || hsp_base == NULL || shmem_tx_base == NULL || shmem_rx_base == NULL) {
		return TEGRA_BPMP_ERR_ARG;
	}
	if (hsp_size < TEGRA_HSP_INT_DIMENSIONING + 4U) {
		return TEGRA_BPMP_ERR_RANGE;
	}

	uint32_t dim = bpmp_read32(hsp_base, TEGRA_HSP_INT_DIMENSIONING);
	uint32_t num_sm = dim & 0xfU;
	uint32_t num_ss = (dim >> 4) & 0xfU;
	uint32_t num_as = (dim >> 8) & 0xfU;
	uint32_t num_db = (dim >> 12) & 0xfU;

	// Linux drivers/mailbox/tegra-hsp.c sequential 64 KiB block layout.
	uint32_t db_block = 1U + (num_sm >> 1) + num_ss + num_as;
	uint32_t db_off = db_block * 0x10000U + TEGRA_HSP_DB_BPMP * TEGRA_HSP_DB_STRIDE;
	if (TEGRA_HSP_DB_BPMP >= num_db || (size_t)db_off + 0x10U > hsp_size) {
		return TEGRA_BPMP_ERR_RANGE;
	}

	size_t ch_off = (size_t)TEGRA234_BPMP_CH_CPU_TX * TEGRA234_BPMP_IVC_QUEUE_SZ;
	ctx->hsp_base = hsp_base;
	ctx->hsp_size = hsp_size;
	ctx->hsp_dimensioning = dim;
	ctx->db_offset = db_off;
	ctx->db_regs = (volatile uint32_t *)(volatile void *)(hsp_base + db_off);
	ctx->tx_queue = shmem_tx_base + ch_off;
	ctx->rx_queue = shmem_rx_base + ch_off;
	ctx->tx_pos = 0U;
	ctx->rx_pos = 0U;
	ctx->synced = 0U;
	ctx->last_bpmp_err = 0;
	ctx->delay_us = delay_us;
	ctx->delay_arg = delay_arg;
	return 0;
}

static int
bpmp_channel_sync_unlocked(tegra_bpmp_t *ctx, uint32_t timeout_us)
{
	if (timeout_us == 0U) {
		timeout_us = BPMP_DEFAULT_TIMEOUT_US;
	}

	// Follow drivers/firmware/tegra/ivc.c tegra_ivc_reset() + tegra_ivc_notified().
	uint32_t budget = timeout_us / BPMP_POLL_STEP_US;
	if (budget == 0U) {
		budget = 1U;
	}
	ctx->synced = 0U;
	bpmp_write32(ctx->tx_queue, IVC_TX_STATE_OFF, TEGRA_IVC_STATE_SYNC);
	bpmp_ring_doorbell(ctx);

	for (uint32_t i = 0U; i < budget; i++) {
		bpmp_dmb_sy();
		uint32_t rx_state = bpmp_read32(ctx->rx_queue, IVC_TX_STATE_OFF);
		uint32_t tx_state = bpmp_read32(ctx->tx_queue, IVC_TX_STATE_OFF);
		if (rx_state == TEGRA_IVC_STATE_SYNC) {
			bpmp_dmb_sy();
			bpmp_write32(ctx->tx_queue, IVC_TX_COUNT_OFF, 0U);
			bpmp_write32(ctx->rx_queue, IVC_RX_COUNT_OFF, 0U);
			ctx->tx_pos = 0U;
			ctx->rx_pos = 0U;
			bpmp_dmb_sy();
			bpmp_write32(ctx->tx_queue, IVC_TX_STATE_OFF, TEGRA_IVC_STATE_ACK);
			bpmp_ring_doorbell(ctx);
		} else if (tx_state == TEGRA_IVC_STATE_SYNC && rx_state == TEGRA_IVC_STATE_ACK) {
			bpmp_dmb_sy();
			bpmp_write32(ctx->tx_queue, IVC_TX_COUNT_OFF, 0U);
			bpmp_write32(ctx->rx_queue, IVC_RX_COUNT_OFF, 0U);
			ctx->tx_pos = 0U;
			ctx->rx_pos = 0U;
			bpmp_dmb_sy();
			bpmp_write32(ctx->tx_queue, IVC_TX_STATE_OFF, TEGRA_IVC_STATE_ESTABLISHED);
			bpmp_ring_doorbell(ctx);
			ctx->synced = 1U;
			return 0;
		} else if (tx_state == TEGRA_IVC_STATE_ACK) {
			bpmp_dmb_sy();
			bpmp_write32(ctx->tx_queue, IVC_TX_STATE_OFF, TEGRA_IVC_STATE_ESTABLISHED);
			bpmp_ring_doorbell(ctx);
			ctx->synced = 1U;
			return 0;
		} else if (tx_state == TEGRA_IVC_STATE_ESTABLISHED) {
			ctx->synced = 1U;
			return 0;
		}
		bpmp_pause(ctx);
	}
	return TEGRA_BPMP_ERR_TIMEOUT;
}

int
tegra_bpmp_channel_sync(tegra_bpmp_t *ctx, uint32_t timeout_us)
{
	if (ctx == NULL || ctx->tx_queue == NULL || ctx->rx_queue == NULL || ctx->db_regs == NULL) {
		return TEGRA_BPMP_ERR_ARG;
	}
	bpmp_lock(ctx);
	int rc = bpmp_channel_sync_unlocked(ctx, timeout_us);
	bpmp_unlock();
	return rc;
}

int
tegra_bpmp_transfer(
	tegra_bpmp_t *ctx,
	uint32_t mrq,
	const void *tx_data,
	size_t tx_len,
	void *rx_data,
	size_t rx_len,
	int32_t *bpmp_err,
	uint32_t timeout_us)
{
	if (ctx == NULL || ctx->tx_queue == NULL || ctx->rx_queue == NULL || ctx->db_regs == NULL) {
		return TEGRA_BPMP_ERR_ARG;
	}
	if (tx_len > TEGRA234_BPMP_MSG_DATA_MIN_SZ || rx_len > TEGRA234_BPMP_MSG_DATA_MIN_SZ) {
		return TEGRA_BPMP_ERR_RANGE;
	}
	if ((tx_len > 0U && tx_data == NULL) || (rx_len > 0U && rx_data == NULL)) {
		return TEGRA_BPMP_ERR_ARG;
	}
	ctx->last_bpmp_err = 0;
	if (timeout_us == 0U) {
		timeout_us = BPMP_DEFAULT_TIMEOUT_US;
	}

	int rc = 0;
	bpmp_lock(ctx);

	if (ctx->synced == 0U) {
		rc = bpmp_channel_sync_unlocked(ctx, timeout_us);
		if (rc != 0) {
			goto out;
		}
	}

	uint32_t budget = timeout_us / BPMP_POLL_STEP_US;
	if (budget == 0U) {
		budget = 1U;
	}

	// Ensure TX slot is free.
	uint32_t ready = 0U;
	for (uint32_t i = 0U; i < budget; i++) {
		if (bpmp_ivc_tx_free(ctx)) {
			ready = 1U;
			break;
		}
		bpmp_pause(ctx);
	}
	if (!ready) {
		rc = TEGRA_BPMP_ERR_BUSY;
		goto out;
	}

	// Write request header + payload into TX frame slot 0.
	// Polling cpu_tx channel matches Linux tegra_bpmp_transfer_atomic() (MSG_ACK only).
	volatile uint8_t *tx_frame = ctx->tx_queue + IVC_DATA_OFF;
	struct bpmp_mrq_request req;
	req.mrq = mrq;
	req.flags = BPMP_MAIL_DO_ACK;
	bpmp_zero_io(tx_frame, TEGRA234_BPMP_MSG_MIN_SZ);
	bpmp_copy_to_io(tx_frame, &req, sizeof(req));
	if (tx_len > 0U) {
		bpmp_copy_to_io(tx_frame + sizeof(req), tx_data, tx_len);
	}
	bpmp_dmb_sy();

	uint32_t w = bpmp_read32(ctx->tx_queue, IVC_TX_COUNT_OFF);
	bpmp_write32(ctx->tx_queue, IVC_TX_COUNT_OFF, w + 1U);
	bpmp_ring_doorbell(ctx);

	// Poll RX queue for BPMP reply.
	ready = 0U;
	for (uint32_t i = 0U; i < budget; i++) {
		if (bpmp_ivc_rx_ready(ctx)) {
			ready = 1U;
			break;
		}
		bpmp_pause(ctx);
	}
	if (!ready) {
		rc = TEGRA_BPMP_ERR_TIMEOUT;
		goto out;
	}

	bpmp_dmb_sy();
	volatile uint8_t *rx_frame = ctx->rx_queue + IVC_DATA_OFF;
	struct bpmp_mrq_response resp;
	bpmp_copy_from_io(&resp, rx_frame, sizeof(resp));
	if (rx_len > 0U) {
		bpmp_copy_from_io(rx_data, rx_frame + sizeof(resp), rx_len);
	}
	bpmp_dmb_sy();

	uint32_t r = bpmp_read32(ctx->rx_queue, IVC_RX_COUNT_OFF);
	bpmp_write32(ctx->rx_queue, IVC_RX_COUNT_OFF, r + 1U);
	bpmp_dsb_sy();

	ctx->last_bpmp_err = resp.err;
	if (bpmp_err != NULL) {
		*bpmp_err = resp.err;
	}
	rc = resp.err == 0 ? 0 : TEGRA_BPMP_ERR_REMOTE;

out:
	bpmp_unlock();
	return rc;
}

int
tegra_bpmp_ping(tegra_bpmp_t *ctx, uint32_t challenge, uint32_t *reply)
{
	struct bpmp_mrq_ping_req req;
	struct bpmp_mrq_ping_resp resp;
	req.challenge = challenge;
	memset(&resp, 0, sizeof(resp));
	int rc = tegra_bpmp_transfer(ctx, BPMP_MRQ_PING, &req, sizeof(req),
	    &resp, sizeof(resp), NULL, BPMP_DEFAULT_TIMEOUT_US);
	if (rc != 0) {
		return rc;
	}
	if (reply != NULL) {
		*reply = resp.reply;
	}
	return resp.reply == (challenge << 1) ? 0 : TEGRA_BPMP_ERR_STATE;
}

int
tegra_bpmp_pg_set_state(tegra_bpmp_t *ctx, uint32_t pd_id, uint32_t state)
{
	struct bpmp_mrq_pg_req req;
	req.cmd = BPMP_CMD_PG_SET_STATE;
	req.id = pd_id;
	req.state = state;
	return tegra_bpmp_transfer(ctx, BPMP_MRQ_PG, &req, sizeof(req),
	    NULL, 0U, NULL, BPMP_DEFAULT_TIMEOUT_US);
}

int
tegra_bpmp_pg_get_state(tegra_bpmp_t *ctx, uint32_t pd_id, uint32_t *state)
{
	struct bpmp_mrq_pg_req req;
	struct bpmp_mrq_pg_get_state_resp resp;
	req.cmd = BPMP_CMD_PG_GET_STATE;
	req.id = pd_id;
	req.state = 0U;
	memset(&resp, 0, sizeof(resp));
	int rc = tegra_bpmp_transfer(ctx, BPMP_MRQ_PG, &req, 8U,
	    &resp, sizeof(resp), NULL, BPMP_DEFAULT_TIMEOUT_US);
	if (rc == 0 && state != NULL) {
		*state = resp.state;
	}
	return rc;
}

static int
bpmp_reset_op(tegra_bpmp_t *ctx, uint32_t cmd, uint32_t reset_id)
{
	struct bpmp_mrq_reset_req req;
	req.cmd = cmd;
	req.reset_id = reset_id;
	return tegra_bpmp_transfer(ctx, BPMP_MRQ_RESET, &req, sizeof(req),
	    NULL, 0U, NULL, BPMP_DEFAULT_TIMEOUT_US);
}

int
tegra_bpmp_reset_assert(tegra_bpmp_t *ctx, uint32_t reset_id)
{
	return bpmp_reset_op(ctx, BPMP_CMD_RESET_ASSERT, reset_id);
}

int
tegra_bpmp_reset_deassert(tegra_bpmp_t *ctx, uint32_t reset_id)
{
	return bpmp_reset_op(ctx, BPMP_CMD_RESET_DEASSERT, reset_id);
}

int
tegra_bpmp_reset_module(tegra_bpmp_t *ctx, uint32_t reset_id)
{
	return bpmp_reset_op(ctx, BPMP_CMD_RESET_MODULE, reset_id);
}

static uint32_t
bpmp_clk_cmd_and_id(uint32_t cmd, uint32_t clk_id)
{
	return ((cmd & 0xffU) << 24) | (clk_id & 0x00ffffffU);
}

int
tegra_bpmp_clk_enable(tegra_bpmp_t *ctx, uint32_t clk_id)
{
	struct bpmp_mrq_clk_cmd_req req;
	req.cmd_and_id = bpmp_clk_cmd_and_id(BPMP_CMD_CLK_ENABLE, clk_id);
	return tegra_bpmp_transfer(ctx, BPMP_MRQ_CLK, &req, sizeof(req),
	    NULL, 0U, NULL, BPMP_DEFAULT_TIMEOUT_US);
}

int
tegra_bpmp_clk_disable(tegra_bpmp_t *ctx, uint32_t clk_id)
{
	struct bpmp_mrq_clk_cmd_req req;
	req.cmd_and_id = bpmp_clk_cmd_and_id(BPMP_CMD_CLK_DISABLE, clk_id);
	return tegra_bpmp_transfer(ctx, BPMP_MRQ_CLK, &req, sizeof(req),
	    NULL, 0U, NULL, BPMP_DEFAULT_TIMEOUT_US);
}

int
tegra_bpmp_clk_get_rate(tegra_bpmp_t *ctx, uint32_t clk_id, int64_t *rate_hz)
{
	struct bpmp_mrq_clk_cmd_req req;
	struct bpmp_mrq_clk_rate_resp resp;
	req.cmd_and_id = bpmp_clk_cmd_and_id(BPMP_CMD_CLK_GET_RATE, clk_id);
	memset(&resp, 0, sizeof(resp));
	int rc = tegra_bpmp_transfer(ctx, BPMP_MRQ_CLK, &req, sizeof(req),
	    &resp, sizeof(resp), NULL, BPMP_DEFAULT_TIMEOUT_US);
	if (rc == 0 && rate_hz != NULL) {
		*rate_hz = resp.rate;
	}
	return rc;
}

int
tegra_bpmp_clk_set_rate(tegra_bpmp_t *ctx, uint32_t clk_id, int64_t rate_hz, int64_t *actual_hz)
{
	struct bpmp_mrq_clk_set_rate_req req;
	struct bpmp_mrq_clk_rate_resp resp;
	req.cmd_and_id = bpmp_clk_cmd_and_id(BPMP_CMD_CLK_SET_RATE, clk_id);
	req.unused = 0;
	req.rate = rate_hz;
	memset(&resp, 0, sizeof(resp));
	int rc = tegra_bpmp_transfer(ctx, BPMP_MRQ_CLK, &req, sizeof(req),
	    &resp, sizeof(resp), NULL, BPMP_DEFAULT_TIMEOUT_US);
	if (rc == 0 && actual_hz != NULL) {
		*actual_hz = resp.rate;
	}
	return rc;
}
