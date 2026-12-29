/*
 * Xiaomi Redmi K50 (rubens, MT6895) STMicroelectronics FingerTip S (FTM5) touchscreen driver
 * plus MT6363 (SID=4) + KPD (0x1c00e000) physical keys driver (boot-arg mtk_keys=1).
 * Touch uses MT6895 GPIO bit-bang SPI Mode 0 on SPI2 pins (GPIO 109..112), IRQ GPIO 135,
 * RESET GPIO 3, DVDD_EN GPIO 118, and enables AVDD 3.3V (MT6368 VTP) via PMIF SWINF_2.
 * Feeds /dev/hakios-touch via hakios_touch_post(). Enabled by boot-arg touchscreen=1.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/board/input.h>
#include <sys/systm.h>

#include "kernel.h"
#include "board.h"
#include "log.h"
#include "time.h"

/* MT6895 GPIO controller */
#define MTK_GPIO_PHYS           0x10005000UL
#define MTK_GPIO_SIZE           0x1000UL

#define GPIO_DIR_SET(n)         (0x004u + (n) * 0x10u)
#define GPIO_DIR_CLR(n)         (0x008u + (n) * 0x10u)
#define GPIO_DOUT_SET(n)        (0x104u + (n) * 0x10u)
#define GPIO_DOUT_CLR(n)        (0x108u + (n) * 0x10u)
#define GPIO_DIN(n)             (0x200u + (n) * 0x10u)
#define GPIO_MODE_REG(pin)      (0x300u + ((pin) / 8u) * 0x10u)
#define GPIO_MODE_SHIFT(pin)    (((pin) % 8u) * 4u)

#define GROUP_OF(pin)           ((pin) / 32u)
#define BIT_OF(pin)             (1u << ((pin) % 32u))

/* MT6895 PMIF/SPMI SWINF_2 (strictly within declared 0x8ff window; NEVER access >= 0x900) */
#define PMIF_BASE               0x1c804000UL
#define PMIF_SIZE_DECLARED      0x08ffUL
#define PMIF_SWINF_2_ACC        0x880u
#define PMIF_SWINF_2_WDATA      0x884u
#define PMIF_SWINF_2_RDATA      0x894u
#define PMIF_SWINF_2_VLD_CLR    0x8a4u
#define PMIF_SWINF_2_STA        0x8a8u
#define PMIF_CMD_WRITE          (1u << 29)
#define PMIF_CMD_READ8(sid, a)  (0xc0000000u | ((uint32_t)(sid) << 24) | ((uint32_t)(a) & 0xffffu))
#define PMIF_CMD_WRITE8(sid, a) (PMIF_CMD_READ8((sid), (a)) | PMIF_CMD_WRITE)
#define PMIF_STA_FSM(sta)       (((uint32_t)(sta) >> 1) & 7u)
#define PMIF_STA_ERR            (1u << 18)
#define PMIF_FSM_IDLE           0u
#define PMIF_FSM_WFVLDCLR       6u
#define PMIF_SID_MT6363         4u
#define PMIF_SID_MT6368         5u

/* MT6368 registers (verified from mt6368-regulator.h / mt6368-regulator.c) */
#define MT6368_HWCID_LO         0x0008u
#define MT6368_HWCID_HI         0x0009u
#define MT6368_LDO_VTP_CON0     0x1c87u /* bit0=EN, bit1=LP */
#define MT6368_LDO_VTP_VOCAL    0x1da4u /* [3:0] */
#define MT6368_LDO_VTP_VOSEL    0x1da5u /* [3:0], ldo_volt_table1[0x0D] = 3.30V */
#define MT6368_VTP_VOSEL_3V3    0x0du

/* MT6363 key status & MT6895 keypad (verified from ref-hakios-xaga & rubens_live.dts) */
#define MT6363_HWCID_LO         0x0008u
#define MT6363_HWCID_HI         0x0009u
#define MT6363_KEYS_STATE       0x001eu /* bit1=power, bit3=home(vol_up); active-low */
#define MT6363_KEYS_ALT         0x002au /* TOPSTATUS candidate; same bits */
#define MT6363_POWER_BIT        1u
#define MT6363_HOME_BIT         3u

#define KPD_PHYS                0x1c00e000UL
#define KPD_SIZE                0x1000UL
#define KPD_STATE_FIRST         0x04u
#define KPD_STATE_REGS          5u
#define KPD_LINES               (KPD_STATE_REGS * 16u)
#define KPD_DEBOUNCE            0x18u
#define KPD_SEL                 0x20u /* bit0=0: single-key mode (rubens use-extend-type=0) */
#define KPD_EN                  0x24u /* bit0=1: enable scanning */
#define KPD_LINE_VOLDOWN        0u    /* hw-init-map[0] = 0x72 (KEY_VOLUMEDOWN) */

/* K50 (rubens) touch wiring from rubens_live.dts */
#define PIN_RST                 3u
#define PIN_MI                  109u
#define PIN_CS                  110u
#define PIN_MO                  111u
#define PIN_CLK                 112u
#define PIN_DVDD                118u
#define PIN_IRQ                 135u

/* Panel super-resolution coordinate bounds from rubens_live.dts */
#define FTM5_X_MAX              14400u  /* 0x3840 */
#define FTM5_Y_MAX              32000u  /* 0x7d00 */
#define FTM5_SLOTS              10u

/* ST FTM5 SPI protocol */
#define FTS_OP_HW_REG_W         0xFAu
#define FTS_OP_HW_REG_R         0xFBu
#define FTS_OP_FIFO_READ        0x87u
#define FTS_OP_SCAN_MODE        0xA0u

#define FTS_ADDR_CHIP_ID        0x20000000u
#define FTS_ADDR_FW_VER         0x20000004u
#define FTS_ADDR_ICR            0x2000002Du
#define FTS_ICR_SPI4            0x02u

#define FTS_EVENT_SIZE          8u
#define FTS_FIFO_DEPTH          32u
#define FTS_XFER_MAX            (2u + FTS_EVENT_SIZE * FTS_FIFO_DEPTH)

#define FTS_EVT_NOEVENT         0x00u
#define FTS_EVT_READY           0x03u
#define FTS_CLASS_ENTER         0x1u
#define FTS_CLASS_MOTION        0x2u
#define FTS_CLASS_LEAVE         0x3u
#define FTS_CLASS_ERROR         0xFu
#define FTS_ERR_WATCHDOG        0x06u
#define FTS_ERR_ESD             0xF0u

static vm_offset_t mtk_gpio;
static vm_offset_t mtk_pmif;
static vm_offset_t mtk_kpd;
static uint8_t spi_tx[FTS_XFER_MAX];
static uint8_t spi_rx[FTS_XFER_MAX];
static uint8_t fifo_buf[FTS_EVENT_SIZE * FTS_FIFO_DEPTH];

static struct {
        bool down;
        uint32_t x;
        uint32_t y;
} mtk_slot[FTM5_SLOTS];

static uint32_t mtk_touch_flip;
static uint32_t mtk_touch_trace;
static uint32_t mtk_fts_scan = 0x01u;
static uint32_t mtk_keys_reg = MT6363_KEYS_STATE;

static inline uint32_t
gpio_rd(uint32_t off)
{
        return *(volatile uint32_t *)(mtk_gpio + off);
}

static inline void
gpio_wr(uint32_t off, uint32_t val)
{
        *(volatile uint32_t *)(mtk_gpio + off) = val;
}

static inline uint16_t
kpd_rd16(uint32_t off)
{
        __asm__ volatile ("dsb sy" ::: "memory");
        uint16_t v = *(volatile uint16_t *)(mtk_kpd + off);
        __asm__ volatile ("dsb sy" ::: "memory");
        return v;
}

static inline void
kpd_wr16(uint32_t off, uint16_t val)
{
        __asm__ volatile ("dsb sy" ::: "memory");
        *(volatile uint16_t *)(mtk_kpd + off) = val;
        __asm__ volatile ("dsb sy" ::: "memory");
}

static inline void
pin_as_gpio(uint32_t pin)
{
        uint32_t reg = GPIO_MODE_REG(pin);
        uint32_t shift = GPIO_MODE_SHIFT(pin);
        gpio_wr(reg, gpio_rd(reg) & ~(0xfu << shift));
}

static inline void
pin_dir_out(uint32_t pin)
{
        gpio_wr(GPIO_DIR_SET(GROUP_OF(pin)), BIT_OF(pin));
}

static inline void
pin_dir_in(uint32_t pin)
{
        gpio_wr(GPIO_DIR_CLR(GROUP_OF(pin)), BIT_OF(pin));
}

static inline void
pin_out(uint32_t pin, bool high)
{
        gpio_wr(high ? GPIO_DOUT_SET(GROUP_OF(pin)) : GPIO_DOUT_CLR(GROUP_OF(pin)), BIT_OF(pin));
}

static inline bool
pin_in(uint32_t pin)
{
        return (gpio_rd(GPIO_DIN(GROUP_OF(pin))) & BIT_OF(pin)) != 0;
}

static inline void
pin_settle(void)
{
        (void)gpio_rd(GPIO_DIN(GROUP_OF(PIN_CLK)));
        (void)gpio_rd(GPIO_DIN(GROUP_OF(PIN_CLK)));
}

/* ---- Minimal safe MT6895 PMIF SWINF_2 accessor (window <= 0x8ff) ---- */

static inline uint32_t
pmif_rd(uint32_t off)
{
        if (off != PMIF_SWINF_2_STA && off != PMIF_SWINF_2_RDATA) {
                return 0xffffffffu;
        }
        __asm__ volatile ("dsb sy" ::: "memory");
        uint32_t v = *(volatile uint32_t *)(mtk_pmif + off);
        __asm__ volatile ("dsb sy" ::: "memory");
        return v;
}

static inline void
pmif_wr(uint32_t off, uint32_t val)
{
        if (off != PMIF_SWINF_2_ACC && off != PMIF_SWINF_2_WDATA &&
            off != PMIF_SWINF_2_VLD_CLR) {
                return;
        }
        __asm__ volatile ("dsb sy" ::: "memory");
        *(volatile uint32_t *)(mtk_pmif + off) = val;
        __asm__ volatile ("dsb sy" ::: "memory");
}

static bool
pmif_wait_fsm(uint32_t want)
{
        uint64_t deadline = now_us() + 50000ULL; /* 50 ms budget */
        for (unsigned n = 0; n < 20000u; n++) {
                uint32_t sta = pmif_rd(PMIF_SWINF_2_STA);
                if (sta & PMIF_STA_ERR) {
                        return false;
                }
                if (PMIF_STA_FSM(sta) == want) {
                        return true;
                }
                if (now_us() >= deadline) {
                        return false;
                }
                __asm__ volatile ("yield" ::: "memory");
        }
        return false;
}

static bool
pmif_wait_idle(void)
{
        uint32_t sta = pmif_rd(PMIF_SWINF_2_STA);
        if (sta & PMIF_STA_ERR) {
                return false;
        }
        if (PMIF_STA_FSM(sta) == PMIF_FSM_IDLE) {
                return true;
        }
        if (PMIF_STA_FSM(sta) == PMIF_FSM_WFVLDCLR) {
                pmif_wr(PMIF_SWINF_2_VLD_CLR, 1u);
        }
        return pmif_wait_fsm(PMIF_FSM_IDLE);
}

static int
pmif_read8(uint32_t sid, uint16_t addr, uint8_t *out)
{
        if (mtk_pmif == 0 || out == NULL) {
                return -1;
        }
        hakios_spmi_lock();
        if (!pmif_wait_idle()) {
                hakios_spmi_unlock();
                return -2;
        }
        pmif_wr(PMIF_SWINF_2_ACC, PMIF_CMD_READ8(sid, addr));
        if (!pmif_wait_fsm(PMIF_FSM_WFVLDCLR)) {
                hakios_spmi_unlock();
                return -3;
        }
        uint8_t byte = (uint8_t)(pmif_rd(PMIF_SWINF_2_RDATA) & 0xffu);
        pmif_wr(PMIF_SWINF_2_VLD_CLR, 1u);
        bool ok = pmif_wait_fsm(PMIF_FSM_IDLE);
        hakios_spmi_unlock();
        if (!ok) {
                return -4;
        }
        *out = byte;
        return 0;
}

static int
pmif_write8(uint32_t sid, uint16_t addr, uint8_t val)
{
        if (mtk_pmif == 0) {
                return -1;
        }
        hakios_spmi_lock();
        if (!pmif_wait_idle()) {
                hakios_spmi_unlock();
                return -2;
        }
        pmif_wr(PMIF_SWINF_2_WDATA, (uint32_t)val);
        pmif_wr(PMIF_SWINF_2_ACC, PMIF_CMD_WRITE8(sid, addr));
        bool ok = pmif_wait_fsm(PMIF_FSM_IDLE);
        hakios_spmi_unlock();
        return ok ? 0 : -3;
}

static int
pmif_rmw8(uint32_t sid, uint16_t addr, uint8_t mask, uint8_t val)
{
        uint8_t cur = 0;
        int rc = pmif_read8(sid, addr, &cur);
        if (rc != 0) {
                return rc;
        }
        uint8_t nxt = (uint8_t)((cur & ~mask) | (val & mask));
        return pmif_write8(sid, addr, nxt);
}

static void
ftm5_enable_avdd_vtp(void)
{
        if (mtk_pmif == 0) {
                hakios_say("mtk_fts: pmif not mapped; skipping VTP write\n");
                return;
        }
        uint8_t cid_lo = 0, cid_hi = 0, con0 = 0, vsel = 0, vcal = 0;
        int r0 = pmif_read8(PMIF_SID_MT6368, MT6368_HWCID_LO, &cid_lo);
        int r1 = pmif_read8(PMIF_SID_MT6368, MT6368_HWCID_HI, &cid_hi);
        int r2 = pmif_read8(PMIF_SID_MT6368, MT6368_LDO_VTP_CON0, &con0);
        int r3 = pmif_read8(PMIF_SID_MT6368, MT6368_LDO_VTP_VOSEL, &vsel);
        int r4 = pmif_read8(PMIF_SID_MT6368, MT6368_LDO_VTP_VOCAL, &vcal);

        hakios_say("mtk_fts: mt6368 cid=%02x%02x vtp_pre con0=%02x vsel=%02x vcal=%02x (rc=%d,%d,%d,%d,%d)\n",
            cid_hi, cid_lo, con0, vsel, vcal, r0, r1, r2, r3, r4);

        if (r0 != 0 || r1 != 0 || r2 != 0 || r3 != 0 || r4 != 0) {
                return;
        }
        if ((cid_lo == 0x00u && cid_hi == 0x00u) || (cid_lo == 0xffu && cid_hi == 0xffu)) {
                hakios_say("mtk_fts: mt6368 cid invalid, skipping VTP write\n");
                return;
        }

        int w1 = pmif_rmw8(PMIF_SID_MT6368, MT6368_LDO_VTP_VOSEL, 0x0fu, MT6368_VTP_VOSEL_3V3);
        int w2 = pmif_rmw8(PMIF_SID_MT6368, MT6368_LDO_VTP_VOCAL, 0x0fu, 0x00u);
        int w3 = pmif_rmw8(PMIF_SID_MT6368, MT6368_LDO_VTP_CON0, 0x03u, 0x01u); /* EN=1, LP=0 */
        sleep_ms(5);

        uint8_t p_con0 = 0, p_vsel = 0, p_vcal = 0;
        (void)pmif_read8(PMIF_SID_MT6368, MT6368_LDO_VTP_CON0, &p_con0);
        (void)pmif_read8(PMIF_SID_MT6368, MT6368_LDO_VTP_VOSEL, &p_vsel);
        (void)pmif_read8(PMIF_SID_MT6368, MT6368_LDO_VTP_VOCAL, &p_vcal);
        hakios_say("mtk_fts: mt6368 vtp_post con0=%02x vsel=%02x vcal=%02x (w=%d,%d,%d)\n",
            p_con0, p_vsel, p_vcal, w1, w2, w3);
}

static void
mtk_fts_pins_init(void)
{
        const uint32_t pins[] = { PIN_MI, PIN_CS, PIN_MO, PIN_CLK, PIN_IRQ, PIN_RST, PIN_DVDD };
        for (unsigned i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
                pin_as_gpio(pins[i]);
        }
        pin_out(PIN_CS, true);
        pin_out(PIN_CLK, false);
        pin_out(PIN_MO, false);
        pin_out(PIN_DVDD, true);
        pin_out(PIN_RST, true);

        pin_dir_out(PIN_CS);
        pin_dir_out(PIN_CLK);
        pin_dir_out(PIN_MO);
        pin_dir_out(PIN_DVDD);
        pin_dir_out(PIN_RST);
        pin_dir_in(PIN_MI);
        pin_dir_in(PIN_IRQ);
        __asm__ volatile ("dsb sy" ::: "memory");
        pin_settle();
}

static void
spi_xfer(const uint8_t *tx, uint8_t *rx, uint32_t len)
{
        pin_out(PIN_CLK, false);
        pin_out(PIN_CS, false);
        pin_settle();

        for (uint32_t i = 0; i < len; i++) {
                uint8_t out = tx ? tx[i] : 0x00u;
                uint8_t in = 0;
                for (int bit = 7; bit >= 0; bit--) {
                        pin_out(PIN_MO, ((out >> bit) & 1u) != 0);
                        pin_settle();
                        pin_out(PIN_CLK, true);
                        pin_settle();
                        in = (uint8_t)((in << 1) | (pin_in(PIN_MI) ? 1u : 0u));
                        pin_out(PIN_CLK, false);
                        pin_settle();
                }
                if (rx) {
                        rx[i] = in;
                }
        }
        pin_out(PIN_CS, true);
        pin_settle();
}

static void
ftm5_hw_write(uint32_t addr, const uint8_t *data, uint32_t len)
{
        if (5u + len > FTS_XFER_MAX) {
                return;
        }
        spi_tx[0] = FTS_OP_HW_REG_W;
        spi_tx[1] = (uint8_t)(addr >> 24);
        spi_tx[2] = (uint8_t)(addr >> 16);
        spi_tx[3] = (uint8_t)(addr >> 8);
        spi_tx[4] = (uint8_t)(addr);
        for (uint32_t i = 0; i < len; i++) {
                spi_tx[5u + i] = data[i];
        }
        spi_xfer(spi_tx, spi_rx, 5u + len);
}

static void
ftm5_hw_read(uint32_t addr, uint8_t *out, uint32_t len)
{
        uint32_t total = 6u + len;
        if (total > FTS_XFER_MAX) {
                return;
        }
        spi_tx[0] = FTS_OP_HW_REG_R;
        spi_tx[1] = (uint8_t)(addr >> 24);
        spi_tx[2] = (uint8_t)(addr >> 16);
        spi_tx[3] = (uint8_t)(addr >> 8);
        spi_tx[4] = (uint8_t)(addr);
        for (uint32_t i = 5u; i < total; i++) {
                spi_tx[i] = 0;
        }
        spi_xfer(spi_tx, spi_rx, total);
        for (uint32_t i = 0; i < len; i++) {
                out[i] = spi_rx[6u + i];
        }
}

static void
ftm5_read_fifo(uint8_t *out, uint32_t count)
{
        uint32_t bytes = count * FTS_EVENT_SIZE;
        uint32_t total = 2u + bytes;
        if (count == 0 || count > FTS_FIFO_DEPTH || total > FTS_XFER_MAX) {
                return;
        }
        spi_tx[0] = FTS_OP_FIFO_READ;
        for (uint32_t i = 1u; i < total; i++) {
                spi_tx[i] = 0;
        }
        spi_xfer(spi_tx, spi_rx, total);
        for (uint32_t i = 0; i < bytes; i++) {
                out[i] = spi_rx[2u + i];
        }
}

static void
ftm5_set_scan(uint8_t mode, uint8_t settings)
{
        spi_tx[0] = FTS_OP_SCAN_MODE;
        spi_tx[1] = mode;
        spi_tx[2] = settings;
        spi_xfer(spi_tx, spi_rx, 3u);
}

static void
ftm5_log_raw(const char *tag, const uint8_t *ev)
{
        hakios_say("mtk_fts: %s %02x %02x %02x %02x %02x %02x %02x %02x (irq=%d)\n",
            tag, ev[0], ev[1], ev[2], ev[3], ev[4], ev[5], ev[6], ev[7],
            pin_in(PIN_IRQ) ? 1 : 0);
}

static void
ftm5_drain_fifo(const char *tag, unsigned max_ev)
{
        uint8_t ev[FTS_EVENT_SIZE];
        for (unsigned i = 0; i < max_ev; i++) {
                ftm5_read_fifo(ev, 1u);
                if (ev[0] == FTS_EVT_NOEVENT) {
                        break;
                }
                if (mtk_touch_trace) {
                        ftm5_log_raw(tag, ev);
                }
        }
}

static void
ftm5_release_all(void)
{
        for (uint32_t id = 0; id < FTM5_SLOTS; id++) {
                if (mtk_slot[id].down) {
                        mtk_slot[id].down = false;
                        hakios_touch_post(HAKIOS_TOUCH_UP, id, mtk_slot[id].x, mtk_slot[id].y);
                }
        }
}

static void
ftm5_map_coords(uint32_t raw_x, uint32_t raw_y, uint32_t *out_x, uint32_t *out_y)
{
        uint32_t nx, ny;

        if (raw_x > FTM5_X_MAX) raw_x = FTM5_X_MAX;
        if (raw_y > FTM5_Y_MAX) raw_y = FTM5_Y_MAX;
        if (mtk_touch_flip & 4u) {
                nx = (uint32_t)((uint64_t)raw_y * 65535u / FTM5_Y_MAX);
                ny = (uint32_t)((uint64_t)raw_x * 65535u / FTM5_X_MAX);
        } else {
                nx = (uint32_t)((uint64_t)raw_x * 65535u / FTM5_X_MAX);
                ny = (uint32_t)((uint64_t)raw_y * 65535u / FTM5_Y_MAX);
        }
        if (mtk_touch_flip & 1u) nx = 65535u - nx;
        if (mtk_touch_flip & 2u) ny = 65535u - ny;
        *out_x = nx;
        *out_y = ny;
}

static bool
ftm5_bringup(bool do_sensing)
{
        uint8_t icr = FTS_ICR_SPI4;
        uint8_t id[2] = { 0, 0 };
        uint8_t fw[2] = { 0, 0 };
        uint8_t ev[FTS_EVENT_SIZE];
        bool saw_ready = false;

        /* Ensure AVDD 3.3V (MT6368 VTP) and DVDD 1.8V (GPIO 118) are both up before reset */
        ftm5_enable_avdd_vtp();
        pin_out(PIN_DVDD, true);
        sleep_ms(10);

        for (unsigned attempt = 1; attempt <= 2; attempt++) {
                pin_out(PIN_RST, false);
                sleep_ms(15);
                pin_out(PIN_RST, true);
                sleep_ms(20);

                /* Force 4-wire SPI mode before reading hardware registers */
                ftm5_hw_write(FTS_ADDR_ICR, &icr, 1u);
                sleep_ms(5);

                ftm5_hw_read(FTS_ADDR_CHIP_ID, id, 2u);
                ftm5_hw_read(FTS_ADDR_FW_VER, fw, 2u);

                for (unsigned p = 0; p < 40; p++) {
                        ftm5_read_fifo(ev, 1u);
                        if (ev[0] == FTS_EVT_READY) {
                                saw_ready = true;
                                break;
                        }
                        if (ev[0] == FTS_EVT_NOEVENT) {
                                sleep_ms(2);
                        }
                }

                if (!((id[0] == 0x00u && id[1] == 0x00u) || (id[0] == 0xFFu && id[1] == 0xFFu))) {
                        break;
                }
                sleep_ms(30);
        }

        hakios_say("mtk_fts: id=%02x %02x fw=%02x %02x ready=%d irq=%d\n",
            id[0], id[1], fw[0], fw[1], saw_ready ? 1 : 0, pin_in(PIN_IRQ) ? 1 : 0);

        if ((id[0] == 0x00u && id[1] == 0x00u) || (id[0] == 0xFFu && id[1] == 0xFFu)) {
                return false;
        }

        ftm5_drain_fifo("boot_ev", 8u);

        if (do_sensing) {
                ftm5_set_scan(0x00u, 0x00u); /* SENSE_OFF */
                sleep_ms(50);
                ftm5_drain_fifo("off_ev", 8u);
                ftm5_set_scan(0x00u, (uint8_t)mtk_fts_scan); /* SENSE_ON */
                sleep_ms(20);
                ftm5_drain_fifo("on_ev", 8u);
                hakios_say("mtk_fts: sensing enabled (scan=0x%02x super-res %ux%u flip=%u)\n",
                    mtk_fts_scan, FTM5_X_MAX, FTM5_Y_MAX, mtk_touch_flip);
        }
        return true;
}

static void
mtk_fts_thread(__unused void *param, __unused wait_result_t wr)
{
        uint32_t idle_ticks = 0;
        uint32_t logged_events = 0;
        uint32_t raw_logged = 0;

        if (!ftm5_bringup(true)) {
                hakios_say("mtk_fts: chip did not answer on SPI2; polling disabled\n");
                return;
        }

        for (;;) {
                bool irq_low = !pin_in(PIN_IRQ);
                if (!irq_low && (++idle_ticks < 8u)) {
                        sleep_ms(5);
                        continue;
                }
                idle_ticks = 0;

                ftm5_read_fifo(fifo_buf, 1u);
                if (fifo_buf[0] == FTS_EVT_NOEVENT) {
                        sleep_ms(5);
                        continue;
                }

                uint32_t more = fifo_buf[7] & 0x1Fu;
                if (more > FTS_FIFO_DEPTH - 1u) {
                        more = FTS_FIFO_DEPTH - 1u;
                }
                if (more > 0) {
                        ftm5_read_fifo(fifo_buf + FTS_EVENT_SIZE, more);
                }
                uint32_t total = 1u + more;
                bool need_rearm = false;

                for (uint32_t i = 0; i < total; i++) {
                        const uint8_t *ev = fifo_buf + i * FTS_EVENT_SIZE;
                        if (ev[0] == FTS_EVT_NOEVENT) {
                                break;
                        }
                        if (mtk_touch_trace && raw_logged < 16u) {
                                ftm5_log_raw("raw", ev);
                                raw_logged++;
                        }
                        if (ev[0] == FTS_EVT_READY) {
                                ftm5_release_all();
                                need_rearm = true;
                                continue;
                        }
                        uint32_t cls = ev[0] >> 4;
                        if (cls == FTS_CLASS_ENTER || cls == FTS_CLASS_MOTION) {
                                uint32_t ttype = ev[1] & 0x0Fu;
                                uint32_t id = (ev[1] >> 4) & 0x0Fu;
                                if (id >= FTM5_SLOTS) {
                                        continue;
                                }
                                if (ttype == 0x05u) { /* hover */
                                        if (mtk_slot[id].down) {
                                                mtk_slot[id].down = false;
                                                hakios_touch_post(HAKIOS_TOUCH_UP, id, mtk_slot[id].x, mtk_slot[id].y);
                                        }
                                        continue;
                                }
                                if (ttype < 0x01u || ttype > 0x04u) {
                                        continue;
                                }
                                uint32_t raw_x = ((uint32_t)ev[3] << 8) | ev[2];
                                uint32_t raw_y = ((uint32_t)ev[5] << 8) | ev[4];
                                uint32_t nx, ny;
                                ftm5_map_coords(raw_x, raw_y, &nx, &ny);

                                bool was_down = mtk_slot[id].down;
                                mtk_slot[id].down = true;
                                mtk_slot[id].x = nx;
                                mtk_slot[id].y = ny;

                                uint32_t ptype = was_down ? HAKIOS_TOUCH_MOVE : HAKIOS_TOUCH_DOWN;
                                hakios_touch_post(ptype, id, nx, ny);
                                if (mtk_touch_trace || (!was_down && logged_events < 5u)) {
                                        hakios_say("mtk_fts: %s id=%u raw=(%u,%u) norm=(%u,%u)\n",
                                            was_down ? "MOVE" : "DOWN", id, raw_x, raw_y, nx, ny);
                                        logged_events++;
                                }
                        } else if (cls == FTS_CLASS_LEAVE) {
                                uint32_t id = (ev[1] >> 4) & 0x0Fu;
                                if (id < FTM5_SLOTS && mtk_slot[id].down) {
                                        mtk_slot[id].down = false;
                                        hakios_touch_post(HAKIOS_TOUCH_UP, id, mtk_slot[id].x, mtk_slot[id].y);
                                        if (mtk_touch_trace || logged_events < 6u) {
                                                hakios_say("mtk_fts: UP id=%u\n", id);
                                                logged_events++;
                                        }
                                }
                        } else if (cls == FTS_CLASS_ERROR) {
                                if (ev[1] == FTS_ERR_WATCHDOG || ev[1] == FTS_ERR_ESD) {
                                        hakios_say("mtk_fts: chip error %02x %02x, re-arming\n", ev[1], ev[2]);
                                        ftm5_release_all();
                                        need_rearm = true;
                                }
                        }
                }

                if (need_rearm) {
                        (void)ftm5_bringup(true);
                }
                sleep_ms(4);
        }
}

/* ---- K50 physical keys: MT6363 (SID=4) Power/VolUp + KPD (0x1c00e000) VolDown ---- */

struct mtk_key_state {
        uint32_t button;
        uint32_t bit_or_line;
        bool from_pmic;
        bool seen_idle;
        bool cand_down;
        bool down;
};

static struct mtk_key_state mtk_keys[] = {
        { HAKIOS_BUTTON_LOCK,        MT6363_POWER_BIT, true,  false, false, false },
        { HAKIOS_BUTTON_VOLUME_UP,   MT6363_HOME_BIT,  true,  false, false, false },
        { HAKIOS_BUTTON_VOLUME_DOWN, KPD_LINE_VOLDOWN, false, false, false, false },
};

static void
kpd_read_settled(uint16_t into[KPD_STATE_REGS])
{
        for (unsigned r = 0; r < KPD_STATE_REGS; r++) {
                into[r] = kpd_rd16(KPD_STATE_FIRST + r * 4u);
        }
        spin_us(50);
        for (unsigned r = 0; r < KPD_STATE_REGS; r++) {
                into[r] |= kpd_rd16(KPD_STATE_FIRST + r * 4u);
        }
}

static void
mtk_keys_update(struct mtk_key_state *k, bool raw_down, uint32_t *log_budget)
{
        if (!raw_down) {
                k->seen_idle = true;
        }
        if (!k->seen_idle) {
                k->cand_down = false;
                return;
        }
        if (raw_down == k->down) {
                k->cand_down = raw_down;
                return;
        }
        if (raw_down != k->cand_down) {
                k->cand_down = raw_down;
                return;
        }
        k->down = raw_down;
        hakios_touch_post(raw_down ? HAKIOS_BUTTON_DOWN : HAKIOS_BUTTON_UP, k->button, 0, 0);
        if (*log_budget > 0) {
                hakios_say("mtk_keys: btn=%u %s\n", k->button, raw_down ? "DOWN" : "UP");
                (*log_budget)--;
        }
}

static void
mtk_keys_thread(__unused void *param, __unused wait_result_t wr)
{
        bool pmic_ok = false;
        bool kpd_ok = (mtk_kpd != 0);
        uint8_t prev_main = 0, prev_alt = 0;
        bool have_main = false, have_alt = false;
        uint16_t kpd_prev[KPD_STATE_REGS];
        uint32_t log_budget = 24u;
        uint32_t raw_log_budget = 24u;

        if (mtk_pmif != 0) {
                uint8_t cid_lo = 0, cid_hi = 0, r1e = 0, r2a = 0;
                int rc0 = pmif_read8(PMIF_SID_MT6363, MT6363_HWCID_LO, &cid_lo);
                int rc1 = pmif_read8(PMIF_SID_MT6363, MT6363_HWCID_HI, &cid_hi);
                int rc2 = pmif_read8(PMIF_SID_MT6363, MT6363_KEYS_STATE, &r1e);
                int rc3 = pmif_read8(PMIF_SID_MT6363, MT6363_KEYS_ALT, &r2a);
                hakios_say("mtk_keys: mt6363 cid=%02x%02x reg=0x%02x r1e=%02x r2a=%02x (rc=%d,%d,%d,%d)\n",
                    cid_hi, cid_lo, mtk_keys_reg, r1e, r2a, rc0, rc1, rc2, rc3);
                if (rc0 == 0 && rc1 == 0 &&
                    !((cid_lo == 0x00u && cid_hi == 0x00u) || (cid_lo == 0xffu && cid_hi == 0xffu))) {
                        pmic_ok = true;
                        if (rc2 == 0) {
                                prev_main = (mtk_keys_reg == MT6363_KEYS_ALT) ? r2a : r1e;
                                have_main = (mtk_keys_reg == MT6363_KEYS_ALT) ? (rc3 == 0) : true;
                        } else if (mtk_keys_reg == MT6363_KEYS_ALT && rc3 == 0) {
                                prev_main = r2a;
                                have_main = true;
                        }
                        if (rc3 == 0) {
                                prev_alt = r2a;
                                have_alt = true;
                        }
                }
        }

        if (kpd_ok) {
                uint16_t sel = kpd_rd16(KPD_SEL);
                uint16_t en = kpd_rd16(KPD_EN);
                uint16_t deb = kpd_rd16(KPD_DEBOUNCE);
                if ((en & 1u) == 0u) {
                        kpd_wr16(KPD_EN, (uint16_t)(en | 1u));
                        en = kpd_rd16(KPD_EN);
                }
                kpd_read_settled(kpd_prev);
                hakios_say("mtk_keys: kpd sel=%04x en=%04x deb=%04x mem0=%04x mem1=%04x\n",
                    sel, en, deb, kpd_prev[0], kpd_prev[1]);
                if (sel & 1u) {
                        hakios_say("mtk_keys: kpd warning: KP_SEL bit0 is 1 (extended mode)\n");
                }
        }

        if (!pmic_ok && !kpd_ok) {
                hakios_say("mtk_keys: neither MT6363 nor KPD available; polling disabled\n");
                return;
        }

        for (;;) {
                if (pmic_ok) {
                        uint8_t cur = 0;
                        if (pmif_read8(PMIF_SID_MT6363, (uint16_t)mtk_keys_reg, &cur) == 0) {
                                if (!have_main || cur != prev_main) {
                                        if (have_main && raw_log_budget > 0) {
                                                hakios_say("mtk_keys: pmic 0x%02x %02x->%02x\n",
                                                    mtk_keys_reg, prev_main, cur);
                                                raw_log_budget--;
                                        }
                                        prev_main = cur;
                                        have_main = true;
                                }
                                for (unsigned i = 0; i < sizeof(mtk_keys) / sizeof(mtk_keys[0]); i++) {
                                        if (mtk_keys[i].from_pmic) {
                                                bool down = ((cur >> mtk_keys[i].bit_or_line) & 1u) == 0u;
                                                mtk_keys_update(&mtk_keys[i], down, &log_budget);
                                        }
                                }
                        }
                        if (mtk_keys_reg != MT6363_KEYS_ALT && raw_log_budget > 0) {
                                uint8_t alt = 0;
                                if (pmif_read8(PMIF_SID_MT6363, MT6363_KEYS_ALT, &alt) == 0) {
                                        if (have_alt && alt != prev_alt) {
                                                hakios_say("mtk_keys: pmic 0x2a %02x->%02x\n", prev_alt, alt);
                                                raw_log_budget--;
                                        }
                                        prev_alt = alt;
                                        have_alt = true;
                                }
                        }
                }

                if (kpd_ok) {
                        uint16_t cur[KPD_STATE_REGS];
                        kpd_read_settled(cur);
                        for (unsigned r = 0; r < KPD_STATE_REGS; r++) {
                                uint16_t diff = cur[r] ^ kpd_prev[r];
                                if (diff != 0 && raw_log_budget > 0) {
                                        for (unsigned b = 0; b < 16u && raw_log_budget > 0; b++) {
                                                if (diff & (1u << b)) {
                                                        unsigned line = r * 16u + b;
                                                        unsigned is_down = ((cur[r] >> b) & 1u) == 0u;
                                                        hakios_say("mtk_keys: kpd line=%u -> %u\n", line, is_down);
                                                        raw_log_budget--;
                                                }
                                        }
                                }
                                kpd_prev[r] = cur[r];
                        }
                        for (unsigned i = 0; i < sizeof(mtk_keys) / sizeof(mtk_keys[0]); i++) {
                                if (!mtk_keys[i].from_pmic && mtk_keys[i].bit_or_line < KPD_LINES) {
                                        unsigned r = mtk_keys[i].bit_or_line / 16u;
                                        unsigned b = mtk_keys[i].bit_or_line % 16u;
                                        bool down = ((cur[r] >> b) & 1u) == 0u;
                                        mtk_keys_update(&mtk_keys[i], down, &log_budget);
                                }
                        }
                }

                sleep_ms(20);
        }
}

void
hakios_mtk_fts_init(void)
{
        int32_t asked = 0;
        int32_t keys_asked = 0;

        PE_parse_boot_argn("touchscreen", &asked, sizeof(asked));
        PE_parse_boot_argn("mtk_keys", &keys_asked, sizeof(keys_asked));
        if (asked == 0 && keys_asked == 0) {
                return;
        }

        if (mtk_pmif == 0) {
                mtk_pmif = ml_io_map(PMIF_BASE, PMIF_SIZE_DECLARED);
                if (mtk_pmif == 0) {
                        hakios_say("mtk_fts: pmif ml_io_map(0x%lx) failed\n", PMIF_BASE);
                }
        }

        if (asked != 0) {
                PE_parse_boot_argn("touch_flip", &mtk_touch_flip, sizeof(mtk_touch_flip));
                PE_parse_boot_argn("touch_trace", &mtk_touch_trace, sizeof(mtk_touch_trace));
                PE_parse_boot_argn("fts_scan", &mtk_fts_scan, sizeof(mtk_fts_scan));

                mtk_gpio = ml_io_map(MTK_GPIO_PHYS, MTK_GPIO_SIZE);
                if (mtk_gpio == 0) {
                        hakios_say("mtk_fts: ml_io_map(0x%lx) failed\n", MTK_GPIO_PHYS);
                } else {
                        mtk_fts_pins_init();
                        if (asked < 0) {
                                (void)ftm5_bringup(false);
                        } else {
                                thread_t th = THREAD_NULL;
                                if (kernel_thread_start(mtk_fts_thread, NULL, &th) == KERN_SUCCESS) {
                                        thread_deallocate(th);
                                        hakios_say("mtk_fts: polling thread started (SPI2 GPIO 109..112, IRQ 135, RST 3, DVDD 118)\n");
                                } else {
                                        hakios_say("mtk_fts: failed to start polling thread\n");
                                }
                        }
                }
        }

        if (keys_asked != 0) {
                uint32_t reg_arg = 0;
                if (PE_parse_boot_argn("mtk_keys_reg", &reg_arg, sizeof(reg_arg)) && reg_arg <= 0xffffu) {
                        mtk_keys_reg = reg_arg;
                }
                mtk_kpd = ml_io_map(KPD_PHYS, KPD_SIZE);
                if (mtk_kpd == 0) {
                        hakios_say("mtk_keys: kpd ml_io_map(0x%lx) failed\n", KPD_PHYS);
                }
                thread_t kth = THREAD_NULL;
                if (kernel_thread_start(mtk_keys_thread, NULL, &kth) == KERN_SUCCESS) {
                        thread_deallocate(kth);
                        hakios_say("mtk_keys: polling thread started (MT6363 SID4 reg=0x%02x + KPD 0x%lx)\n",
                            mtk_keys_reg, KPD_PHYS);
                } else {
                        hakios_say("mtk_keys: failed to start polling thread\n");
                }
        }
}

/* Exported locked SWINF_2 wrappers for Stage-1 Mali probe (MT6368 VBUCK2). */
int
hakios_mtk_pmif_read8(uint32_t sid, uint16_t addr, uint8_t *out)
{
	if (out == NULL) {
		return -1;
	}
	hakios_spmi_lock();
	if (mtk_pmif == 0) {
		mtk_pmif = ml_io_map(PMIF_BASE, PMIF_SIZE_DECLARED);
	}
	hakios_spmi_unlock();
	return pmif_read8(sid, addr, out);
}

int
hakios_mtk_pmif_write8(uint32_t sid, uint16_t addr, uint8_t val)
{
	hakios_spmi_lock();
	if (mtk_pmif == 0) {
		mtk_pmif = ml_io_map(PMIF_BASE, PMIF_SIZE_DECLARED);
	}
	hakios_spmi_unlock();
	return pmif_write8(sid, addr, val);
}
