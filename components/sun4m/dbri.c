/*
 * AT&T T5900FC DBRI + Crystal CS4215 MMCODEC (sun4m SPARCstation 20).
 */
#include <string.h>
#include "dbri.h"

/* REG0 (STS) bits */
#define STS_R               0x00000001u /* Soft reset */
#define STS_P               0x00000004u /* Pause command queue */
#define STS_G               0x00000008u /* Enable global interrupts */
#define STS_S               0x00000010u /* Single step */
#define STS_C               0x00001000u /* CHI master/enable */
#define STS_T               0x00002000u /* TE enable */
#define STS_N               0x00004000u /* NT enable */
#define STS_D               0x00008000u /* Disable master mode */

/* REG1 (MODE) bits */
#define MODE_IR             0x00000001u /* Interrupt request pending */

/* REG2 (PIO) bits */
#define PIO0_DATA_MODE      0x00000001u /* 0 = CS4215 Control mode, 1 = Data mode */
#define PIO1_RESET_N        0x00000002u /* 0 = CS4215 Reset, 1 = normal */
#define PIO2_CODEC_PRES     0x00000004u /* MMCODEC present / speaker sense */
#define PIO3_PDN            0x00000008u /* Power down */

/* DBRI command opcodes (bits 31:28 of command word) */
#define CMD_WAIT            0x0u
#define CMD_PAUSE           0x1u
#define CMD_JMP             0x2u
#define CMD_IIQ             0x3u
#define CMD_REX             0x4u
#define CMD_SDP             0x5u
#define CMD_CDP             0x6u
#define CMD_DTS             0x7u
#define CMD_SSP             0x8u
#define CMD_CHI             0x9u
#define CMD_NT              0xAu
#define CMD_TE              0xBu
#define CMD_CDEC            0xCu
#define CMD_TEST            0xDu
#define CMD_CDM             0xEu

/* DBRI interrupt queue codes (bits 23:20) */
#define INTR_BRDY           0x1u /* Buffer ready */
#define INTR_MINT           0x2u /* Marked interrupt */
#define INTR_IBEG           0x3u /* Flag to idle */
#define INTR_IEND           0x4u /* Idle to flag */
#define INTR_EOL            0x5u /* End of list */
#define INTR_CMDI           0x6u /* First word of command read / REX */
#define INTR_XCMP           0x8u /* Transmission of frame complete */
#define INTR_SBRI           0x9u /* BRI status change */
#define INTR_FXDT           0xAu /* Fixed data change (SSP) */
#define INTR_CHIL           0xBu /* CHI lost frame sync */
#define INTR_COLL           0xBu
#define INTR_UNDR           0xFu /* DMA underrun */

/* SDP flags */
#define SDP_D               0x00001000u /* Direction: 1 = transmit (mem -> CHI) */
#define SDP_B               0x00000800u /* Mode: 1 = byte/transparent */
#define SDP_CLR             0x00000080u /* Clear pipe */
#define SDP_CMDMASK         0x00000300u /* 0=idle, 0x100=clear, 0x200=normal, 0x300=fixed */

/* Descriptor word 0 flags */
#define TD_EOF              0x80000000u
#define TD_DCNT_MASK        0x00003FFFu
#define TD_FINT             0x00800000u
#define TD_BINT             0x00400000u
#define TD_IDLE             0x00200000u
#define TD_TDC              0x00010000u /* Transmit descriptor complete (status word 3) */

static const uint32_t cs4215_rates[8] = {
    8000u, 16000u, 27428u, 32000u, 11025u, 22050u, 44100u, 48000u
};

static int16_t ulaw_decode(uint8_t u)
{
    u = (uint8_t)~u;
    int sign = u & 0x80;
    int exp = (u >> 4) & 7;
    int mant = u & 0x0F;
    int sample = ((mant << 3) + 0x84) << exp;
    sample -= 0x84;
    return (int16_t)(sign ? -sample : sample);
}

static int16_t alaw_decode(uint8_t a)
{
    a ^= 0x55u;
    int sign = a & 0x80;
    int exp = (a >> 4) & 7;
    int mant = a & 0x0F;
    int sample = exp ? (((mant << 4) + 0x108) << (exp - 1)) : ((mant << 4) + 8);
    return (int16_t)(sign ? sample : -sample);
}

static void update_irq(dbri_t *d)
{
    bool level = ((d->reg0 & STS_G) != 0) && ((d->reg1 & MODE_IR) != 0);
    if (level != d->irq_level) {
        d->irq_level = level;
        if (d->cfg.irq) {
            d->cfg.irq(d->cfg.ctx, level);
        }
    }
}

static void post_intr(dbri_t *d, uint32_t channel, uint32_t code, uint32_t field)
{
    if (d->intrq_cur == 0 || !d->cfg.dvma_write32 || !d->cfg.dvma_read32) {
        return;
    }
    uint32_t word = (1u << 31) | ((channel & 0x3Fu) << 24) | ((code & 0xFu) << 20) | (field & 0xFFFFFu);
    d->cfg.dvma_write32(d->cfg.ctx, d->intrq_cur + d->intrq_idx * 4u, word);
    d->intrq_idx++;
    if (d->intrq_idx >= 64u) {
        /* Word 0 of each 64-word block points to the next block */
        uint32_t next = d->cfg.dvma_read32(d->cfg.ctx, d->intrq_cur);
        d->intrq_cur = next ? next : d->intrq_base;
        d->intrq_idx = 1u;
    }
    d->reg1 |= MODE_IR;
    update_irq(d);
}

static void update_sample_step(dbri_t *d)
{
    uint32_t hz = d->sample_hz ? d->sample_hz : DBRI_AUDIO_HZ;
    uint32_t cpu_hz = d->cfg.cpu_hz ? d->cfg.cpu_hz : 50000000u;
    d->sample_step_clk = cpu_hz / hz;
    if (d->sample_step_clk == 0) {
        d->sample_step_clk = 1;
    }
}

static void cs4215_apply_control(dbri_t *d, uint32_t w)
{
    d->cs_ctrl[0] = (uint8_t)(w >> 24);
    d->cs_ctrl[1] = (uint8_t)(w >> 16);
    d->cs_ctrl[2] = (uint8_t)(w >> 8);
    d->cs_ctrl[3] = (uint8_t)w;

    /* Byte 0: [7:5] DFS (rate), [4] ST (stereo), [3:2] OLB/CLB, [1:0] DFR (format) */
    uint8_t dfs = (d->cs_ctrl[0] >> 5) & 7u;
    d->sample_hz = cs4215_rates[dfs];
    d->stereo = (d->cs_ctrl[0] & 0x10u) != 0;
    d->format = d->cs_ctrl[0] & 3u;

    /* Byte 1: [5:0] LOA output attenuation (0..63) */
    d->out_atten = d->cs_ctrl[1] & 0x3Fu;

    /* Status echo: bit 7 of byte 0 mirrors CLB (bit 2), byte 3 = CS4215 rev D (0x0D) */
    d->cs_stat[0] = (d->cs_ctrl[0] & 0x04u) ? 0x80u : 0x00u;
    d->cs_stat[1] = 0x00u;
    d->cs_stat[2] = 0x00u;
    d->cs_stat[3] = 0x0Du;
    update_sample_step(d);
}

static void cs4215_deliver_status(dbri_t *d)
{
    if (d->rx_ctrl_pipe < 0 || d->rx_ctrl_pipe >= DBRI_PIPES) {
        return;
    }
    uint32_t st = ((uint32_t)d->cs_stat[0] << 24) | ((uint32_t)d->cs_stat[1] << 16) |
                  ((uint32_t)d->cs_stat[2] << 8) | (uint32_t)d->cs_stat[3];
    dbri_pipe_t *p = &d->pipe[d->rx_ctrl_pipe];
    if (p->short_data != st) {
        p->short_data = st;
        /* Fixed data change interrupt carries low 16 bits or 20 bits; also populate DMA if present */
        if (p->desc && d->cfg.dvma_read32 && d->cfg.dvma_write8) {
            uint32_t buf = d->cfg.dvma_read32(d->cfg.ctx, p->desc + 4u);
            if (buf) {
                for (uint32_t i = 0; i < 4u; i++) {
                    d->cfg.dvma_write8(d->cfg.ctx, buf + i, d->cs_stat[i]);
                }
            }
            post_intr(d, (uint32_t)d->rx_ctrl_pipe, INTR_BRDY, p->desc & 0xFFFFFu);
        } else {
            post_intr(d, (uint32_t)d->rx_ctrl_pipe, INTR_FXDT, st & 0xFFFFFu);
        }
    }
}

static bool load_tx_desc(dbri_t *d, dbri_pipe_t *p)
{
    if (!p->desc || !d->cfg.dvma_read32) {
        p->active = false;
        return false;
    }
    uint32_t w0 = d->cfg.dvma_read32(d->cfg.ctx, p->desc + 0u);
    uint32_t w1 = d->cfg.dvma_read32(d->cfg.ctx, p->desc + 4u);
    uint32_t w2 = d->cfg.dvma_read32(d->cfg.ctx, p->desc + 8u);
    p->data_len = w0 & TD_DCNT_MASK;
    p->data_addr = w1;
    p->next_desc = w2;
    p->data_pos = 0;
    if (p->data_len == 0) {
        /* Empty descriptor: mark complete and follow chain */
        if (d->cfg.dvma_write32) {
            d->cfg.dvma_write32(d->cfg.ctx, p->desc + 12u, TD_TDC);
        }
        p->desc = p->next_desc;
        if (!p->desc) {
            p->active = false;
            return false;
        }
        return load_tx_desc(d, p);
    }
    p->active = true;
    return true;
}

static void run_cmdq(dbri_t *d, uint64_t clk)
{
    if (!d->cmdqp || !d->cfg.dvma_read32) {
        return;
    }
    if (d->reg0 & STS_P) {
        return;
    }
    for (int limit = 0; limit < 256; limit++) {
        uint32_t cmd = d->cfg.dvma_read32(d->cfg.ctx, d->cmdqp);
        uint32_t op = (cmd >> 28) & 0xFu;
        uint32_t next_pc = d->cmdqp + 4u;

        switch (op) {
        case CMD_WAIT:
            return;

        case CMD_PAUSE:
            d->cmdqp = next_pc;
            d->reg0 |= STS_P;
            post_intr(d, 38u, INTR_CMDI, cmd & 0xFFFFu);
            return;

        case CMD_JMP: {
            uint32_t target = d->cfg.dvma_read32(d->cfg.ctx, d->cmdqp + 4u);
            d->cmdqp = target;
            if (!target) {
                return;
            }
            continue;
        }

        case CMD_IIQ: {
            uint32_t addr = d->cfg.dvma_read32(d->cfg.ctx, d->cmdqp + 4u);
            d->intrq_base = addr;
            d->intrq_cur = addr;
            d->intrq_idx = 1u;
            next_pc = d->cmdqp + 8u;
            break;
        }

        case CMD_REX:
            post_intr(d, 38u, INTR_CMDI, cmd & 0xFFFFu);
            break;

        case CMD_SDP: {
            uint32_t pipe = cmd & 0x1Fu;
            uint32_t addr = d->cfg.dvma_read32(d->cfg.ctx, d->cmdqp + 4u);
            next_pc = d->cmdqp + 8u;
            dbri_pipe_t *p = &d->pipe[pipe];
            p->sdp = cmd;
            p->dir_tx = (cmd & SDP_D) != 0;
            if (cmd & SDP_CLR) {
                p->active = false;
                p->desc = 0;
                p->data_len = 0;
                p->data_pos = 0;
            }
            if (addr) {
                p->desc = addr;
                if (p->dir_tx) {
                    if (load_tx_desc(d, p)) {
                        d->tx_audio_pipe = (int)pipe;
                        if (d->next_sample_clk == 0) {
                            d->next_sample_clk = clk + d->sample_step_clk;
                        }
                    }
                } else {
                    d->rx_ctrl_pipe = (int)pipe;
                    if ((d->reg2 & PIO0_DATA_MODE) == 0) {
                        cs4215_deliver_status(d);
                    }
                }
            }
            break;
        }

        case CMD_CDP: {
            uint32_t pipe = cmd & 0x1Fu;
            dbri_pipe_t *p = &d->pipe[pipe];
            if (p->dir_tx && !p->active && p->desc) {
                if (load_tx_desc(d, p)) {
                    d->tx_audio_pipe = (int)pipe;
                    if (d->next_sample_clk == 0) {
                        d->next_sample_clk = clk + d->sample_step_clk;
                    }
                }
            }
            break;
        }

        case CMD_DTS: {
            uint32_t w1 = d->cfg.dvma_read32(d->cfg.ctx, d->cmdqp + 4u);
            uint32_t w2 = d->cfg.dvma_read32(d->cfg.ctx, d->cmdqp + 8u);
            next_pc = d->cmdqp + 12u;
            uint32_t pipe = cmd & 0x1Fu;
            d->pipe[pipe].length = (uint16_t)((w1 >> 24) & 0xFFu);
            d->pipe[pipe].cycle = (uint16_t)((w1 >> 14) & 0x3FFu);
            (void)w2;
            break;
        }

        case CMD_SSP: {
            uint32_t pipe = cmd & 0x1Fu;
            uint32_t val = d->cfg.dvma_read32(d->cfg.ctx, d->cmdqp + 4u);
            next_pc = d->cmdqp + 8u;
            d->pipe[pipe].short_data = val;
            if ((d->reg2 & PIO0_DATA_MODE) == 0) {
                cs4215_apply_control(d, val);
                cs4215_deliver_status(d);
            }
            break;
        }

        case CMD_CHI:
            break;

        case CMD_CDM:
            d->chi_tx_en = (cmd & 0x04u) != 0;
            d->chi_rx_en = (cmd & 0x02u) != 0;
            if (d->chi_tx_en && d->tx_audio_pipe >= 0 && d->pipe[d->tx_audio_pipe].active &&
                d->next_sample_clk == 0) {
                d->next_sample_clk = clk + d->sample_step_clk;
            }
            break;

        case CMD_NT:
        case CMD_TE:
        case CMD_CDEC:
        case CMD_TEST:
            break;

        default:
            return;
        }

        d->cmdqp = next_pc;
        if (d->reg0 & STS_S) {
            return;
        }
    }
}

void dbri_init(dbri_t *d, const dbri_config_t *cfg)
{
    memset(d, 0, sizeof(*d));
    d->cfg = *cfg;
    dbri_reset(d);
}

void dbri_reset(dbri_t *d)
{
    dbri_config_t cfg = d->cfg;
    memset(d, 0, sizeof(*d));
    d->cfg = cfg;
    d->reg2 = PIO2_CODEC_PRES | PIO1_RESET_N;
    d->tx_audio_pipe = -1;
    d->rx_ctrl_pipe = -1;
    d->sample_hz = DBRI_AUDIO_HZ;
    d->format = 1u; /* mu-law default */
    d->cs_stat[3] = 0x0Du; /* CS4215 revision D */
    update_sample_step(d);
    update_irq(d);
}

uint32_t dbri_read(dbri_t *d, uint32_t off, uint64_t clk)
{
    dbri_sync(d, clk);
    switch (off & 0x3Cu) {
    case 0x00: return d->reg0;
    case 0x04: return d->reg1;
    case 0x08: return d->reg2 | PIO2_CODEC_PRES;
    case 0x20: return d->cmdqp;
    case 0x24: return d->intrq_cur;
    default:   return 0;
    }
}

void dbri_write(dbri_t *d, uint32_t off, uint32_t val, uint64_t clk)
{
    dbri_sync(d, clk);
    switch (off & 0x3Cu) {
    case 0x00:
        if (val & STS_R) {
            dbri_reset(d);
            return;
        }
        d->reg0 = val;
        update_irq(d);
        if (!(d->reg0 & STS_P) && d->cmdqp) {
            run_cmdq(d, clk);
        }
        break;
    case 0x04:
        /* Writing 0 clears IR, or writing REG1 updates mode */
        d->reg1 = val & ~MODE_IR;
        update_irq(d);
        break;
    case 0x08:
        d->reg2 = (val & 0xFFu) | PIO2_CODEC_PRES;
        if ((d->reg2 & PIO0_DATA_MODE) == 0) {
            cs4215_deliver_status(d);
        }
        break;
    case 0x20:
        d->cmdqp = val;
        run_cmdq(d, clk);
        break;
    case 0x24:
        d->intrq_base = val;
        d->intrq_cur = val;
        d->intrq_idx = 1u;
        break;
    default:
        break;
    }
}

uint64_t dbri_next_event(const dbri_t *d)
{
    if (d->tx_audio_pipe >= 0 && d->pipe[d->tx_audio_pipe].active && d->next_sample_clk > 0) {
        return d->next_sample_clk;
    }
    return UINT64_MAX;
}

static int16_t read_one_channel(dbri_t *d, dbri_pipe_t *p)
{
    if (!d->cfg.dvma_read8 || p->data_pos >= p->data_len) {
        return 0;
    }
    switch (d->format) {
    case 0: { /* 16-bit signed big-endian linear */
        if (p->data_pos + 2u > p->data_len) {
            p->data_pos = p->data_len;
            return 0;
        }
        uint8_t hi = d->cfg.dvma_read8(d->cfg.ctx, p->data_addr + p->data_pos);
        uint8_t lo = d->cfg.dvma_read8(d->cfg.ctx, p->data_addr + p->data_pos + 1u);
        p->data_pos += 2u;
        return (int16_t)(((uint16_t)hi << 8) | lo);
    }
    case 1: /* 8-bit mu-law */
        return ulaw_decode(d->cfg.dvma_read8(d->cfg.ctx, p->data_addr + p->data_pos++));
    case 2: /* 8-bit A-law */
        return alaw_decode(d->cfg.dvma_read8(d->cfg.ctx, p->data_addr + p->data_pos++));
    default: { /* 8-bit linear */
        int8_t s = (int8_t)d->cfg.dvma_read8(d->cfg.ctx, p->data_addr + p->data_pos++);
        return (int16_t)(s << 8);
    }
    }
}

void dbri_sync(dbri_t *d, uint64_t clk)
{
    if (d->tx_audio_pipe < 0) {
        return;
    }
    dbri_pipe_t *p = &d->pipe[d->tx_audio_pipe];
    if (!p->active || d->next_sample_clk == 0 || clk < d->next_sample_clk) {
        return;
    }
    uint32_t hz = d->sample_hz ? d->sample_hz : DBRI_AUDIO_HZ;
    int max_steps = 512;
    while (p->active && clk >= d->next_sample_clk && max_steps-- > 0) {
        d->next_sample_clk += d->sample_step_clk;

        if ((d->reg2 & PIO0_DATA_MODE) == 0) {
            /* Control mode DMA transfer: consume 4 bytes as control word */
            if (p->data_pos + 4u <= p->data_len && d->cfg.dvma_read8) {
                uint32_t w = ((uint32_t)d->cfg.dvma_read8(d->cfg.ctx, p->data_addr + p->data_pos) << 24) |
                             ((uint32_t)d->cfg.dvma_read8(d->cfg.ctx, p->data_addr + p->data_pos + 1u) << 16) |
                             ((uint32_t)d->cfg.dvma_read8(d->cfg.ctx, p->data_addr + p->data_pos + 2u) << 8) |
                             (uint32_t)d->cfg.dvma_read8(d->cfg.ctx, p->data_addr + p->data_pos + 3u);
                p->data_pos += 4u;
                cs4215_apply_control(d, w);
                cs4215_deliver_status(d);
            } else {
                p->data_pos = p->data_len;
            }
        } else {
            /* Data mode audio sample */
            int32_t s = read_one_channel(d, p);
            if (d->stereo) {
                int32_t r = read_one_channel(d, p);
                s = (s + r) / 2;
            }
            /* Apply rough output attenuation (6-bit LOA: 0 = full, 63 = mute) */
            if (d->out_atten >= 60u) {
                s = 0;
            } else if (d->out_atten > 0u) {
                int shift = (int)(d->out_atten / 4u);
                if (shift > 14) {
                    s = 0;
                } else {
                    s >>= shift;
                }
            }
            d->resample_acc += DBRI_AUDIO_HZ;
            while (d->resample_acc >= hz) {
                d->resample_acc -= hz;
                if (d->cfg.audio_out) {
                    d->cfg.audio_out(d->cfg.ctx, (int16_t)s);
                }
            }
        }

        if (p->data_pos >= p->data_len) {
            uint32_t done_desc = p->desc;
            if (d->cfg.dvma_write32) {
                d->cfg.dvma_write32(d->cfg.ctx, done_desc + 12u, TD_TDC);
            }
            post_intr(d, (uint32_t)d->tx_audio_pipe, INTR_BRDY, done_desc & 0xFFFFFu);
            p->desc = p->next_desc;
            if (!p->desc || !load_tx_desc(d, p)) {
                p->active = false;
                d->next_sample_clk = 0;
                post_intr(d, (uint32_t)d->tx_audio_pipe, INTR_EOL, done_desc & 0xFFFFFu);
                break;
            }
        }
    }
    if (p->active && clk >= d->next_sample_clk) {
        d->next_sample_clk = clk + d->sample_step_clk;
    }
}
