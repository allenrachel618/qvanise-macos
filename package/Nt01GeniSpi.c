/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* QUPv3 GENI SPI polled-FIFO transport implementation for NT01. */
#include "Nt01GeniSpi.h"

#include <string.h>

static uint32_t rd(struct nt01_geni_spi *spi, uint32_t off) {
    return spi->io.read(spi->io.ctx, off);
}

static void wr(struct nt01_geni_spi *spi, uint32_t off, uint32_t val) {
    spi->io.write(spi->io.ctx, off, val);
}

static void set_bits(struct nt01_geni_spi *spi, uint32_t off, uint32_t bits) {
    wr(spi, off, rd(spi, off) | bits);
}

static void clear_irqs(struct nt01_geni_spi *spi) {
    if (spi->poll_only) wr(spi, NT01_GENI_IRQ_EN, 0u);
    wr(spi, NT01_GENI_GSI_EVENT_EN, 0u);
    wr(spi, NT01_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    wr(spi, NT01_GENI_S_IRQ_CLEAR, 0xFFFFFFFFu);
}

static void config_packing_8bit_msb(struct nt01_geni_spi *spi) {
    const unsigned bpw = 8u;
    const unsigned pack_words = spi->info.fifo_width_bits / bpw;
    uint32_t cfg[4] = {0u, 0u, 0u, 0u};
    int index = (int)bpw - 1;
    const unsigned iters = pack_words > 4u ? 4u : pack_words;

    if (iters == 0u) return;
    for (unsigned i = 0u; i < iters; ++i) {
        cfg[i] = ((uint32_t)index << 5) | (1u << 4) | ((bpw - 1u) << 1);
        index += (int)bpw;
    }
    cfg[iters - 1u] |= 1u;
    wr(spi, NT01_GENI_TX_PACKING_CFG0, cfg[0] | (cfg[1] << 10));
    wr(spi, NT01_GENI_TX_PACKING_CFG1, cfg[2] | (cfg[3] << 10));
    wr(spi, NT01_GENI_RX_PACKING_CFG0, cfg[0] | (cfg[1] << 10));
    wr(spi, NT01_GENI_RX_PACKING_CFG1, cfg[2] | (cfg[3] << 10));
    wr(spi, NT01_GENI_BYTE_GRAN, 0u);
    wr(spi, NT01_GENI_SPI_WORD_LEN, (bpw - NT01_GENI_WORD_LEN_MIN) & 0x3FFu);
}

int nt01_geni_read_info(struct nt01_geni_spi *spi, int probe_fuse) {
    if (!spi || !spi->io.read || !spi->io.write || !spi->io.read_wrapper)
        return NT01_GENI_ERR_PARAM;
    memset(&spi->info, 0, sizeof(spi->info));

    const uint32_t fw = rd(spi, NT01_GENI_FW_REVISION_RO);
    spi->info.fw_revision = fw;
    spi->info.protocol = (fw >> NT01_GENI_FW_PROTO_SHIFT) & 0xFFu;
    spi->info.geni_status = rd(spi, NT01_GENI_STATUS);
    spi->info.hw_param0 = rd(spi, NT01_GENI_HW_PARAM_0);
    spi->info.qup_hw_version = spi->io.read_wrapper(spi->io.ctx, NT01_QUP_HW_VER);

    if (fw == 0u || fw == 0xFFFFFFFFu) return NT01_GENI_ERR_NODEV;

    const uint32_t major = spi->info.qup_hw_version >> 28;
    const uint32_t minor = (spi->info.qup_hw_version >> 16) & 0xFFFu;
    const uint32_t mask = ((major == 3u && minor >= 10u) || major > 3u) ? 0xFF0000u : 0x3F0000u;
    spi->info.tx_fifo_depth = (spi->info.hw_param0 & mask) >> 16;
    spi->info.fifo_width_bits = (spi->info.hw_param0 >> 24) & 0x3Fu;

    spi->info.fuse_probed = probe_fuse ? 1 : 0;
    if (probe_fuse) {
        const uint32_t v = rd(spi, NT01_GENI_IF_DISABLE_RO);
        spi->info.if_disable = v;
        spi->info.fifo_disabled = (v & NT01_GENI_FIFO_IF_DISABLE) != 0u;
    }

    if (spi->state == NT01_GENI_RESET || spi->state == NT01_GENI_ERROR)
        spi->state = NT01_GENI_CONFIG;
    return NT01_GENI_OK;
}

int nt01_geni_init(struct nt01_geni_spi *spi) {
    if (!spi || !spi->io.read || !spi->io.write) return NT01_GENI_ERR_PARAM;
    if (spi->state == NT01_GENI_RESET) {
        int rc = nt01_geni_read_info(spi, 0);
        if (rc != NT01_GENI_OK) return rc;
    }
    if (spi->state == NT01_GENI_IDLE) return NT01_GENI_OK;
    if (spi->state != NT01_GENI_CONFIG && spi->state != NT01_GENI_ERROR)
        return NT01_GENI_ERR_STATE;
    if (spi->info.protocol != NT01_GENI_PROTO_SPI) {
        spi->state = NT01_GENI_ERROR;
        return NT01_GENI_ERR_PROTO;
    }
    if (spi->info.fifo_disabled) {
        spi->state = NT01_GENI_ERROR;
        return NT01_GENI_ERR_NOTSUP;
    }
    if (spi->info.tx_fifo_depth < 4u || spi->info.fifo_width_bits != 32u) {
        spi->state = NT01_GENI_ERROR;
        return NT01_GENI_ERR_NODEV;
    }

    clear_irqs(spi);
    set_bits(spi, NT01_GENI_CGC_CTRL, NT01_GENI_DEFAULT_CGC);
    set_bits(spi, NT01_GENI_DMA_GENERAL_CFG, 0x0Fu);
    wr(spi, NT01_GENI_OUTPUT_CTRL, NT01_GENI_DEFAULT_OUTPUT_CTRL);
    wr(spi, NT01_GENI_DMA_MODE_EN, rd(spi, NT01_GENI_DMA_MODE_EN) & ~NT01_GENI_DMA_MODE_ENABLE);
    wr(spi, NT01_GENI_GSI_EVENT_EN, 0u);
    wr(spi, NT01_GENI_RX_WATERMARK, spi->info.tx_fifo_depth - 3u);
    wr(spi, NT01_GENI_RX_RFR_WATERMARK, spi->info.tx_fifo_depth - 2u);
    set_bits(spi, NT01_GENI_M_IRQ_EN,
             NT01_GENI_M_CMD_DONE | NT01_GENI_M_RX_FIFO_RD_ERR | NT01_GENI_M_RX_FIFO_WR_ERR |
                 NT01_GENI_M_TX_FIFO_RD_ERR | NT01_GENI_M_TX_FIFO_WR_ERR |
                 NT01_GENI_M_TX_FIFO_WM | NT01_GENI_M_RX_FIFO_WM | NT01_GENI_M_RX_FIFO_LAST);
    set_bits(spi, NT01_GENI_S_IRQ_EN, 0x3E3Eu | (1u << 24) | (1u << 25));

    spi->tx_watermark = 1u;
    const uint32_t major = spi->info.qup_hw_version >> 28;
    const uint32_t minor = (spi->info.qup_hw_version >> 16) & 0xFFFu;
    spi->oversampling = (major == 1u && minor == 0u) ? 2u : 1u;

    clear_irqs(spi);
    wr(spi, NT01_GENI_SPI_LOOPBACK, 0u);
    wr(spi, NT01_GENI_SPI_DEMUX_SEL, 0u);
    wr(spi, NT01_GENI_SPI_CPHA, 0u);
    wr(spi, NT01_GENI_SPI_CPOL, 0u);
    wr(spi, NT01_GENI_SPI_DEMUX_OUTPUT_INV, 0u);
    wr(spi, NT01_GENI_SPI_TRANS_CFG, rd(spi, NT01_GENI_SPI_TRANS_CFG) & ~NT01_GENI_CS_TOGGLE);

    if (spi->poll_limit == 0u) spi->poll_limit = 200000u;
    spi->cur_bpw = 0u;
    spi->cur_speed_hz = 0u;
    spi->last_mode = 0u;
    spi->last_cs = 0;
    spi->last_result = NT01_GENI_OK;
    spi->state = NT01_GENI_IDLE;
    return NT01_GENI_OK;
}

int nt01_geni_setup(struct nt01_geni_spi *spi, unsigned mode, unsigned chip_select) {
    if (!spi || chip_select > 15u) return NT01_GENI_ERR_PARAM;
    if (spi->state != NT01_GENI_IDLE && spi->state != NT01_GENI_CONFIG)
        return NT01_GENI_ERR_STATE;
    spi->last_mode = mode;
    spi->last_cs = (int)chip_select;
    wr(spi, NT01_GENI_SPI_DEMUX_SEL, chip_select);
    wr(spi, NT01_GENI_SPI_CPHA, (mode & 0x01u) ? NT01_GENI_CPHA_BIT : 0u);
    wr(spi, NT01_GENI_SPI_CPOL, (mode & 0x02u) ? NT01_GENI_CPOL_BIT : 0u);
    wr(spi, NT01_GENI_SPI_DEMUX_OUTPUT_INV, (mode & 0x04u) ? (1u << chip_select) : 0u);
    return NT01_GENI_OK;
}

int nt01_geni_set_clock(struct nt01_geni_spi *spi, unsigned speed_hz,
                        unsigned source_hz, unsigned clock_source) {
    if (!spi || speed_hz == 0u || source_hz == 0u || clock_source > 7u || spi->oversampling == 0u)
        return NT01_GENI_ERR_PARAM;
    if (spi->state != NT01_GENI_IDLE && spi->state != NT01_GENI_CONFIG)
        return NT01_GENI_ERR_STATE;
    const unsigned long long denom = (unsigned long long)spi->oversampling * speed_hz;
    const unsigned long long div = ((unsigned long long)source_hz + denom - 1ULL) / denom;
    if (div == 0ULL || div > NT01_GENI_CLK_DIV_MAX) return NT01_GENI_ERR_PARAM;
    wr(spi, NT01_GENI_CLK_SEL, clock_source);
    wr(spi, NT01_GENI_SER_M_CLK_CFG, ((uint32_t)div << NT01_GENI_CLK_DIV_SHIFT) | NT01_GENI_SER_CLK_EN);
    spi->cur_speed_hz = (unsigned)(source_hz / (div * spi->oversampling));
    return NT01_GENI_OK;
}

static void handle_tx(struct nt01_geni_spi *spi) {
    const unsigned bpw = spi->info.fifo_width_bits / 8u;
    if (!spi->xfer_tx || bpw == 0u || spi->xfer_tx_left == 0u) return;
    unsigned used = rd(spi, NT01_GENI_TX_FIFO_STATUS) & NT01_GENI_FIFO_WC_MASK;
    if (used > spi->info.tx_fifo_depth) used = spi->info.tx_fifo_depth;
    if (used >= spi->info.tx_fifo_depth - spi->tx_watermark) return;
    const unsigned space = spi->info.tx_fifo_depth - spi->tx_watermark - used;
    size_t limit = (size_t)space * bpw;
    if (limit > spi->xfer_tx_left) limit = spi->xfer_tx_left;
    const uint8_t *base = spi->xfer_tx + (spi->xfer_len - spi->xfer_tx_left);
    size_t written = 0u;
    while (written < limit) {
        uint32_t word = 0u;
        size_t chunk = limit - written;
        if (chunk > bpw) chunk = bpw;
        for (size_t b = 0u; b < chunk; ++b) word |= (uint32_t)base[written + b] << (8u * b);
        wr(spi, NT01_GENI_TX_FIFO, word);
        written += chunk;
    }
    spi->xfer_tx_left -= written;
    if (spi->xfer_tx_left == 0u) wr(spi, NT01_GENI_TX_WATERMARK, 0u);
}

static void handle_rx(struct nt01_geni_spi *spi) {
    const unsigned bpw = spi->info.fifo_width_bits / 8u;
    if (bpw == 0u) return;
    const uint32_t st = rd(spi, NT01_GENI_RX_FIFO_STATUS);
    size_t bytes = (size_t)(st & NT01_GENI_FIFO_WC_MASK) * bpw;
    if (bytes && (st & NT01_GENI_RX_LAST) != 0u) {
        const unsigned valid = (st >> NT01_GENI_RX_LAST_VALID_SHIFT) & NT01_GENI_RX_LAST_VALID_MASK;
        if (valid != 0u && valid < bpw) bytes -= (bpw - valid);
    }
    const size_t words = (bytes + bpw - 1u) / bpw;
    if (!spi->xfer_rx) {
        for (size_t w = 0u; w < words; ++w) (void)rd(spi, NT01_GENI_RX_FIFO);
        return;
    }
    if (bytes > spi->xfer_rx_left) bytes = spi->xfer_rx_left;
    uint8_t *base = spi->xfer_rx + (spi->xfer_len - spi->xfer_rx_left);
    size_t got = 0u;
    while (got < bytes) {
        const uint32_t word = rd(spi, NT01_GENI_RX_FIFO);
        size_t chunk = bytes - got;
        if (chunk > bpw) chunk = bpw;
        for (size_t b = 0u; b < chunk; ++b) base[got + b] = (uint8_t)(word >> (8u * b));
        got += chunk;
    }
    spi->xfer_rx_left -= bytes;
}

static int wait_bits(struct nt01_geni_spi *spi, uint32_t bits) {
    for (unsigned spin = 0u; spin < spi->poll_limit; ++spin) {
        const uint32_t st = rd(spi, NT01_GENI_M_IRQ_STATUS);
        if ((st & bits) != 0u) {
            wr(spi, NT01_GENI_M_IRQ_CLEAR, st);
            return NT01_GENI_OK;
        }
        if (spi->io.delay_us) spi->io.delay_us(spi->io.ctx, 1u);
    }
    return NT01_GENI_ERR_TIMEOUT;
}

int nt01_geni_recover(struct nt01_geni_spi *spi) {
    if (!spi) return NT01_GENI_ERR_PARAM;
    if (spi->state == NT01_GENI_IDLE) return NT01_GENI_OK;
    wr(spi, NT01_GENI_TX_WATERMARK, 0u);
    wr(spi, NT01_GENI_M_CMD_CTRL, NT01_GENI_M_CMD_CANCEL);
    if (wait_bits(spi, NT01_GENI_M_CMD_CANCEL_DONE | NT01_GENI_M_CMD_DONE) == NT01_GENI_OK) {
        spi->state = NT01_GENI_IDLE;
        return NT01_GENI_OK;
    }
    wr(spi, NT01_GENI_M_CMD_CTRL, NT01_GENI_M_CMD_ABORT);
    if (wait_bits(spi, NT01_GENI_M_CMD_ABORT_DONE | NT01_GENI_M_CMD_DONE) != NT01_GENI_OK) {
        spi->state = NT01_GENI_ERROR;
        return NT01_GENI_ERR_TIMEOUT;
    }
    spi->state = NT01_GENI_IDLE;
    return NT01_GENI_ERR_TIMEOUT;
}

int nt01_geni_transfer(struct nt01_geni_spi *spi, const uint8_t *tx,
                       uint8_t *rx, size_t len, int keep_cs) {
    if (!spi || !spi->io.read || len == 0u || len > NT01_GENI_TRANS_LEN_MASK || (!tx && !rx))
        return NT01_GENI_ERR_PARAM;
    if (spi->state != NT01_GENI_IDLE || spi->cur_speed_hz == 0u)
        return NT01_GENI_ERR_STATE;

    if (spi->cur_bpw != 8u) {
        config_packing_8bit_msb(spi);
        spi->cur_bpw = 8u;
    }
    spi->xfer_tx = tx;
    spi->xfer_rx = rx;
    spi->xfer_len = len;
    spi->xfer_tx_left = tx ? len : 0u;
    spi->xfer_rx_left = rx ? len : 0u;

    uint32_t cmd = 0u;
    if (tx) { cmd |= NT01_GENI_M_CMD_TX_ONLY; wr(spi, NT01_GENI_SPI_TX_TRANS_LEN, (uint32_t)len); }
    if (rx) { cmd |= NT01_GENI_M_CMD_RX_ONLY; wr(spi, NT01_GENI_SPI_RX_TRANS_LEN, (uint32_t)len); }
    if (cmd == 3u) cmd = NT01_GENI_M_CMD_TX_RX;

    wr(spi, NT01_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    wr(spi, NT01_GENI_M_CMD0, (cmd << NT01_GENI_M_OPCODE_SHIFT) | (keep_cs ? NT01_GENI_M_PARAM_FRAG : 0u));
    spi->state = NT01_GENI_ACTIVE;
    if (tx) handle_tx(spi);

    int status = NT01_GENI_ERR_TIMEOUT;
    for (unsigned spin = 0u; spin < spi->poll_limit; ++spin) {
        const uint32_t irq = rd(spi, NT01_GENI_M_IRQ_STATUS);
        if ((irq & NT01_GENI_M_ERRORS) != 0u) {
            status = NT01_GENI_ERR_IO;
            break;
        }
        if (spi->xfer_rx_left) handle_rx(spi);
        if ((irq & NT01_GENI_M_CMD_DONE) != 0u) {
            wr(spi, NT01_GENI_M_IRQ_CLEAR, irq);
            status = (spi->xfer_tx_left || spi->xfer_rx_left) ? NT01_GENI_ERR_IO : NT01_GENI_OK;
            if (spi->xfer_tx_left) wr(spi, NT01_GENI_TX_WATERMARK, 0u);
            break;
        }
        if (spi->xfer_tx_left) handle_tx(spi);
        if (irq) wr(spi, NT01_GENI_M_IRQ_CLEAR, irq);
        if (spi->io.delay_us) spi->io.delay_us(spi->io.ctx, 1u);
    }

    if (status != NT01_GENI_OK) {
        spi->snap_irq = rd(spi, NT01_GENI_M_IRQ_STATUS);
        spi->snap_status = rd(spi, NT01_GENI_STATUS);
        (void)nt01_geni_recover(spi);
    }
    spi->xfer_tx = NULL;
    spi->xfer_rx = NULL;
    spi->last_result = status;
    spi->state = (status == NT01_GENI_OK || spi->state == NT01_GENI_IDLE)
                     ? NT01_GENI_IDLE : NT01_GENI_ERROR;
    return status;
}
