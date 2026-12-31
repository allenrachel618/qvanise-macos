/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* QUPv3 GENI SPI polled-FIFO transport for NT01 (SM8650 QUP1 SE4 @ 0x00a90000). */
#ifndef NT01_GENI_SPI_H
#define NT01_GENI_SPI_H

#include <stddef.h>
#include <stdint.h>

#define NT01_GENI_OUTPUT_CTRL          0x24u
#define NT01_GENI_CGC_CTRL             0x28u
#define NT01_GENI_STATUS               0x40u
#define NT01_GENI_SER_M_CLK_CFG        0x48u
#define NT01_GENI_IF_DISABLE_RO        0x64u
#define NT01_GENI_FW_REVISION_RO       0x68u
#define NT01_GENI_CLK_SEL              0x7Cu
#define NT01_GENI_GSI_EVENT_EN         0xE18u
#define NT01_GENI_IRQ_EN               0xE1Cu
#define NT01_GENI_HW_PARAM_0           0xE24u
#define NT01_GENI_DMA_GENERAL_CFG      0xE30u
#define NT01_GENI_SPI_CPHA             0x224u
#define NT01_GENI_SPI_LOOPBACK         0x22Cu
#define NT01_GENI_SPI_CPOL             0x230u
#define NT01_GENI_SPI_DEMUX_OUTPUT_INV 0x24Cu
#define NT01_GENI_SPI_DEMUX_SEL        0x250u
#define NT01_GENI_BYTE_GRAN            0x254u
#define NT01_GENI_DMA_MODE_EN          0x258u
#define NT01_GENI_SPI_TRANS_CFG        0x25Cu
#define NT01_GENI_TX_PACKING_CFG0      0x260u
#define NT01_GENI_TX_PACKING_CFG1      0x264u
#define NT01_GENI_SPI_WORD_LEN         0x268u
#define NT01_GENI_SPI_TX_TRANS_LEN     0x26Cu
#define NT01_GENI_SPI_RX_TRANS_LEN     0x270u
#define NT01_GENI_RX_PACKING_CFG0      0x284u
#define NT01_GENI_RX_PACKING_CFG1      0x288u
#define NT01_GENI_M_CMD0               0x600u
#define NT01_GENI_M_CMD_CTRL           0x604u
#define NT01_GENI_M_IRQ_STATUS         0x610u
#define NT01_GENI_M_IRQ_EN             0x614u
#define NT01_GENI_M_IRQ_CLEAR          0x618u
#define NT01_GENI_S_IRQ_EN             0x644u
#define NT01_GENI_S_IRQ_CLEAR          0x648u
#define NT01_GENI_TX_FIFO              0x700u
#define NT01_GENI_RX_FIFO              0x780u
#define NT01_GENI_TX_FIFO_STATUS       0x800u
#define NT01_GENI_RX_FIFO_STATUS       0x804u
#define NT01_GENI_TX_WATERMARK         0x80Cu
#define NT01_GENI_RX_WATERMARK         0x810u
#define NT01_GENI_RX_RFR_WATERMARK     0x814u

#define NT01_QUP_HW_VER                0x04u

#define NT01_GENI_PROTO_SPI            1u
#define NT01_GENI_FW_PROTO_SHIFT       8u
#define NT01_GENI_SER_CLK_EN           (1u << 0)
#define NT01_GENI_CLK_DIV_SHIFT        4u
#define NT01_GENI_CLK_DIV_MAX          0xFFFu
#define NT01_GENI_FIFO_IF_DISABLE      (1u << 0)
#define NT01_GENI_DMA_MODE_ENABLE      (1u << 0)
#define NT01_GENI_DEFAULT_CGC          0x7Fu
#define NT01_GENI_DEFAULT_OUTPUT_CTRL  0x7Fu
#define NT01_GENI_M_OPCODE_SHIFT       27u
#define NT01_GENI_M_PARAM_FRAG         (1u << 2)
#define NT01_GENI_M_CMD_CANCEL         (1u << 2)
#define NT01_GENI_M_CMD_ABORT          (1u << 1)
#define NT01_GENI_M_CMD_TX_ONLY        1u
#define NT01_GENI_M_CMD_RX_ONLY        2u
#define NT01_GENI_M_CMD_TX_RX          3u
#define NT01_GENI_TRANS_LEN_MASK       0xFFFFFFu
#define NT01_GENI_WORD_LEN_MIN         4u
#define NT01_GENI_CPHA_BIT             (1u << 0)
#define NT01_GENI_CPOL_BIT             (1u << 2)
#define NT01_GENI_CS_TOGGLE            (1u << 1)
#define NT01_GENI_RX_LAST              (1u << 31)
#define NT01_GENI_RX_LAST_VALID_SHIFT  28u
#define NT01_GENI_RX_LAST_VALID_MASK   7u
#define NT01_GENI_FIFO_WC_MASK         0x1FFFFFFu

#define NT01_GENI_M_CMD_DONE           (1u << 0)
#define NT01_GENI_M_CMD_OVERRUN        (1u << 1)
#define NT01_GENI_M_ILLEGAL_CMD        (1u << 2)
#define NT01_GENI_M_CMD_FAILURE        (1u << 3)
#define NT01_GENI_M_CMD_CANCEL_DONE    (1u << 4)
#define NT01_GENI_M_CMD_ABORT_DONE     (1u << 5)
#define NT01_GENI_M_RX_FIFO_RD_ERR     (1u << 24)
#define NT01_GENI_M_RX_FIFO_WR_ERR     (1u << 25)
#define NT01_GENI_M_RX_FIFO_WM         (1u << 26)
#define NT01_GENI_M_RX_FIFO_LAST       (1u << 27)
#define NT01_GENI_M_TX_FIFO_RD_ERR     (1u << 28)
#define NT01_GENI_M_TX_FIFO_WR_ERR     (1u << 29)
#define NT01_GENI_M_TX_FIFO_WM         (1u << 30)
#define NT01_GENI_M_ERRORS                                               \
    (NT01_GENI_M_CMD_OVERRUN | NT01_GENI_M_ILLEGAL_CMD |                 \
     NT01_GENI_M_CMD_FAILURE | NT01_GENI_M_RX_FIFO_RD_ERR |              \
     NT01_GENI_M_RX_FIFO_WR_ERR | NT01_GENI_M_TX_FIFO_RD_ERR |           \
     NT01_GENI_M_TX_FIFO_WR_ERR)

#define NT01_GENI_OK            0
#define NT01_GENI_ERR_PARAM     (-22)
#define NT01_GENI_ERR_PROTO     (-71)
#define NT01_GENI_ERR_NODEV     (-19)
#define NT01_GENI_ERR_TIMEOUT   (-110)
#define NT01_GENI_ERR_IO        (-5)
#define NT01_GENI_ERR_NOTSUP    (-95)
#define NT01_GENI_ERR_STATE     (-75)

enum nt01_geni_state {
    NT01_GENI_RESET = 0,
    NT01_GENI_CONFIG = 1,
    NT01_GENI_IDLE = 2,
    NT01_GENI_ACTIVE = 3,
    NT01_GENI_ERROR = 4,
};

struct nt01_geni_io {
    uint32_t (*read)(void *ctx, uint32_t offset);
    void (*write)(void *ctx, uint32_t offset, uint32_t value);
    uint32_t (*read_wrapper)(void *ctx, uint32_t offset);
    void (*delay_us)(void *ctx, unsigned microseconds);
    void *ctx;
};

struct nt01_geni_info {
    uint32_t fw_revision;
    uint32_t qup_hw_version;
    uint32_t geni_status;
    uint32_t hw_param0;
    uint32_t if_disable;
    unsigned protocol;
    unsigned tx_fifo_depth;
    unsigned fifo_width_bits;
    int fifo_disabled;
    int fuse_probed;
};

struct nt01_geni_spi {
    struct nt01_geni_io io;
    struct nt01_geni_info info;
    enum nt01_geni_state state;
    unsigned oversampling;
    unsigned tx_watermark;
    unsigned poll_limit;
    unsigned cur_bpw;
    unsigned cur_speed_hz;
    unsigned last_mode;
    int last_cs;
    int poll_only;
    int last_result;
    const uint8_t *xfer_tx;
    uint8_t *xfer_rx;
    size_t xfer_len;
    size_t xfer_tx_left;
    size_t xfer_rx_left;
    uint32_t snap_irq;
    uint32_t snap_status;
};

int nt01_geni_read_info(struct nt01_geni_spi *spi, int probe_fuse);
int nt01_geni_init(struct nt01_geni_spi *spi);
int nt01_geni_setup(struct nt01_geni_spi *spi, unsigned mode, unsigned chip_select);
int nt01_geni_set_clock(struct nt01_geni_spi *spi, unsigned speed_hz,
                        unsigned source_hz, unsigned clock_source);
int nt01_geni_transfer(struct nt01_geni_spi *spi, const uint8_t *tx,
                       uint8_t *rx, size_t len, int keep_cs);
int nt01_geni_recover(struct nt01_geni_spi *spi);

#endif /* NT01_GENI_SPI_H */
