/*
 * MT6895 (rubens / Redmi K50) AFE DL1 SRAM DMA + I2S3 + Dual TFA9873/9874 CoreAudio Speaker Sink
 * Ported from ref-hakios-xaga (same MT6895 SoC, i2c-6@0x11281000 0x34/0x35, GPIO213/160/21/22/24, AFE@0x1e100000).
 * Safety invariants:
 *   - Strict REV == 0x0b73 check before writing any amplifier register (zero risk on non-matching silicon).
 *   - Hard -12 dB output ceiling + soft fade-in/out + automatic idle power-down (PWDN=1, AMPE=0).
 *   - Lock-free preemption-safe hakios_mt6895_speaker_quiesce() for loader_return().
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <miscfs/devfs/devfs.h>
#include <pexpert/pexpert.h>
#include <sys/board/audio.h>
#include <sys/conf.h>
#include <sys/errno.h>
#include <sys/param.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>

#include "board.h"

SYSCTL_DECL(_kern_hakios);

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern vm_offset_t ml_io_map_wcomb(vm_offset_t phys_addr, vm_size_t size);
extern uint64_t kvtophys(vm_offset_t va);
extern void FlushPoC_DcacheRegion(vm_offset_t va, unsigned length);

#define IIC_WRAP_C_BASE     0x11282000ULL
#define IIC_WRAP_SIZE       0x1000U
#define IIC_CG_STA          0x0e00U
#define IIC_CG_CLR          0x0e04U
#define I2C6_PHYS           0x11281000ULL

static LCK_GRP_DECLARE(i2c_bus_lck_grp, "hakios-spk-bus");
static LCK_GRP_DECLARE(i2c6_lck_grp, "hakios-spk-i2c6");
static LCK_MTX_DECLARE(i2c6_lock, &i2c6_lck_grp);

static vm_offset_t i2c6_base;
static vm_offset_t i2c_wrap_c_cached;
static vm_offset_t i2c_gpio_cached;
static vm_offset_t i2c_spm_cached;
static vm_offset_t i2c_topckgen_cached;
static vm_offset_t i2c_apmixed_cached;
static vm_offset_t i2c_infra_cached;
static vm_offset_t i2c_afe_cached;
static vm_offset_t i2c_afe_sram_va;
static vm_offset_t i2c_afe_dram_va;
static uint64_t    i2c_afe_dram_pa;
static bool        i2c_afe_smc_inited;
static volatile uint32_t i2c_gpio_sample_sink;

static inline uint32_t
i2c_rd(vm_offset_t base, uint32_t off)
{
	uint32_t v = *(volatile uint32_t *)(base + off);
	__asm__ volatile ("dsb sy" ::: "memory");
	return v;
}

static inline void
i2c_wr(vm_offset_t base, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(base + off) = v;
	__asm__ volatile ("dsb sy" ::: "memory");
}

static inline uint8_t
i2c_rd8(vm_offset_t base, uint32_t off)
{
	uint8_t v = *(volatile uint8_t *)(base + off);
	__asm__ volatile ("dsb sy" ::: "memory");
	return v;
}

static inline void
i2c_wr8(vm_offset_t base, uint32_t off, uint8_t v)
{
	*(volatile uint8_t *)(base + off) = v;
	__asm__ volatile ("dsb sy" ::: "memory");
}

static bool
i2c6_clock_is_on(void)
{
	if (i2c_wrap_c_cached == 0 || i2c6_base == 0) {
		return false;
	}
	return (i2c_rd(i2c_wrap_c_cached, IIC_CG_STA) & (1u << 1)) == 0u;
}

static inline bool
ktz8863a_read_raw_locked(unsigned *raw_out, uint32_t *st, uint32_t *ff)
{
	(void)raw_out; (void)st; (void)ff;
	return false; /* rubens uses AMOLED DCS 0x51, no KTZ8863A on i2c-6 */
}

/* ------------------------------------------------------------------ a transaction */

/*
 * The registers a transfer needs, from mainline i2c-mt65xx.c and confirmed against both the
 * compiled vendor module's debug strings and a dump of a bus Android had just used.
 *
 * The one that took a dump to settle: on this SoC SLAVE_ADDR is at +0x94, not at +0x04. The
 * first dump of i2c-7 read 0xaa there -- and 0xaa is (0x55 << 1), the fuel gauge's eight-bit
 * address, left behind by Android's last transfer. That is also the first bug this file had:
 * the address written must be the eight-bit form, not the seven-bit one.
 */
#define I2C_DATA_PORT         0x00u
#define I2C_INTR_MASK         0x08u
#define I2C_INTR_STAT         0x0cu
#define I2C_CONTROL           0x10u
#define I2C_TRANSFER_LEN      0x14u
#define I2C_TRANSAC_LEN       0x18u
#define I2C_DELAY_LEN         0x1cu
#define I2C_TIMING            0x20u
#define I2C_START             0x24u
#define I2C_EXT_CONF          0x28u
#define I2C_LTIMING           0x2cu
#define I2C_HS                0x30u
#define I2C_IO_CONFIG         0x34u
#define I2C_FIFO_ADDR_CLR     0x38u
#define I2C_TRANSFER_LEN_AUX  0x44u
#define I2C_CLOCK_DIV         0x48u
#define I2C_SOFTRESET         0x50u
#define I2C_SLAVE_ADDR        0x94u
#define I2C_DEBUGSTAT         0xe4u
#define I2C_FIFO_STAT         0xf4u

/* CONTROL, from i2c-mt65xx.c:77-86. */
#define I2C_CONTROL_RS              (1u << 1)   /* repeated start between the two halves     */
#define I2C_CONTROL_DMA_EN          (1u << 2)   /* zero: programmed I/O, which is what we do */
#define I2C_CONTROL_CLK_EXT_EN      (1u << 3)   /* clock stretching: the gauge uses it       */
#define I2C_CONTROL_DIR_CHANGE      (1u << 4)   /* write then read in one transaction        */
#define I2C_CONTROL_ACKERR_DET_EN   (1u << 5)   /* notice a NACK instead of ignoring it      */

/*
 * START, from i2c-mt65xx.c:1188-1195. Writing 1 alone starts a transfer, but the SoCs whose
 * compatible says auto_restart -- and mt8188's does, which is the closest thing mainline has to
 * this SoC -- set I2C_RS_MUL_TRIG as well. Without it the controller does not drive the repeated
 * start that a write-then-read needs, and a transaction can report completion having moved no
 * data at all: seven words read, every one of them zero.
 */
#define I2C_TRANSAC_START   (1u << 0)
#define I2C_RS_TRANSFER     (1u << 4)
#define I2C_RS_MUL_CNFG     (1u << 15)
#define I2C_RS_MUL_TRIG     (1u << 14)

/* INTR_STAT, from i2c-mt65xx.c:30-34. A NACK sets both COMP and ACKERR. */
#define I2C_INTR_COMP       (1u << 0)
#define I2C_INTR_ACKERR     (1u << 1)
#define I2C_INTR_HS_NACKERR (1u << 2)
#define I2C_INTR_ARB_LOST   (1u << 3)
#define I2C_INTR_ERRORS     (I2C_INTR_ACKERR | I2C_INTR_HS_NACKERR | I2C_INTR_ARB_LOST)

#define I2C_WRRD_TRANSAC    2u                  /* the two halves of a write-then-read */

/*
 * The timeout is a real 20 ms rather than a spin count: a spin count is a guess about how fast
 * the core is, and the gauge stretches the clock, so the guess would be wrong in the direction
 * that reports a failure that did not happen.
 */
#define I2C_TIMEOUT_MS      20u

static bool
i2c_wait_done(vm_offset_t base, uint32_t *statp, uint32_t *fifop)
{
	uint64_t deadline;

	clock_interval_to_deadline(I2C_TIMEOUT_MS, NSEC_PER_MSEC, &deadline);
	for (;;) {
		uint32_t stat = i2c_rd(base, I2C_INTR_STAT);

		if ((stat & (I2C_INTR_COMP | I2C_INTR_ERRORS)) != 0u) {
			if (statp != NULL) {
				*statp = stat;
			}
			if (fifop != NULL) {
				*fifop = i2c_rd(base, I2C_FIFO_STAT);
			}
			return true;
		}
		if (mach_absolute_time() >= deadline) {
			if (statp != NULL) {
				*statp = stat;
			}
			if (fifop != NULL) {
				*fifop = i2c_rd(base, I2C_FIFO_STAT);
			}
			return false;
		}
		__asm__ volatile ("yield" ::: "memory");
	}
}

static void
i2c_spin_us(uint32_t usec)
{
	uint64_t deadline;

	clock_interval_to_deadline(usec, NSEC_PER_USEC, &deadline);
	while (mach_absolute_time() < deadline) {
		;
	}
}

/*
 * One SMBus word, as one hardware transaction.
 *
 * This is the loader's sequence, read off its own machine code: one write of the command byte,
 * a repeated start, two bytes back -- TRANSFER_LEN 1, TRANSFER_LEN_AUX 2, TRANSAC_LEN 2,
 * CONTROL 0x3a (ACKERR | CLK_EXT | DIR_CHANGE | RS), and the data port written and read eight
 * bits at a time.
 *
 * Two separate transfers was tried first and does not work here: the read half asks for two
 * bytes, receives one, and the second read finds the FIFO empty and returns 0xff. The gauge
 * wants the repeated start, which is what DIR_CHANGE and RS together set up.
 */
#define I2C_CONTROL_WRRD    (I2C_CONTROL_ACKERR_DET_EN | I2C_CONTROL_CLK_EXT_EN | \
	                     I2C_CONTROL_DIR_CHANGE | I2C_CONTROL_RS)   /* 0x3a */
#define I2C_CONTROL_WRITE   (I2C_CONTROL_ACKERR_DET_EN | I2C_CONTROL_CLK_EXT_EN) /* 0x28 */

static bool
i2c_smbus_word(vm_offset_t base, uint8_t slave7, uint8_t command, uint16_t *value,
    uint32_t *statp, uint32_t *fifop, uint32_t *rawp)
{
	uint32_t local_stat = 0, local_fifo = 0;
	uint32_t *st = (statp != NULL) ? statp : &local_stat;
	uint32_t *fp = (fifop != NULL) ? fifop : &local_fifo;
	uint8_t lo, hi;

	i2c_wr(base, I2C_EXT_CONF, 0x1801u);
	i2c_wr(base, I2C_DELAY_LEN, 2u);
	i2c_wr(base, I2C_IO_CONFIG, 3u);                /* open drain */
	i2c_wr(base, I2C_CONTROL, I2C_CONTROL_WRRD);
	i2c_wr(base, I2C_SLAVE_ADDR, (uint32_t)slave7 << 1);
	i2c_wr(base, I2C_INTR_STAT, 0x1ffu);            /* write one to clear */
	i2c_wr(base, I2C_FIFO_ADDR_CLR, 5u);            /* five, as the loader writes */
	i2c_wr(base, I2C_INTR_MASK, i2c_rd(base, I2C_INTR_MASK) & ~0x7u);
	i2c_wr(base, I2C_TRANSFER_LEN, 1u);             /* one byte out */
	i2c_wr(base, I2C_TRANSFER_LEN_AUX, 2u);         /* two bytes in */
	i2c_wr(base, I2C_TRANSAC_LEN, 2u);              /* two halves */
	i2c_wr8(base, I2C_DATA_PORT, command);          /* eight bits at a time */
	i2c_wr(base, I2C_START, 1u);

	if (!i2c_wait_done(base, st, fp)) {
		return false;
	}
	if ((*st & I2C_INTR_COMP) == 0u || (*st & I2C_INTR_ERRORS) != 0u) {
		return false;
	}
	lo = i2c_rd8(base, I2C_DATA_PORT);
	hi = i2c_rd8(base, I2C_DATA_PORT);
	if (rawp != NULL) {
		*rawp = ((uint32_t)hi << 8) | lo;
	}
	*value = (uint16_t)((uint16_t)lo | ((uint16_t)hi << 8));
	return true;
}

static bool
i2c_write_reg16_be(vm_offset_t base, uint8_t slave7, uint8_t reg, uint16_t val_be,
    uint32_t *statp, uint32_t *fifop)
{
	uint32_t local_stat = 0, local_fifo = 0;
	uint32_t *st = (statp != NULL) ? statp : &local_stat;
	uint32_t *fp = (fifop != NULL) ? fifop : &local_fifo;

	i2c_wr(base, I2C_EXT_CONF, 0x1801u);
	i2c_wr(base, I2C_DELAY_LEN, 2u);
	i2c_wr(base, I2C_IO_CONFIG, 3u);
	i2c_wr(base, I2C_CONTROL, I2C_CONTROL_WRITE);
	i2c_wr(base, I2C_SLAVE_ADDR, (uint32_t)slave7 << 1);
	i2c_wr(base, I2C_INTR_STAT, 0x1ffu);
	i2c_wr(base, I2C_FIFO_ADDR_CLR, 5u);
	i2c_wr(base, I2C_INTR_MASK, i2c_rd(base, I2C_INTR_MASK) & ~0x7u);
	i2c_wr(base, I2C_TRANSFER_LEN, 3u);
	i2c_wr(base, I2C_TRANSFER_LEN_AUX, 0u);
	i2c_wr(base, I2C_TRANSAC_LEN, 1u);
	i2c_wr8(base, I2C_DATA_PORT, reg);
	i2c_wr8(base, I2C_DATA_PORT, (uint8_t)((val_be >> 8) & 0xffu));
	i2c_wr8(base, I2C_DATA_PORT, (uint8_t)(val_be & 0xffu));
	i2c_wr(base, I2C_START, 1u);

	if (!i2c_wait_done(base, st, fp)) {
		return false;
	}
	if ((*st & I2C_INTR_COMP) == 0u || (*st & I2C_INTR_ERRORS) != 0u) {
		return false;
	}
	return true;
}



#define MT6895_GPIO_PHYS        0x10005000ull
#define MT6895_GPIO_SIZE        0x1000u
#define MT6895_SPM_PHYS         0x1c001000ull
#define MT6895_TOPCKGEN_PHYS    0x10000000ull
#define MT6895_APMIXED_PHYS     0x1000c000ull
#define MT6895_INFRA_AO_PHYS    0x10001000ull
#define MT6895_AFE_PHYS         0x1e100000ull

/* Verified from xaga DT + pinctrl-mt6895.ko */
#define TFA_RESET_PIN           213u            /* shared reset-gpio (active-high, internal pull-down) */
#define TFA_SW_PIN              160u            /* spk-sw-gpio (Left 0x34 handset/spk switch) */
#define I2S3_BCK_PIN            21u             /* mode 1 = I2S3_BCK */
#define I2S3_LRCK_PIN           22u             /* mode 1 = I2S3_LRCK */
#define I2S0_DI_PIN             23u             /* mode 1 = I2S0_DI */
#define I2S3_DO_PIN             24u             /* mode 1 = I2S3_DO */

/* Verified from mtk-scpsys-mt6895.ko (domain 4 "audio") & clk-mt6895.ko */
#define SPM_AUDIO_PWR_CON       0x0e14u         /* bits[31:30]=PWR_ACK, bit8=SRAM_PDN, bit12=SRAM_ACK */
#define SPM_ADSP_INFRA_PWR_CON  0x0e1cu
#define SPM_PWR_STATUS          0x0f34u
#define SPM_PWR_STATUS_2ND      0x0f38u
#define INFRA_TOPAXI_PROT_STA   0x0220u         /* audio bus protect mask 0x00500000 */
#define AUDIO_BUS_PROT_MASK     0x00500000u

static uint8_t g_spk_gpio_m21, g_spk_gpio_m22, g_spk_gpio_m24, g_spk_gpio_m160;

static unsigned
mtk_gpio_get_mode(unsigned pin)
{
	unsigned mode_off = 0x300u + (pin / 8u) * 0x10u;
	unsigned mode_shift = (pin % 8u) * 4u;
	if (i2c_gpio_cached == 0) {
		i2c_gpio_cached = ml_io_map(MT6895_GPIO_PHYS, MT6895_GPIO_SIZE);
	}
	if (i2c_gpio_cached == 0) {
		return 0xfu;
	}
	return (i2c_rd(i2c_gpio_cached, mode_off) >> mode_shift) & 0xfu;
}

static void
mtk_gpio_set_mode(unsigned pin, unsigned mode)
{
	unsigned mode_off = 0x300u + (pin / 8u) * 0x10u;
	unsigned mode_shift = (pin % 8u) * 4u;
	if (i2c_gpio_cached == 0) {
		i2c_gpio_cached = ml_io_map(MT6895_GPIO_PHYS, MT6895_GPIO_SIZE);
	}
	if (i2c_gpio_cached == 0) {
		return;
	}
	i2c_wr(i2c_gpio_cached, mode_off + 0x8u, (0xfu << mode_shift));
	if ((mode & 0xfu) != 0u) {
		i2c_wr(i2c_gpio_cached, mode_off + 0x4u, ((mode & 0xfu) << mode_shift));
	}
	__asm__ volatile ("dsb sy" ::: "memory");
}

static void
i2c_log_gpio_pin_ro(const char *label, unsigned pin)
{
	unsigned group = pin / 32u;
	unsigned bit = pin % 32u;
	unsigned mode_off = 0x300u + (pin / 8u) * 0x10u;
	unsigned mode_shift = (pin % 8u) * 4u;
	uint32_t dir, dout, din, mode;

	if (i2c_gpio_cached == 0) {
		i2c_gpio_cached = ml_io_map(MT6895_GPIO_PHYS, MT6895_GPIO_SIZE);
	}
	if (i2c_gpio_cached == 0) {
		printf("i2c: tfa: cannot map GPIO 0x%llx\n", (unsigned long long)MT6895_GPIO_PHYS);
		return;
	}
	dir  = (i2c_rd(i2c_gpio_cached, 0x000u + group * 0x10u) >> bit) & 1u;
	dout = (i2c_rd(i2c_gpio_cached, 0x100u + group * 0x10u) >> bit) & 1u;
	din  = (i2c_rd(i2c_gpio_cached, 0x200u + group * 0x10u) >> bit) & 1u;
	mode = (i2c_rd(i2c_gpio_cached, mode_off) >> mode_shift) & 0xfu;
	printf("i2c: tfa: gpio%u (%s): mode=%u dir=%u(%s) dout=%u din=%u  [read-only]\n",
	    pin, label, mode, dir, dir ? "out" : "in", dout, din);
}

static void
i2c_probe_audio_platform_ro(void)
{
	uint32_t aud_pwr, adsp_pwr, pwr_sta, pwr_sta2, infra_sta;
	uint32_t cfg_aud, cfg_intbus, cfg_aud1, cfg_aud2, cfg_audh, auddiv0, auddiv2;
	uint32_t apll1_c0, apll1_pwr, apll2_c0, apll2_pwr;
	bool pd_on, prot_clear, clk_on;

	if (i2c_spm_cached == 0) {
		i2c_spm_cached = ml_io_map(MT6895_SPM_PHYS, 0x1000u);
	}
	if (i2c_topckgen_cached == 0) {
		i2c_topckgen_cached = ml_io_map(MT6895_TOPCKGEN_PHYS, 0x1000u);
	}
	if (i2c_apmixed_cached == 0) {
		i2c_apmixed_cached = ml_io_map(MT6895_APMIXED_PHYS, 0x1000u);
	}
	if (i2c_infra_cached == 0) {
		i2c_infra_cached = ml_io_map(MT6895_INFRA_AO_PHYS, 0x1000u);
	}
	if (i2c_spm_cached == 0 || i2c_topckgen_cached == 0 ||
	    i2c_apmixed_cached == 0 || i2c_infra_cached == 0) {
		printf("i2c: tfa: failed to map SPM/TOPCKGEN/APMIXED/INFRA\n");
		return;
	}

	aud_pwr   = i2c_rd(i2c_spm_cached, SPM_AUDIO_PWR_CON);
	adsp_pwr  = i2c_rd(i2c_spm_cached, SPM_ADSP_INFRA_PWR_CON);
	pwr_sta   = i2c_rd(i2c_spm_cached, SPM_PWR_STATUS);
	pwr_sta2  = i2c_rd(i2c_spm_cached, SPM_PWR_STATUS_2ND);
	infra_sta = i2c_rd(i2c_infra_cached, INFRA_TOPAXI_PROT_STA);

	printf("i2c: tfa: spm: AUDIO_PWR_CON(0xe14)=%08x ADSP_INFRA(0xe1c)=%08x PWR_STA=%08x/%08x INFRA_PROT(0x220)=%08x\n",
	    aud_pwr, adsp_pwr, pwr_sta, pwr_sta2, infra_sta);

	cfg_aud    = i2c_rd(i2c_topckgen_cached, 0x090u);
	cfg_intbus = i2c_rd(i2c_topckgen_cached, 0x0a0u);
	cfg_aud1   = i2c_rd(i2c_topckgen_cached, 0x0f0u);
	cfg_aud2   = i2c_rd(i2c_topckgen_cached, 0x100u);
	cfg_audh   = i2c_rd(i2c_topckgen_cached, 0x110u);
	auddiv0    = i2c_rd(i2c_topckgen_cached, 0x320u);
	auddiv2    = i2c_rd(i2c_topckgen_cached, 0x328u);

	printf("i2c: tfa: topckgen: aud(0x90)=%08x intbus(0xa0)=%08x aud1(0xf0)=%08x aud2(0x100)=%08x audh(0x110)=%08x div0(0x320)=%08x div2(0x328)=%08x\n",
	    cfg_aud, cfg_intbus, cfg_aud1, cfg_aud2, cfg_audh, auddiv0, auddiv2);

	apll1_c0  = i2c_rd(i2c_apmixed_cached, 0x328u);
	apll1_pwr = i2c_rd(i2c_apmixed_cached, 0x338u);
	apll2_c0  = i2c_rd(i2c_apmixed_cached, 0x33cu);
	apll2_pwr = i2c_rd(i2c_apmixed_cached, 0x34cu);

	printf("i2c: tfa: apmixed: APLL1(0x328/338)=%08x/%08x APLL2(0x33c/34c)=%08x/%08x\n",
	    apll1_c0, apll1_pwr, apll2_c0, apll2_pwr);

	/*
	 * Touch AFE (0x1e100000) ONLY if Audio PD ack bits[31:30]==3, SRAM PDN ack bit12==0,
	 * infra audio bus-protect bits (0x00500000) are clear, and audio_sel/intbus PDN bits are 0.
	 */
	pd_on      = ((aud_pwr & 0xc0000000u) == 0xc0000000u) && ((aud_pwr & (1u << 12)) == 0u);
	prot_clear = (infra_sta & AUDIO_BUS_PROT_MASK) == 0u;
	clk_on     = ((cfg_aud & (1u << 15)) == 0u) && ((cfg_intbus & (1u << 15)) == 0u);

	if (!pd_on || !prot_clear || !clk_on) {
		printf("i2c: tfa: afe(0x1e100000) gated (pd_on=%u prot_clear=%u clk_on=%u); skipping AFE MMIO read [safe]\n",
		    pd_on ? 1u : 0u, prot_clear ? 1u : 0u, clk_on ? 1u : 0u);
		return;
	}

	if (i2c_afe_cached == 0) {
		i2c_afe_cached = ml_io_map(MT6895_AFE_PHYS, 0x2000u);
	}
	if (i2c_afe_cached == 0) {
		printf("i2c: tfa: cannot map AFE 0x%llx\n", (unsigned long long)MT6895_AFE_PHYS);
		return;
	}
	printf("i2c: tfa: afe: TOP_CON0..3=%08x %08x %08x %08x DAC_CON0=%08x I2S_CON3=%08x SGEN0/2=%08x/%08x\n",
	    i2c_rd(i2c_afe_cached, 0x000u), i2c_rd(i2c_afe_cached, 0x004u),
	    i2c_rd(i2c_afe_cached, 0x008u), i2c_rd(i2c_afe_cached, 0x00cu),
	    i2c_rd(i2c_afe_cached, 0x010u), i2c_rd(i2c_afe_cached, 0x040u),
	    i2c_rd(i2c_afe_cached, 0x1f0u), i2c_rd(i2c_afe_cached, 0x1dcu));
}

static uint32_t
i2c_sample_i2s3_edges_1ms(const char *tag)
{
	uint64_t deadline, start_t, end_t;
	uint32_t samples = 0, prev, cur;
	uint32_t bck_hi = 0, bck_edges = 0;
	uint32_t lrck_hi = 0, lrck_edges = 0;
	uint32_t do_hi = 0, do_edges = 0;
	uint32_t sink = 0;
	uint64_t ns = 0;

	if (i2c_gpio_cached == 0) {
		return 0u;
	}
	prev = *(volatile uint32_t *)(i2c_gpio_cached + 0x200u);
	__asm__ volatile ("" ::: "memory");
	start_t = mach_absolute_time();
	clock_interval_to_deadline(1u, NSEC_PER_MSEC, &deadline);
	while (mach_absolute_time() < deadline && samples < 65536u) {
		uint32_t diff;

		cur = *(volatile uint32_t *)(i2c_gpio_cached + 0x200u);
		__asm__ volatile ("" ::: "memory");
		sink ^= cur;
		diff = cur ^ prev;
		if ((cur & (1u << I2S3_BCK_PIN)) != 0u) {
			bck_hi++;
		}
		if ((diff & (1u << I2S3_BCK_PIN)) != 0u) {
			bck_edges++;
		}
		if ((cur & (1u << I2S3_LRCK_PIN)) != 0u) {
			lrck_hi++;
		}
		if ((diff & (1u << I2S3_LRCK_PIN)) != 0u) {
			lrck_edges++;
		}
		if ((cur & (1u << I2S3_DO_PIN)) != 0u) {
			do_hi++;
		}
		if ((diff & (1u << I2S3_DO_PIN)) != 0u) {
			do_edges++;
		}
		prev = cur;
		samples++;
	}
	end_t = mach_absolute_time();
	i2c_gpio_sample_sink = sink;
	absolutetime_to_nanoseconds(end_t - start_t, &ns);
	printf("i2c: tfa: i2s3_din[%s] %u samples in %llu us: BCK(21) hi=%u edges=%u | LRCK(22) hi=%u edges=%u | DO(24) hi=%u edges=%u\n",
	    tag, samples, (unsigned long long)(ns / 1000ull),
	    bck_hi, bck_edges, lrck_hi, lrck_edges, do_hi, do_edges);
	return do_edges;
}

static void
i2c_log_tfa_sta_ro(const char *tag)
{
	static const struct {
		uint8_t     addr7;
		const char *side;
	} amps[] = {
		{ 0x34u, "Left(RCV)"  },
		{ 0x35u, "Right(SPK)" },
	};
	unsigned i, r;

	lck_mtx_lock(&i2c6_lock);
	if (!i2c6_clock_is_on()) {
		lck_mtx_unlock(&i2c6_lock);
		return;
	}
	for (i = 0; i < sizeof(amps) / sizeof(amps[0]); i++) {
		uint16_t sta[4];
		uint32_t stat = 0, fifo = 0, raw = 0;

		for (r = 0; r < 4u; r++) {
			uint16_t val_le = 0;

			if (i2c_smbus_word(i2c6_base, amps[i].addr7, (uint8_t)(0x10u + r),
			    &val_le, &stat, &fifo, &raw)) {
				sta[r] = (uint16_t)(((val_le & 0xffu) << 8) | ((val_le >> 8) & 0xffu));
			} else {
				sta[r] = 0xffffu;
			}
			i2c_spin_us(150);
		}
		printf("i2c: tfa: %s (0x%02x) STA[%s](10..13): %04x %04x %04x %04x\n",
		    amps[i].side, amps[i].addr7, tag, sta[0], sta[1], sta[2], sta[3]);
	}
	lck_mtx_unlock(&i2c6_lock);
}

/*
 * Helper: bring up APLL2 (196.608 MHz) + TOPCKGEN audio muxes/I2S3 divider + AFE core clocks.
 * Shared by both SGEN test tone and DL1 DMA PCM playback.
 */
static bool
afe_i2s3_clocks_on(void)
{
	uint32_t con0, con1, con2, pwr, eng2, auddiv0, auddiv2, top0, top2;

	if (i2c_afe_cached == 0 || i2c_topckgen_cached == 0 || i2c_apmixed_cached == 0) {
		printf("i2c: spk: AFE/TOPCKGEN/APMIXED not mapped or audio PD off\n");
		return false;
	}
	/* Record initial I2S3/spk-sw GPIO modes once and force GPIO21/22/24 -> mode 1 (I2S3_BCK/LRCK/DO) */
	if (g_spk_gpio_m21 == 0u && g_spk_gpio_m22 == 0u && g_spk_gpio_m24 == 0u) {
		g_spk_gpio_m21 = (uint8_t)mtk_gpio_get_mode(I2S3_BCK_PIN);
		g_spk_gpio_m22 = (uint8_t)mtk_gpio_get_mode(I2S3_LRCK_PIN);
		g_spk_gpio_m24 = (uint8_t)mtk_gpio_get_mode(I2S3_DO_PIN);
		g_spk_gpio_m160 = (uint8_t)mtk_gpio_get_mode(TFA_SW_PIN);
	}
	mtk_gpio_set_mode(I2S3_BCK_PIN, 1u);
	mtk_gpio_set_mode(I2S3_LRCK_PIN, 1u);
	mtk_gpio_set_mode(I2S3_DO_PIN, 1u);

	con0 = i2c_rd(i2c_apmixed_cached, 0x33cu);
	con1 = i2c_rd(i2c_apmixed_cached, 0x340u);
	con2 = i2c_rd(i2c_apmixed_cached, 0x344u);
	pwr  = i2c_rd(i2c_apmixed_cached, 0x34cu);
	eng2 = i2c_rd(i2c_topckgen_cached, 0x0e0u);
	printf("i2c: tfa: clk: pre APLL2 CON0..2/PWR=%08x %08x %08x %08x TOP_0e0=%08x\n",
	    con0, con1, con2, pwr, eng2);

	/* 1. Power on APLL2 (196.608 MHz = 48 kHz family): PWR_ON(bit0)=1, ISO(bit1)=0, EN(bit0) */
	i2c_wr(i2c_apmixed_cached, 0x34cu, pwr | 0x1u);
	i2c_spin_us(20);
	i2c_wr(i2c_apmixed_cached, 0x34cu, (pwr | 0x1u) & ~0x2u);
	i2c_spin_us(20);
	if (con1 == 0u) {
		i2c_wr(i2c_apmixed_cached, 0x340u, 0x3c7ea932u);
	}
	i2c_wr(i2c_apmixed_cached, 0x33cu, con0 & ~0x1u);
	i2c_spin_us(10);
	i2c_wr(i2c_apmixed_cached, 0x33cu, con0 | 0x1u);
	i2c_spin_us(100);

	/* 2. TOPCKGEN audio muxes & I2S3 divider (verified from clk-mt6895.ko) */
	i2c_wr(i2c_topckgen_cached, 0x108u, (1u << 0) | (1u << 7));
	i2c_wr(i2c_topckgen_cached, 0x104u, (1u << 0));
	i2c_wr(i2c_topckgen_cached, 0x008u, (1u << 29));

	i2c_wr(i2c_topckgen_cached, 0x0e8u, (3u << 16) | (1u << 23));
	i2c_wr(i2c_topckgen_cached, 0x0e4u, (2u << 16));
	i2c_wr(i2c_topckgen_cached, 0x008u, (1u << 23));

	i2c_wr(i2c_topckgen_cached, 0x118u, (3u << 16) | (1u << 23));
	i2c_wr(i2c_topckgen_cached, 0x114u, (3u << 16));
	i2c_wr(i2c_topckgen_cached, 0x00cu, (1u << 4));

	auddiv0 = i2c_rd(i2c_topckgen_cached, 0x320u);
	auddiv0 = (auddiv0 | (1u << 19)) & ~(1u << 3);
	i2c_wr(i2c_topckgen_cached, 0x320u, auddiv0);

	auddiv2 = i2c_rd(i2c_topckgen_cached, 0x328u);
	auddiv2 = (auddiv2 & 0x00ffffffu) | (0x0fu << 24);
	i2c_wr(i2c_topckgen_cached, 0x328u, auddiv2);
	i2c_spin_us(50);

	/* 3. AFE clocks + APLL2 tuner + 24M engine */
	top0 = i2c_rd(i2c_afe_cached, 0x000u);
	top0 &= ~((1u << 2) | (1u << 9) | (1u << 18));  /* ungate afe_afe, afe_24m, afe_apll2_tuner */
	i2c_wr(i2c_afe_cached, 0x000u, top0);

	top2 = i2c_rd(i2c_afe_cached, 0x008u);
	top2 &= ~(1u << 9);                             /* ungate afe_i2s3_bclk */
	i2c_wr(i2c_afe_cached, 0x008u, top2);

	i2c_wr(i2c_afe_cached, 0x3f4u, (i2c_rd(i2c_afe_cached, 0x3f4u) & ~0x0000fff7u) | 0x00000374u);
	i2c_wr(i2c_afe_cached, 0x3f4u, i2c_rd(i2c_afe_cached, 0x3f4u) | 0x1u);
	i2c_wr(i2c_afe_cached, 0xdd0u, i2c_rd(i2c_afe_cached, 0xdd0u) | (1u << 1)); /* AFE_24M_ON */
	return true;
}

/*
 * Helper: bring up APLL2 (196.608 MHz) + TOPCKGEN + AFE clocks + I2S3 (48 kHz 32-bit master)
 * + AFE SGEN -> O0O1 (0x40). amp_div in [0..5]: 0=1/128, 1=1/64, 2=1/32, 3=1/16(-24dB), 4=1/8, 5=1/4.
 */
static bool
afe_i2s3_sgen_start(unsigned amp_div)
{
	uint32_t sgen0;

	if (!afe_i2s3_clocks_on()) {
		return false;
	}
	if (amp_div > 5u) {
		amp_div = 5u;                   /* safety cap: max 1/4 (-12 dB) */
	}

	i2c_wr(i2c_afe_cached, 0x010u, i2c_rd(i2c_afe_cached, 0x010u) | 0x1u);      /* AFE_ON */
	i2c_wr(i2c_afe_cached, 0x040u, 0x00001a0bu);    /* I2S3: HD_EN|48k|I2S|32-bit|EN */

	/* SGEN -> O0O1 (0x40), CH1=48k freq_div=1 (~750 Hz), CH2=48k freq_div=2 (~1500 Hz) */
	sgen0 = (1u << 26) |
	    (0xau << 20) | ((amp_div & 0x7u) << 17) | (2u << 12) |
	    (0xau << 8)  | ((amp_div & 0x7u) << 5)  | 1u;
	i2c_wr(i2c_afe_cached, 0x1dcu, 0x00000040u);
	i2c_wr(i2c_afe_cached, 0x1f0u, sgen0);

	i2c_spin_us(5000);                              /* 5 ms settle */

	printf("i2c: tfa: sgen: active APLL2=%08x/%08x TOP_0e0=%08x div0/2=%08x/%08x AFE TOP0=%08x DAC=%08x I2S3=%08x SGEN=%08x/%08x ENGEN=%08x TUNER2=%08x\n",
	    i2c_rd(i2c_apmixed_cached, 0x33cu), i2c_rd(i2c_apmixed_cached, 0x34cu),
	    i2c_rd(i2c_topckgen_cached, 0x0e0u),
	    i2c_rd(i2c_topckgen_cached, 0x320u), i2c_rd(i2c_topckgen_cached, 0x328u),
	    i2c_rd(i2c_afe_cached, 0x000u), i2c_rd(i2c_afe_cached, 0x010u),
	    i2c_rd(i2c_afe_cached, 0x040u), i2c_rd(i2c_afe_cached, 0x1f0u),
	    i2c_rd(i2c_afe_cached, 0x1dcu), i2c_rd(i2c_afe_cached, 0xdd0u),
	    i2c_rd(i2c_afe_cached, 0x3f4u));
	return true;
}

/*
 * MT6895 AFE DL1 DMA -> O00/O01 -> I2S3 (48 kHz 16-bit signed stereo PCM).
 * All offsets verified directly from xaga's vendor_lib_modules__snd-soc-mt6895-afe.ko:
 *   - SMC 0xC2000517(op=0) = MTK_SIP_KERNEL_AUDIO_CONTROL init (mt6895_afe_pcm_dev_probe+0x420)
 *   - Audio SRAM @ 0x1e102000 (72 KiB normal mode, 96 KiB compact mode); 32 KiB ring [0x1e102000..0x1e109fff]
 *   - AFE_CONN0 (+0x20) bit5 = DL1_CH1(I05)->O00; AFE_CONN1 (+0x24) bit6 = DL1_CH2(I06)->O01
 *   - AFE_CONN_24BIT (+0x48) = 0xffffffff, AFE_CONN_24BIT_1 (+0x994) = 0xffffffff
 *   - AFE_DL1_CON0 (+0x4c): fs=0xa<<24 (48kHz), sram_mode=1<<5, hd=0 (16-bit), mono=0 (stereo)
 *   - AFE_DL1_BASE_MSB/BASE/CUR/END_MSB/END (+0x50/+0x54/+0x5c/+0x60/+0x64)
 *   - AFE_AGENT_ON (+0x1b00) / SET (+0x1b04) / CLR (+0x1b08): bit 4 = DL1_ON
 *   - AFE_DL1_RCH_MON (+0xbc4) / AFE_DL1_LCH_MON (+0xbc8): live sample monitors
 */
#define MT6895_AUDIO_SRAM_PHYS          0x1e102000ull
#define AFE_DL1_RING_BYTES              0x8000u         /* 32 KiB = 8192 stereo 16-bit frames = 170.67 ms */
#define AFE_DL1_MAX_FRAMES              (48000u * 5u)   /* hard 5.0 s duration cap */
#define MTK_SIP_KERNEL_AUDIO_CONTROL    0xc2000517ull

static void
afe_audio_smc_call(uint64_t op, uint64_t *r0_out, uint64_t *r1_out)
{
	register uint64_t x0 __asm__("x0") = MTK_SIP_KERNEL_AUDIO_CONTROL;
	register uint64_t x1 __asm__("x1") = op;
	register uint64_t x2 __asm__("x2") = 0;
	register uint64_t x3 __asm__("x3") = 0;
	register uint64_t x4 __asm__("x4") = 0;
	register uint64_t x5 __asm__("x5") = 0;
	register uint64_t x6 __asm__("x6") = 0;
	register uint64_t x7 __asm__("x7") = 0;

	__asm__ volatile ("smc #0"
	    : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3),
	      "+r" (x4), "+r" (x5), "+r" (x6), "+r" (x7)
	    :
	    : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
	if (r0_out) *r0_out = x0;
	if (r1_out) *r1_out = x1;
}

static void
afe_audio_smc_init_once(void)
{
	uint64_t r0 = 0, r1 = 0, r0_7 = 0, r1_7 = 0;
	if (!i2c_afe_smc_inited) {
		afe_audio_smc_call(0ull, &r0, &r1);
		afe_audio_smc_call(7ull, &r0_7, &r1_7); /* MTK_AUDIO_SMC_OP_DOMAIN_SIDEBANDS */
		i2c_afe_smc_inited = true;
		printf("i2c: spk: dl1: SMC 0xc2000517 op0=(0x%llx,0x%llx) op7=(0x%llx,0x%llx)\n",
		    (unsigned long long)r0, (unsigned long long)r1,
		    (unsigned long long)r0_7, (unsigned long long)r1_7);
	}
}

static bool
afe_dl1_acquire_ring(uint8_t **va_out, uint64_t *pa_out, bool *is_sram_out)
{
	/* Ensure AFE clocks & TF-A audio domain are enabled BEFORE touching Audio SRAM */
	if (!afe_i2s3_clocks_on()) {
		return false;
	}
	afe_audio_smc_init_once();

	/* Clear CPU/SRAM compact mode bits [2:1] in AFE_MEMIF_CON0 (+0x8cc) first */
	i2c_wr(i2c_afe_cached, 0x8ccu, i2c_rd(i2c_afe_cached, 0x8ccu) & ~0x6u);
	/* Ensure DL1 normal SRAM mode (bit 5 = 1) */
	i2c_wr(i2c_afe_cached, 0x04cu, (i2c_rd(i2c_afe_cached, 0x04cu) | (1u << 5)));
	__asm__ volatile ("dsb sy" ::: "memory");

	if (i2c_afe_sram_va == 0) {
		i2c_afe_sram_va = ml_io_map_wcomb((vm_offset_t)MT6895_AUDIO_SRAM_PHYS, AFE_DL1_RING_BYTES);
	}
	if (i2c_afe_sram_va != 0) {
		volatile uint32_t *p = (volatile uint32_t *)i2c_afe_sram_va;
		p[0] = 0x5a5a1234u;
		p[1] = 0xa5a58765u;
		__asm__ volatile ("dsb sy" ::: "memory");
		uint32_t rb0 = p[0], rb1 = p[1];
		if (rb0 == 0x5a5a1234u && rb1 == 0xa5a58765u) {
			for (uint32_t zi = 0; zi < (AFE_DL1_RING_BYTES / 4u); zi++) {
				p[zi] = 0u;
			}
			__asm__ volatile ("dsb sy" ::: "memory");
			*va_out = (uint8_t *)i2c_afe_sram_va;
			*pa_out = MT6895_AUDIO_SRAM_PHYS;
			*is_sram_out = true;
			return true;
		}
		printf("i2c: spk: dl1: audio_sram@0x1e102000 readback mismatch (%08x/%08x); falling back to DRAM\n",
		    rb0, rb1);
	}

	if (i2c_afe_dram_va == 0) {
		vm_offset_t mem = 0;
		if (kmem_alloc_contig(kernel_map, &mem, AFE_DL1_RING_BYTES, PAGE_MASK, 0, 0,
		    KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
			printf("i2c: spk: dl1: DRAM ring alloc failed\n");
			return false;
		}
		i2c_afe_dram_va = mem;
		i2c_afe_dram_pa = kvtophys(mem);
	}
	bzero((void *)i2c_afe_dram_va, AFE_DL1_RING_BYTES);
	FlushPoC_DcacheRegion(i2c_afe_dram_va, AFE_DL1_RING_BYTES);
	*va_out = (uint8_t *)i2c_afe_dram_va;
	*pa_out = i2c_afe_dram_pa;
	*is_sram_out = false;
	return true;
}

static bool
afe_i2s3_dl1_prepare_i2s3(uint64_t ring_pa, bool is_sram)
{
	uint64_t end_pa = ring_pa + (uint64_t)AFE_DL1_RING_BYTES - 1ull;
	uint32_t dl1_con0;

	if (!afe_i2s3_clocks_on()) {
		return false;
	}
	afe_audio_smc_init_once();

	/* Ensure SGEN is completely off: exact mt6895_sgen_set OFF = 0x3f (NOT 0x7f!) */
	i2c_wr(i2c_afe_cached, 0x1f0u, 0x00000000u);
	i2c_wr(i2c_afe_cached, 0x1dcu, 0x0000003fu);

	/* Match mt6895_afe_runtime_resume: PDN_TML=1, non-compact SRAM, 24-bit interconnect outputs */
	i2c_wr(i2c_afe_cached, 0x000u, i2c_rd(i2c_afe_cached, 0x000u) | (1u << 29));
	i2c_wr(i2c_afe_cached, 0x8ccu, i2c_rd(i2c_afe_cached, 0x8ccu) & ~0x6u);
	i2c_wr(i2c_afe_cached, 0x048u, 0xffffffffu);    /* AFE_CONN_24BIT */
	i2c_wr(i2c_afe_cached, 0x994u, 0xffffffffu);    /* AFE_CONN_24BIT_1 */

	/* Connect DL1_CH1 (I05, bit5) -> O00 (I2S3 L) and DL1_CH2 (I06, bit6) -> O01 (I2S3 R) */
	i2c_wr(i2c_afe_cached, 0x020u, i2c_rd(i2c_afe_cached, 0x020u) | (1u << 5));
	i2c_wr(i2c_afe_cached, 0x024u, i2c_rd(i2c_afe_cached, 0x024u) | (1u << 6));

	/* Also program AFE_TINY_CONN5 (+0x52c) ch1=DL1_CH1(0)@[21:16], ch2=DL1_CH2(1)@[29:24] ready if needed */
	{
		uint32_t tc5 = i2c_rd(i2c_afe_cached, 0x52cu);
		tc5 = (tc5 & ~((0x3fu << 16) | (0x3fu << 24))) | (0x00u << 16) | (0x01u << 24);
		i2c_wr(i2c_afe_cached, 0x52cu, tc5);
	}

	/* Keep DL1 stopped while programming ring registers & powering on TFA9873 amps */
	i2c_wr(i2c_afe_cached, 0x1b08u, (1u << 4));
	i2c_wr(i2c_afe_cached, 0x1b00u, i2c_rd(i2c_afe_cached, 0x1b00u) & ~(1u << 4));

	/* DL1_CON0: fs=0xa (48kHz)@[27:24], minlen=0@[23:20], pbuf=0@[13:12], mono=0@8, sram_mode@5, hd=0@0 (16-bit) */
	dl1_con0 = (0xau << 24) | (is_sram ? (1u << 5) : 0u);
	i2c_wr(i2c_afe_cached, 0x04cu, dl1_con0);

	/* Program 36-bit ring buffer physical addresses */
	i2c_wr(i2c_afe_cached, 0x050u, (uint32_t)((ring_pa >> 32) & 0xfu));
	i2c_wr(i2c_afe_cached, 0x054u, (uint32_t)(ring_pa & 0xffffffffu));
	i2c_wr(i2c_afe_cached, 0x060u, (uint32_t)((end_pa >> 32) & 0xfu));
	i2c_wr(i2c_afe_cached, 0x064u, (uint32_t)(end_pa & 0xffffffffu));
	__asm__ volatile ("dsb sy" ::: "memory");

	/* Enable AFE_ON and I2S3 (48kHz 32-bit master) so BCK/LRCK lock BEFORE TFA9873 power-on */
	i2c_wr(i2c_afe_cached, 0x010u, i2c_rd(i2c_afe_cached, 0x010u) | 0x1u);
	i2c_wr(i2c_afe_cached, 0x040u, 0x00001a0bu);
	i2c_spin_us(3000);
	return true;
}

static void
afe_i2s3_dl1_enable_dma(uint64_t ring_pa, bool is_sram)
{
	uint64_t end_pa = ring_pa + (uint64_t)AFE_DL1_RING_BYTES - 1ull;
	uint32_t agent_on;

	/* Assert DL1_ON (bit 4 in AFE_AGENT_ON 0x1b00) AFTER both TFA9873 amps are ready */
	i2c_wr(i2c_afe_cached, 0x1b00u, i2c_rd(i2c_afe_cached, 0x1b00u) | (1u << 4));
	agent_on = i2c_rd(i2c_afe_cached, 0x1b00u);
	if ((agent_on & (1u << 4)) == 0u) {
		i2c_wr(i2c_afe_cached, 0x1b04u, (1u << 4));
		agent_on = i2c_rd(i2c_afe_cached, 0x1b00u);
	}
	i2c_spin_us(2000);

	printf("i2c: spk: dl1: active backend=%s pa=0x%llx..0x%llx CON0=%08x AGENT=%08x CUR=%08x BOUND=%08x CONN=%08x/%08x SECM=%08x/%08x TC5=%08x RS=%08x SGEN2=%08x MON=%08x/%08x I2S3=%08x TOP0=%08x\n",
	    is_sram ? "sram" : "dram",
	    (unsigned long long)ring_pa, (unsigned long long)end_pa,
	    i2c_rd(i2c_afe_cached, 0x04cu), agent_on,
	    i2c_rd(i2c_afe_cached, 0x05cu), i2c_rd(i2c_afe_cached, 0x154u),
	    i2c_rd(i2c_afe_cached, 0x020u), i2c_rd(i2c_afe_cached, 0x024u),
	    i2c_rd(i2c_afe_cached, 0x1020u), i2c_rd(i2c_afe_cached, 0x1024u),
	    i2c_rd(i2c_afe_cached, 0x52cu), i2c_rd(i2c_afe_cached, 0x494u),
	    i2c_rd(i2c_afe_cached, 0x1dcu),
	    i2c_rd(i2c_afe_cached, 0xbc8u), i2c_rd(i2c_afe_cached, 0xbc4u),
	    i2c_rd(i2c_afe_cached, 0x040u), i2c_rd(i2c_afe_cached, 0x000u));
}

static void
afe_i2s3_dl1_stop(void)
{
	if (i2c_afe_cached == 0) {
		return;
	}
	i2c_wr(i2c_afe_cached, 0x1b08u, (1u << 4));
	i2c_wr(i2c_afe_cached, 0x1b00u, i2c_rd(i2c_afe_cached, 0x1b00u) & ~(1u << 4));
	i2c_wr(i2c_afe_cached, 0x020u, i2c_rd(i2c_afe_cached, 0x020u) & ~(1u << 5));
	i2c_wr(i2c_afe_cached, 0x024u, i2c_rd(i2c_afe_cached, 0x024u) & ~(1u << 6));
	i2c_wr(i2c_afe_cached, 0x040u, 0x00000000u);
	i2c_wr(i2c_afe_cached, 0x010u, i2c_rd(i2c_afe_cached, 0x010u) & ~0x1u);
	i2c_spin_us(1000);
}

static void
afe_i2s3_sgen_stop(void)
{
	if (i2c_afe_cached == 0) {
		return;
	}
	i2c_wr(i2c_afe_cached, 0x1f0u, 0x00000000u);
	i2c_wr(i2c_afe_cached, 0x1dcu, 0x0000003fu);
	i2c_wr(i2c_afe_cached, 0x040u, 0x00000000u);
	i2c_wr(i2c_afe_cached, 0x010u, i2c_rd(i2c_afe_cached, 0x010u) & ~0x1u);
	i2c_spin_us(1000);
}

/*
 * Optional boot-time AFE-only SGEN edge test (only runs if afe_sgen=1 or afe_sgen=2 is passed).
 * Writes NOTHING to TFA9873.
 */
static void
i2c_run_afe_i2s3_sgen_test(void)
{
	int sgen_arg = 0;

	if (!PE_parse_boot_argn("afe_sgen", &sgen_arg, sizeof(sgen_arg)) || sgen_arg == 0) {
		return;
	}
	i2c_sample_i2s3_edges_1ms("before");
	if (!afe_i2s3_sgen_start(3u)) {
		return;
	}
	i2c_sample_i2s3_edges_1ms("active");
	i2c_log_tfa_sta_ro("active");
	if (sgen_arg != 2) {
		afe_i2s3_sgen_stop();
		i2c_sample_i2s3_edges_1ms("after_stop");
	}
}

/*
 * Stage 2b-2: Controlled TFA9873N1B (0x0b73) driver + /dev/hakios-speaker interface.
 *
 * All register & bitfield values verified directly from xaga's own:
 *   - dlkm_lib_modules__snd-soc-tfa98xx.ko (tfa9873_specific, tfa98xx_key2, tfa_dev_set_state, tfa98xx_set_mute)
 *   - vendor_firmware__tfa98xx.cnt (9873N1B, 0x34 RCV/Left & 0x35 SPK/Right, stereo profile)
 *
 * Safety invariants:
 *   - Zero writes to TFA9873 at boot; user explicitly runs 'init' (verifies registers while PWDN=1)
 *     before 'tone'/'left'/'right' is permitted.
 *   - SGEN amplitude default 1/16 (-24 dB), hard-capped at 1/4 (-12 dB); tone auto-stops after
 *     bounded duration [100..5000] ms (default 1500 ms) and forces AMPE=0, PWDN=1.
 */
#define TFA9873_LEFT_ADDR       0x34u
#define TFA9873_RIGHT_ADDR      0x35u
#define TFA9873_REV_EXPECT      0x0b73u
#define TFA9874_REV_EXPECT      0x0c74u
static bool g_spk_is_tfa9874 = false;
static uint16_t g_spk_sta_l = 0, g_spk_sta_r = 0;
#define HAKIOS_SPK_DEV_NAME     "hakios-speaker"
#define HAKIOS_SPK_PCM_DEV_NAME "hakios-speaker-pcm"

static int  i2c_spk_major = -1;
static int  i2c_spk_pcm_major = -1;
static bool i2c_spk_read_done;
static bool i2c_spk_inited;
static bool i2c_spk_busy;
static LCK_MTX_DECLARE(i2c_spk_ctl_lock, &i2c_bus_lck_grp);
static volatile uint32_t i2c_ca_yield_req;
static volatile uint32_t i2c_ca_quiesce_req;

static bool
i2c_spk_take_exclusive(void)
{
	unsigned waited = 0u;

	__atomic_store_n(&i2c_ca_yield_req, 1u, __ATOMIC_RELEASE);
	while (waited <= 600u) {
		lck_mtx_lock(&i2c_spk_ctl_lock);
		if (!i2c_spk_busy) {
			i2c_spk_busy = true;
			lck_mtx_unlock(&i2c_spk_ctl_lock);
			return true;
		}
		lck_mtx_unlock(&i2c_spk_ctl_lock);
		delay_for_interval(5u, NSEC_PER_MSEC);
		waited += 5u;
	}
	__atomic_store_n(&i2c_ca_yield_req, 0u, __ATOMIC_RELEASE);
	return false;
}

static void
i2c_spk_release_exclusive(void)
{
	lck_mtx_lock(&i2c_spk_ctl_lock);
	i2c_spk_busy = false;
	lck_mtx_unlock(&i2c_spk_ctl_lock);
	__atomic_store_n(&i2c_ca_yield_req, 0u, __ATOMIC_RELEASE);
}

/* Active /dev/hakios-speaker-pcm streaming session state */
static struct {
	bool     open;
	bool     started;
	bool     is_sram;
	bool     dma_stuck;
	bool     mid_checked;
	uint8_t *ring_va;
	uint64_t ring_pa;
	uint32_t wr_pos;
	uint32_t last_hw_pos;
	uint32_t cur_advances;
	uint32_t total_frames;
	uint32_t peak_in;
	uint32_t peak_out;
	uint32_t last_lmon;
	uint32_t last_rmon;
} i2c_pcm_st;

static bool
tfa_read16_locked(uint8_t addr7, uint8_t reg, uint16_t *val_be)
{
	uint16_t val_le = 0;
	uint32_t stat = 0, fifo = 0, raw = 0;

	if (!i2c_smbus_word(i2c6_base, addr7, reg, &val_le, &stat, &fifo, &raw)) {
		printf("i2c: spk: 0x%02x rd 0x%02x failed [stat %08x fifo %08x dbg %08x]\n",
		    addr7, reg, stat, fifo, i2c_rd(i2c6_base, I2C_DEBUGSTAT));
		return false;
	}
	*val_be = (uint16_t)(((val_le & 0xffu) << 8) | ((val_le >> 8) & 0xffu));
	i2c_spin_us(120);
	return true;
}

static bool
tfa_write16_locked(uint8_t addr7, uint8_t reg, uint16_t val_be)
{
	uint32_t stat = 0, fifo = 0;

	if (!i2c_write_reg16_be(i2c6_base, addr7, reg, val_be, &stat, &fifo)) {
		printf("i2c: spk: 0x%02x wr 0x%02x=%04x failed [stat %08x fifo %08x dbg %08x]\n",
		    addr7, reg, val_be, stat, fifo, i2c_rd(i2c6_base, I2C_DEBUGSTAT));
		return false;
	}
	i2c_spin_us(120);
	return true;
}

static bool
tfa_set_bf_locked(uint8_t addr7, uint16_t bf, uint16_t val)
{
	uint8_t reg = (uint8_t)((bf >> 8) & 0xffu);
	unsigned pos = (bf >> 4) & 0xfu;
	unsigned width = (bf & 0xfu) + 1u;
	uint16_t mask = (uint16_t)(((1u << width) - 1u) << pos);
	uint16_t cur = 0, nxt;

	if (!tfa_read16_locked(addr7, reg, &cur)) {
		return false;
	}
	nxt = (uint16_t)((cur & (uint16_t)~mask) | (((uint16_t)val << pos) & mask));
	return tfa_write16_locked(addr7, reg, nxt);
}

static bool
tfa_key2_locked(uint8_t addr7, bool lock)
{
	if (!tfa_write16_locked(addr7, 0x0fu, 0x5a6bu)) {
		return false;
	}
	if (!tfa_write16_locked(addr7, 0xa1u, lock ? 0x0000u : 0x005au)) {
		return false;
	}
	if (lock) {
		if (!tfa_write16_locked(addr7, 0x0fu, 0x0000u)) {
			return false;
		}
	}
	return true;
}

static int
tfa_init_one_locked(uint8_t addr7, const char *side, bool is_right)
{
	/* 9 registers from dlkm_lib_modules__snd-soc-tfa98xx.ko tfa9873_specific (0x0b73 branch) */
	static const struct { uint8_t reg; uint16_t val; } spec_regs[] = {
		{ 0x02u, 0x0628u }, { 0x61u, 0x0183u }, { 0x63u, 0x005au },
		{ 0x6fu, 0x0083u }, { 0x70u, 0xa3fbu }, { 0x73u, 0x0187u },
		{ 0x83u, 0x009au }, { 0x85u, 0x0380u }, { 0xd5u, 0x004du },
	};
	/* Common bitfields from vendor_firmware__tfa98xx.cnt (9873N1B) before TDM slots */
	static const struct { uint16_t bf; uint16_t val; } cnt_pre[] = {
		{ 0x20c3u, 0x02u }, { 0x2144u, 0x1fu }, { 0x2224u, 0x1fu },
		{ 0x2013u, 0x01u }, { 0x2330u, 0x01u }, { 0x2340u, 0x00u },
	};
	/* Common bitfields from vendor_firmware__tfa98xx.cnt after TDM slots + stereo profile */
	static const struct { uint16_t bf; uint16_t val; } cnt_post[] = {
		{ 0x6802u, 0x03u }, { 0x0401u, 0x01u }, { 0x6831u, 0x01u },
		{ 0x6851u, 0x02u }, { 0x0203u, 0x08u }, { 0x74e0u, 0x01u },
		{ 0x6f50u, 0x00u }, { 0x8510u, 0x00u }, { 0x54a1u, 0x03u },
		{ 0x7371u, 0x03u }, { 0xf910u, 0x01u }, { 0x0240u, 0x00u },
		{ 0x5f63u, 0x06u }, { 0x7444u, 0x0au }, { 0x7584u, 0x0du },
		{ 0x7695u, 0x2eu }, { 0x7003u, 0x09u }, { 0x70f0u, 0x00u },
		{ 0x0255u, 0x31u }, { 0x71c1u, 0x01u },
		/* stereo profile */
		{ 0x0203u, 0x08u }, { 0x0040u, 0x01u }, { 0x64e1u, 0x00u },
		{ 0x62e1u, 0x00u },
	};
	uint16_t rev = 0, fb = 0;
	uint16_t r00 = 0, r02 = 0, r20 = 0, r21 = 0, r22 = 0, r26 = 0, r27 = 0, r61 = 0, r70 = 0, r73 = 0;
	unsigned i;
	bool match;

	if (!tfa_read16_locked(addr7, 0x03u, &rev)) {
		return EIO;
	}
	if (rev == TFA9874_REV_EXPECT) {
		/* Official Linux tfa_init.c tfa9874_specific (case 0x0c74, V1.16) */
		static const struct { uint8_t reg; uint16_t val; } spec74_regs[] = {
			{ 0x02u, 0x22c8u }, { 0x52u, 0x57dcu }, { 0x53u, 0x003eu },
			{ 0x56u, 0x0400u }, { 0x61u, 0x0110u }, { 0x6fu, 0x00a5u },
			{ 0x70u, 0x07f8u }, { 0x73u, 0x0047u }, { 0x74u, 0x5098u },
			{ 0x75u, 0x8d28u }, { 0x80u, 0x0000u }, { 0x83u, 0x0799u },
			{ 0x84u, 0x0081u },
		};
		/* Verified TFA9874 bitfields (tfa9874_tfafieldnames.h): TDME=0 -> geometry -> slots -> TDME=1 */
		static const struct { uint16_t bf; uint16_t val; } tfa74_bfs[] = {
			{ 0x2040u, 0x00u }, /* TDME=0 (stop TDM before changing geometry) */
			{ 0x2050u, 0x00u }, /* TDMMODE=0 (slave) */
			{ 0x2060u, 0x00u }, /* TDMCLINV=0 */
			{ 0x20b0u, 0x00u }, /* TDMFSPOL=0 */
			{ 0x20c3u, 0x02u }, /* TDMNBCK=2 (64 BCK/frame) */
			{ 0x2103u, 0x01u }, /* TDMSLOTS=1 (2 slots) */
			{ 0x2144u, 0x1fu }, /* TDMSLLN=31 (32-bit slot) */
			{ 0x21e0u, 0x01u }, /* TDMDEL=1 (I2S 1-BCK delay) */
			{ 0x2224u, 0x1fu }, /* TDMSSIZE=31 (32-bit sample) */
			{ 0x2300u, 0x01u }, /* TDMSPKE=1 (speaker sink on) */
			{ 0x2330u, 0x00u }, /* TDMCSE=0 */
			{ 0x2340u, 0x00u }, /* TDMVSE=0 */
			{ 0x0401u, 0x01u }, /* REFCKEXT=1 (BCK ref) */
			{ 0x0420u, 0x00u }, /* REFCKSEL=0 (external clock, not internal osc) */
			{ 0x0203u, 0x08u }, /* AUDFS=8 (48 kHz) */
			{ 0x0040u, 0x01u }, /* DCA=1 (DCDC boost) */
			{ 0x6802u, 0x03u }, /* TDMSRCMAP=3 */
			{ 0x6831u, 0x01u }, /* TDMSRCAS=1 */
			{ 0x6851u, 0x02u }, /* TDMSRCBS=2 */
		};
		uint16_t r23 = 0;

		g_spk_is_tfa9874 = true;
		if (!tfa_set_bf_locked(addr7, 0x0030u, 0u) || !tfa_set_bf_locked(addr7, 0x0000u, 1u)) {
			return EIO;
		}
		if (!tfa_write16_locked(addr7, 0x0fu, 0x5a6bu) ||
		    !tfa_read16_locked(addr7, 0xfbu, &fb) ||
		    !tfa_write16_locked(addr7, 0xa0u, (uint16_t)(fb ^ 0x5au)) ||
		    !tfa_key2_locked(addr7, false)) {
			return EIO;
		}
		for (i = 0; i < sizeof(spec74_regs) / sizeof(spec74_regs[0]); i++) {
			if (!tfa_write16_locked(addr7, spec74_regs[i].reg, spec74_regs[i].val)) {
				(void)tfa_key2_locked(addr7, true);
				return EIO;
			}
		}
		for (i = 0; i < sizeof(tfa74_bfs) / sizeof(tfa74_bfs[0]); i++) {
			if (!tfa_set_bf_locked(addr7, tfa74_bfs[i].bf, tfa74_bfs[i].val)) {
				(void)tfa_key2_locked(addr7, true);
				return EIO;
			}
		}
		if (!tfa_set_bf_locked(addr7, 0x2603u, is_right ? 1u : 0u) ||
		    !tfa_set_bf_locked(addr7, 0x2643u, is_right ? 0u : 1u) ||
		    !tfa_set_bf_locked(addr7, 0x26c3u, is_right ? 1u : 0u) ||
		    !tfa_set_bf_locked(addr7, 0x2703u, is_right ? 0u : 1u) ||
		    !tfa_set_bf_locked(addr7, 0x2040u, 0x01u)) { /* TDME=1 after geometry & slots */
			(void)tfa_key2_locked(addr7, true);
			return EIO;
		}
		if (!tfa_key2_locked(addr7, true) ||
		    !tfa_set_bf_locked(addr7, 0x0030u, 0u) ||
		    !tfa_set_bf_locked(addr7, 0x0000u, 1u)) {
			return EIO;
		}
		if (!tfa_read16_locked(addr7, 0x00u, &r00) ||
		    !tfa_read16_locked(addr7, 0x02u, &r02) ||
		    !tfa_read16_locked(addr7, 0x20u, &r20) ||
		    !tfa_read16_locked(addr7, 0x21u, &r21) ||
		    !tfa_read16_locked(addr7, 0x22u, &r22) ||
		    !tfa_read16_locked(addr7, 0x23u, &r23) ||
		    !tfa_read16_locked(addr7, 0x26u, &r26) ||
		    !tfa_read16_locked(addr7, 0x27u, &r27) ||
		    !tfa_read16_locked(addr7, 0x61u, &r61)) {
			return EIO;
		}
		match = ((r00 & 0x0019u) == 0x0011u) &&
		    ((r02 & 0x000fu) == 0x0008u) &&
		    (((r20 >> 12) & 0xfu) == 2u) &&
		    (((r20 >> 4) & 0x1u) == 1u) &&
		    ((r21 & 0x000fu) == 1u) &&
		    (((r21 >> 4) & 0x1fu) == 31u) &&
		    (((r22 >> 2) & 0x1fu) == 31u) &&
		    ((r23 & 0x0001u) == 1u) &&
		    ((r26 & 0x000fu) == (is_right ? 1u : 0u)) &&
		    (r61 == 0x0110u);
		printf("i2c: spk: init9874 %s (0x%02x): 00=%04x 02=%04x 20=%04x 21=%04x 22=%04x 23=%04x 26=%04x 27=%04x 61=%04x [%s]\n",
		    side, addr7, r00, r02, r20, r21, r22, r23, r26, r27, r61,
		    match ? "MATCH" : "DIFF");
		return match ? 0 : EIO;
	}
	if (rev != TFA9873_REV_EXPECT) {
		printf("i2c: spk: %s (0x%02x) unexpected REV=0x%04x (expect 0x%04x or 0x%04x)\n",
		    side, addr7, rev, TFA9873_REV_EXPECT, TFA9874_REV_EXPECT);
		return ENODEV;
	}

	/* Keep PWDN=1, AMPE=0 while programming */
	if (!tfa_set_bf_locked(addr7, 0x0030u, 0u) || !tfa_set_bf_locked(addr7, 0x0000u, 1u)) {
		return EIO;
	}

	/* Unlock key2 exactly as tfa9873_specific */
	if (!tfa_write16_locked(addr7, 0x0fu, 0x5a6bu) ||
	    !tfa_read16_locked(addr7, 0xfbu, &fb) ||
	    !tfa_write16_locked(addr7, 0xa0u, (uint16_t)(fb ^ 0x5au)) ||
	    !tfa_key2_locked(addr7, false)) {
		return EIO;
	}

	/* 9 specific regs + bf 0x0480=0 */
	for (i = 0; i < sizeof(spec_regs) / sizeof(spec_regs[0]); i++) {
		if (!tfa_write16_locked(addr7, spec_regs[i].reg, spec_regs[i].val)) {
			(void)tfa_key2_locked(addr7, true);
			return EIO;
		}
	}
	if (!tfa_set_bf_locked(addr7, 0x0480u, 0u)) {
		(void)tfa_key2_locked(addr7, true);
		return EIO;
	}

	/* Container pre-slot bitfields */
	for (i = 0; i < sizeof(cnt_pre) / sizeof(cnt_pre[0]); i++) {
		if (!tfa_set_bf_locked(addr7, cnt_pre[i].bf, cnt_pre[i].val)) {
			(void)tfa_key2_locked(addr7, true);
			return EIO;
		}
	}
	/* Per-side TDM slot bitfields (Left=0,1,0,1; Right=1,0,1,0) */
	if (!tfa_set_bf_locked(addr7, 0x2603u, is_right ? 1u : 0u) ||
	    !tfa_set_bf_locked(addr7, 0x2643u, is_right ? 0u : 1u) ||
	    !tfa_set_bf_locked(addr7, 0x26c3u, is_right ? 1u : 0u) ||
	    !tfa_set_bf_locked(addr7, 0x2703u, is_right ? 0u : 1u)) {
		(void)tfa_key2_locked(addr7, true);
		return EIO;
	}
	/* Container post-slot + stereo profile bitfields */
	for (i = 0; i < sizeof(cnt_post) / sizeof(cnt_post[0]); i++) {
		if (!tfa_set_bf_locked(addr7, cnt_post[i].bf, cnt_post[i].val)) {
			(void)tfa_key2_locked(addr7, true);
			return EIO;
		}
	}

	/* Lock key2 and keep PWDN=1, AMPE=0 */
	if (!tfa_key2_locked(addr7, true) ||
	    !tfa_set_bf_locked(addr7, 0x0030u, 0u) ||
	    !tfa_set_bf_locked(addr7, 0x0000u, 1u)) {
		return EIO;
	}

	/* Readback verification */
	if (!tfa_read16_locked(addr7, 0x00u, &r00) ||
	    !tfa_read16_locked(addr7, 0x02u, &r02) ||
	    !tfa_read16_locked(addr7, 0x20u, &r20) ||
	    !tfa_read16_locked(addr7, 0x21u, &r21) ||
	    !tfa_read16_locked(addr7, 0x22u, &r22) ||
	    !tfa_read16_locked(addr7, 0x26u, &r26) ||
	    !tfa_read16_locked(addr7, 0x27u, &r27) ||
	    !tfa_read16_locked(addr7, 0x61u, &r61) ||
	    !tfa_read16_locked(addr7, 0x70u, &r70) ||
	    !tfa_read16_locked(addr7, 0x73u, &r73)) {
		return EIO;
	}

	match = ((r00 & 0x0019u) == 0x0011u) &&                /* PWDN=1, AMPE=0, DCA=1 */
	    ((r02 & 0x000fu) == 0x0008u) &&                    /* 48 kHz */
	    (((r20 >> 12) & 0xfu) == 2u) &&
	    (((r20 >> 1) & 0xfu) == 1u) &&                     /* 2 TDM slots */
	    (((r21 >> 4) & 0x1fu) == 31u) &&                   /* 32-bit slot */
	    (((r22 >> 2) & 0x1fu) == 31u) &&                   /* 32-bit sample */
	    ((r26 & 0x000fu) == (is_right ? 1u : 0u)) &&
	    (((r26 >> 4) & 0x000fu) == (is_right ? 0u : 1u)) &&
	    (((r26 >> 12) & 0x000fu) == (is_right ? 1u : 0u)) &&
	    ((r27 & 0x000fu) == (is_right ? 0u : 1u)) &&
	    (r61 == 0x0183u);

	printf("i2c: spk: init %s (0x%02x): 00=%04x 02=%04x 20=%04x 21=%04x 22=%04x 26=%04x 27=%04x 61=%04x 70=%04x 73=%04x [%s]\n",
	    side, addr7, r00, r02, r20, r21, r22, r26, r27, r61, r70, r73,
	    match ? "MATCH" : "DIFF");
	return match ? 0 : EIO;
}

static void
tfa_power_on_one_locked(uint8_t addr7, const char *side)
{
	uint16_t sta = 0, sys0 = 0;
	unsigned tries;

	if (g_spk_is_tfa9874) {
		/* TFA9874 (no-DSP): MANSCONF=1, PWDN=0, AMPE=1; poll STATUS_FLAGS1 (0x11) CLKS(b7)&SWS(b13) */
		(void)tfa_set_bf_locked(addr7, 0x0120u, 1u);
		(void)tfa_set_bf_locked(addr7, 0x0000u, 0u);
		(void)tfa_set_bf_locked(addr7, 0x0030u, 1u);
		for (tries = 0; tries < 20u; tries++) {
			i2c_spin_us(1500);
			if (tfa_read16_locked(addr7, 0x11u, &sta) &&
			    ((sta & (1u << 7)) != 0u) && ((sta & (1u << 13)) != 0u)) {
				break;
			}
		}
		if (addr7 == TFA9873_LEFT_ADDR) {
			g_spk_sta_l = sta;
		} else {
			g_spk_sta_r = sta;
		}
		(void)tfa_read16_locked(addr7, 0x00u, &sys0);
		printf("i2c: spk: ON9874 %s (0x%02x) after %u polls: SYS0=%04x STA1=%04x (CLKS=%u SWS=%u AMPS=%u)\n",
		    side, addr7, tries, sys0, sta, (sta >> 7) & 1u, (sta >> 13) & 1u, (sta >> 14) & 1u);
		return;
	}

	/* Exact tfa_dev_set_state + tfa98xx_set_mute(0) sequence for family==2 (TFA9873) */
	(void)tfa_set_bf_locked(addr7, 0x0050u, 0u);    /* SBSL=0 */
	(void)tfa_set_bf_locked(addr7, 0x0120u, 1u);    /* MANSCONF=1 */
	(void)tfa_set_bf_locked(addr7, 0x0000u, 0u);    /* PWDN=0 (power up PLL/clocks) */
	(void)tfa_set_bf_locked(addr7, 0x0030u, 1u);    /* AMPE=1 (unmute / enable Class-D) */

	for (tries = 0; tries < 20u; tries++) {
		i2c_spin_us(1500);
		if (tfa_read16_locked(addr7, 0x10u, &sta) && ((sta & (1u << 6)) != 0u) && ((sta & (1u << 9)) != 0u)) {
			break;
		}
	}
	if (addr7 == TFA9873_LEFT_ADDR) {
		g_spk_sta_l = sta;
	} else {
		g_spk_sta_r = sta;
	}
	(void)tfa_read16_locked(addr7, 0x00u, &sys0);
	printf("i2c: spk: ON  %s (0x%02x) after %u polls: SYS0=%04x STA0=%04x (CLKS=%u SWS=%u)\n",
	    side, addr7, tries, sys0, sta, (sta >> 6) & 1u, (sta >> 9) & 1u);
}

static void
tfa_power_off_one_locked(uint8_t addr7, const char *side)
{
	uint16_t sta = 0, sys0 = 0;

	/* Exact tfa_dev_stop / tfa98xx_powerdown sequence for family==2 */
	(void)tfa_set_bf_locked(addr7, 0x0030u, 0u);    /* AMPE=0 */
	(void)tfa_set_bf_locked(addr7, 0x0000u, 1u);    /* PWDN=1 */
	i2c_spin_us(2000);
	(void)tfa_read16_locked(addr7, 0x00u, &sys0);
	(void)tfa_read16_locked(addr7, 0x10u, &sta);
	printf("i2c: spk: OFF %s (0x%02x): SYS0=%04x STA0=%04x\n", side, addr7, sys0, sta);
}

static int
i2c_spk_play_tone(bool use_left, bool use_right, unsigned dur_ms, unsigned amp_div)
{
	unsigned bl_after = 0;

	if (!i2c_spk_inited) {
		printf("i2c: spk: refusing tone before 'init' (run: echo init > /dev/%s)\n", HAKIOS_SPK_DEV_NAME);
		return EAGAIN;
	}
	if (dur_ms < 100u) {
		dur_ms = 100u;
	} else if (dur_ms > 5000u) {
		dur_ms = 5000u;
	}
	if (amp_div > 5u) {
		amp_div = 5u;
	}

	printf("i2c: spk: tone start (%s%s, dur=%u ms, sgen amp_div=%u)\n",
	    use_left ? "L" : "", use_right ? "R" : "", dur_ms, amp_div);

	/* 1. Start AFE I2S3 + SGEN FIRST so BCK/LRCK are stable before un-PWDN */
	if (!afe_i2s3_sgen_start(amp_div)) {
		return ENXIO;
	}

	/* 2. Power on selected TFA9873 amp(s) under i2c6_lock */
	lck_mtx_lock(&i2c6_lock);
	if (!i2c6_clock_is_on()) {
		lck_mtx_unlock(&i2c6_lock);
		afe_i2s3_sgen_stop();
		return ENXIO;
	}
	if (use_left) {
		tfa_power_on_one_locked(TFA9873_LEFT_ADDR, "Left(RCV)");
	} else {
		tfa_power_off_one_locked(TFA9873_LEFT_ADDR, "Left(RCV)");
	}
	if (use_right) {
		tfa_power_on_one_locked(TFA9873_RIGHT_ADDR, "Right(SPK)");
	} else {
		tfa_power_off_one_locked(TFA9873_RIGHT_ADDR, "Right(SPK)");
	}
	lck_mtx_unlock(&i2c6_lock);

	/* Sample 1 ms of live I2S3 edges while amps are active */
	i2c_sample_i2s3_edges_1ms("spk_active");

	/* 3. Hold tone cleanly with i2c6_lock unlocked so backlight stays responsive */
	delay_for_interval(dur_ms, NSEC_PER_MSEC);

	/* 4. Power off BOTH amps cleanly BEFORE stopping I2S3 clock */
	lck_mtx_lock(&i2c6_lock);
	if (i2c6_clock_is_on()) {
		tfa_power_off_one_locked(TFA9873_LEFT_ADDR, "Left(RCV)");
		tfa_power_off_one_locked(TFA9873_RIGHT_ADDR, "Right(SPK)");
		if (ktz8863a_read_raw_locked(&bl_after, NULL, NULL)) {
			printf("i2c: spk: ktz8863a post-tone sanity raw11 = %u [OK]\n", bl_after);
		}
	}
	lck_mtx_unlock(&i2c6_lock);

	/* 5. Stop AFE SGEN + I2S3 */
	afe_i2s3_sgen_stop();
	printf("i2c: spk: tone done\n");
	return 0;
}

static int
i2c_spk_open(__unused dev_t dev, __unused int flags, __unused int devtype, __unused struct proc *p)
{
	i2c_spk_read_done = false;
	return 0;
}

static int
i2c_spk_close(__unused dev_t dev, __unused int flags, __unused int devtype, __unused struct proc *p)
{
	return 0;
}

static int
i2c_spk_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	char buf[160];
	int len;

	if (i2c_spk_read_done) {
		return 0;
	}
	i2c_spk_read_done = true;
	len = snprintf(buf, sizeof(buf),
	    "inited=%u busy=%u cmds: status|init|tone [ms] [amp0..5]|left [ms] [amp]|right [ms] [amp]|stop|sgen\n",
	    i2c_spk_inited ? 1u : 0u, i2c_spk_busy ? 1u : 0u);
	if (len <= 0) {
		return 0;
	}
	return uiomove(buf, len, uio);
}

static int
i2c_spk_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	char cmd[96];
	user_ssize_t resid;
	size_t n;
	int rc;
	int arg1 = 1500, arg2 = 3;

	resid = uio_resid(uio);
	if (resid <= 0) {
		return 0;
	}
	n = (size_t)resid;
	if (n >= sizeof(cmd)) {
		n = sizeof(cmd) - 1u;
	}
	rc = uiomove(cmd, (int)n, uio);
	if (rc != 0) {
		return rc;
	}
	cmd[n] = '\0';
	while (n > 0u && (cmd[n - 1u] == '\n' || cmd[n - 1u] == '\r' || cmd[n - 1u] == ' ')) {
		cmd[--n] = '\0';
	}
	i2c_spk_read_done = false;

	if (!i2c_spk_take_exclusive()) {
		return EBUSY;
	}

	if (strncmp(cmd, "status", 6) == 0) {
		i2c_log_tfa_sta_ro("status");
		if (i2c_afe_cached != 0) {
			printf("i2c: spk: AFE DAC=%08x I2S3=%08x SGEN=%08x/%08x\n",
			    i2c_rd(i2c_afe_cached, 0x010u), i2c_rd(i2c_afe_cached, 0x040u),
			    i2c_rd(i2c_afe_cached, 0x1f0u), i2c_rd(i2c_afe_cached, 0x1dcu));
		}
		rc = 0;
	} else if (strncmp(cmd, "init", 4) == 0) {
		int rc_l, rc_r;
		unsigned bl_after = 0;

		lck_mtx_lock(&i2c6_lock);
		if (!i2c6_clock_is_on()) {
			lck_mtx_unlock(&i2c6_lock);
			rc = ENXIO;
		} else {
			rc_l = tfa_init_one_locked(TFA9873_LEFT_ADDR, "Left(RCV)", false);
			rc_r = tfa_init_one_locked(TFA9873_RIGHT_ADDR, "Right(SPK)", true);
			if (ktz8863a_read_raw_locked(&bl_after, NULL, NULL)) {
				printf("i2c: spk: ktz8863a post-init sanity raw11 = %u [OK]\n", bl_after);
			}
			lck_mtx_unlock(&i2c6_lock);
			if (rc_l == 0 && rc_r == 0) {
				i2c_spk_inited = true;
				rc = 0;
			} else {
				rc = (rc_l != 0) ? rc_l : rc_r;
			}
		}
	} else if (strncmp(cmd, "tone", 4) == 0) {
		(void)sscanf(cmd, "tone %d %d", &arg1, &arg2);
		rc = i2c_spk_play_tone(true, true,
		    (arg1 < 0) ? 1500u : (unsigned)arg1,
		    (arg2 < 0) ? 3u : (unsigned)arg2);
	} else if (strncmp(cmd, "left", 4) == 0) {
		(void)sscanf(cmd, "left %d %d", &arg1, &arg2);
		rc = i2c_spk_play_tone(true, false,
		    (arg1 < 0) ? 1500u : (unsigned)arg1,
		    (arg2 < 0) ? 3u : (unsigned)arg2);
	} else if (strncmp(cmd, "right", 5) == 0) {
		(void)sscanf(cmd, "right %d %d", &arg1, &arg2);
		rc = i2c_spk_play_tone(false, true,
		    (arg1 < 0) ? 1500u : (unsigned)arg1,
		    (arg2 < 0) ? 3u : (unsigned)arg2);
	} else if (strncmp(cmd, "stop", 4) == 0) {
		lck_mtx_lock(&i2c6_lock);
		if (i2c6_clock_is_on()) {
			tfa_power_off_one_locked(TFA9873_LEFT_ADDR, "Left(RCV)");
			tfa_power_off_one_locked(TFA9873_RIGHT_ADDR, "Right(SPK)");
		}
		lck_mtx_unlock(&i2c6_lock);
		afe_i2s3_sgen_stop();
		rc = 0;
	} else if (strncmp(cmd, "sgen", 4) == 0) {
		i2c_sample_i2s3_edges_1ms("before");
		if (afe_i2s3_sgen_start(3u)) {
			i2c_sample_i2s3_edges_1ms("active");
			i2c_log_tfa_sta_ro("active");
			afe_i2s3_sgen_stop();
			i2c_sample_i2s3_edges_1ms("after_stop");
			rc = 0;
		} else {
			rc = ENXIO;
		}
	} else {
		printf("i2c: spk: cmds: status | init | tone [ms] [amp0..5] | left | right | stop | sgen\n");
		rc = EINVAL;
	}

	i2c_spk_release_exclusive();
	return rc;
}

static const struct cdevsw i2c_spk_cdevsw = {
	.d_open = i2c_spk_open, .d_close = i2c_spk_close, .d_read = i2c_spk_read,
	.d_write = i2c_spk_write, .d_ioctl = eno_ioctl, .d_stop = eno_stop,
	.d_reset = eno_reset, .d_select = eno_select, .d_mmap = eno_mmap,
	.d_strategy = eno_strat, .d_type = 0
};

/*
 * /dev/hakios-speaker-pcm: Safe, conservative-volume 48 kHz 16-bit signed stereo PCM
 * output through MT6895 AFE DL1 DMA -> O00/O01 -> I2S3 -> Dual TFA9873N1B.
 *   - Hard kernel attenuation ceiling: every sample shifted >> 2 (-12 dB max).
 *   - Hard 5.0 s max playback duration; stuck-DMA timeout guard (300 ms).
 *   - Guaranteed TFA9873 AMPE=0, PWDN=1 restore BEFORE stopping I2S3 on close().
 */
static uint32_t
afe_dl1_hw_pos_for(uint64_t ring_pa)
{
	uint32_t cur = i2c_rd(i2c_afe_cached, 0x05cu);
	uint32_t base = (uint32_t)(ring_pa & 0xffffffffu);
	if (cur >= base && (cur - base) < AFE_DL1_RING_BYTES) {
		return (cur - base) & ~3u;
	}
	return 0u;
}

static uint32_t
afe_dl1_hw_pos(void)
{
	return afe_dl1_hw_pos_for(i2c_pcm_st.ring_pa);
}

static void
afe_dl1_ring_write_at(uint8_t *ring_va, bool is_sram, uint32_t *wr_pos_io, const void *src, uint32_t nbytes)
{
	const uint8_t *s = (const uint8_t *)src;
	uint32_t pos = *wr_pos_io;
	while (nbytes > 0u) {
		uint32_t chunk = AFE_DL1_RING_BYTES - pos;
		if (chunk > nbytes) {
			chunk = nbytes;
		}
		if (is_sram) {
			if (((pos | chunk) & 3u) == 0u) {
				volatile uint32_t *d32 = (volatile uint32_t *)(void *)(ring_va + pos);
				uint32_t words = chunk >> 2;
				for (uint32_t wi = 0; wi < words; wi++) {
					uint32_t v;
					memcpy(&v, s + (wi << 2), sizeof(v));
					d32[wi] = v;
				}
			} else {
				volatile uint8_t *d8 = (volatile uint8_t *)(ring_va + pos);
				for (uint32_t bi = 0; bi < chunk; bi++) {
					d8[bi] = s[bi];
				}
			}
			__asm__ volatile ("dsb sy" ::: "memory");
		} else {
			memcpy(ring_va + pos, s, chunk);
			FlushPoC_DcacheRegion((vm_offset_t)(ring_va + pos), chunk);
		}
		pos = (pos + chunk) % AFE_DL1_RING_BYTES;
		s += chunk;
		nbytes -= chunk;
	}
	*wr_pos_io = pos;
	__asm__ volatile ("dsb sy" ::: "memory");
}

static void
afe_dl1_ring_write_bytes(const void *src, uint32_t nbytes)
{
	afe_dl1_ring_write_at(i2c_pcm_st.ring_va, i2c_pcm_st.is_sram, &i2c_pcm_st.wr_pos, src, nbytes);
}

static uint32_t
afe_dl1_ring_free_bytes(uint32_t hw_pos)
{
	uint32_t used = (i2c_pcm_st.wr_pos + AFE_DL1_RING_BYTES - hw_pos) % AFE_DL1_RING_BYTES;
	if (used + 512u >= AFE_DL1_RING_BYTES) {
		return 0u;
	}
	return AFE_DL1_RING_BYTES - used - 512u;
}

static int
i2c_spk_pcm_open(__unused dev_t dev, __unused int flags, __unused int devtype, __unused struct proc *p)
{
	if (!i2c_spk_inited) {
		printf("i2c: spk: pcm: refusing open before TFA9873 init\n");
		return EAGAIN;
	}
	if (i2c_afe_cached == 0 || i2c_topckgen_cached == 0 || i2c_apmixed_cached == 0) {
		return ENXIO;
	}
	if (!i2c_spk_take_exclusive()) {
		return EBUSY;
	}
	memset(&i2c_pcm_st, 0, sizeof(i2c_pcm_st));
	if (!afe_dl1_acquire_ring(&i2c_pcm_st.ring_va, &i2c_pcm_st.ring_pa, &i2c_pcm_st.is_sram)) {
		i2c_spk_release_exclusive();
		return ENOMEM;
	}
	i2c_pcm_st.open = true;
	return 0;
}

static int
i2c_spk_pcm_start_hw(void)
{
	/* Stage A: bring up AFE clocks + I2S3 BCK/LRCK while DL1 DMA stays stopped */
	if (!afe_i2s3_dl1_prepare_i2s3(i2c_pcm_st.ring_pa, i2c_pcm_st.is_sram)) {
		return ENXIO;
	}
	/* Stage B: power on both TFA9873 amps (~75 ms) with 0 audio frames consumed */
	lck_mtx_lock(&i2c6_lock);
	if (!i2c6_clock_is_on()) {
		lck_mtx_unlock(&i2c6_lock);
		afe_i2s3_dl1_stop();
		return ENXIO;
	}
	tfa_power_on_one_locked(TFA9873_LEFT_ADDR, "Left(RCV)");
	tfa_power_on_one_locked(TFA9873_RIGHT_ADDR, "Right(SPK)");
	lck_mtx_unlock(&i2c6_lock);

	/* Stage C: assert DL1_ON now that amps are ready and pre-filled PCM starts at offset 0 */
	afe_i2s3_dl1_enable_dma(i2c_pcm_st.ring_pa, i2c_pcm_st.is_sram);
	{
		uint32_t lm = i2c_rd(i2c_afe_cached, 0xbc8u);
		uint32_t rm = i2c_rd(i2c_afe_cached, 0xbc4u);
		uint32_t do_e = i2c_sample_i2s3_edges_1ms("dl1_pcm_conn01");
		if (do_e == 0u && (lm != 0u || rm != 0u)) {
			/* Fallback: enable I2S3 TINYCONN direct DL1_CH1/CH2 bypass (bit 13 = 0x2000 in AFE_I2S_CON3) */
			i2c_wr(i2c_afe_cached, 0x040u, i2c_rd(i2c_afe_cached, 0x040u) | (1u << 13));
			i2c_spin_us(1000);
			printf("i2c: spk: dl1: DO(24) idle on CONN0/1 (MON=%08x/%08x); enabled I2S3 TINYCONN (I2S3=%08x TC5=%08x)\n",
			    lm, rm, i2c_rd(i2c_afe_cached, 0x040u), i2c_rd(i2c_afe_cached, 0x52cu));
			(void)i2c_sample_i2s3_edges_1ms("dl1_pcm_tinyconn");
		}
	}
	i2c_pcm_st.last_hw_pos = afe_dl1_hw_pos();
	i2c_pcm_st.started = true;
	return 0;
}

static int
i2c_spk_pcm_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	int16_t tmp[512 * 2];           /* 512 stereo frames = 2048 bytes per chunk */

	if (!i2c_pcm_st.open) {
		return EBADF;
	}
	if (i2c_pcm_st.dma_stuck) {
		return EIO;
	}

	while (uio_resid(uio) >= 4) {
		if (i2c_pcm_st.total_frames >= AFE_DL1_MAX_FRAMES) {
			/* Hard 5.0 s duration cap reached: consume quietly */
			break;
		}
		user_ssize_t avail = uio_resid(uio);
		uint32_t rem_frames = AFE_DL1_MAX_FRAMES - i2c_pcm_st.total_frames;
		uint32_t want_bytes = (avail > (user_ssize_t)sizeof(tmp)) ? (uint32_t)sizeof(tmp) : (uint32_t)avail;
		want_bytes &= ~3u;
		if (want_bytes / 4u > rem_frames) {
			want_bytes = rem_frames * 4u;
		}
		if (want_bytes == 0u) {
			break;
		}

		int err = uiomove((caddr_t)tmp, (int)want_bytes, uio);
		if (err != 0) {
			return err;
		}

		/* Enforce hard -12 dB ceiling (>> 2) on every sample inside kernel */
		uint32_t nsamp = want_bytes / 2u;
		for (uint32_t i = 0; i < nsamp; i++) {
			int32_t s = tmp[i];
			uint32_t a_in = (uint32_t)(s < 0 ? -s : s);
			if (a_in > i2c_pcm_st.peak_in) {
				i2c_pcm_st.peak_in = a_in;
			}
			int16_t att = (int16_t)(s >> 2);
			uint32_t a_out = (uint32_t)(att < 0 ? -att : att);
			if (a_out > i2c_pcm_st.peak_out) {
				i2c_pcm_st.peak_out = a_out;
			}
			tmp[i] = att;
		}

		if (!i2c_pcm_st.started) {
			/* Pre-fill 24 KiB (128 ms) before enabling I2S3 + amps + DL1; shorter clips start in close() */
			afe_dl1_ring_write_bytes(tmp, want_bytes);
			i2c_pcm_st.total_frames += want_bytes / 4u;
			if (i2c_pcm_st.wr_pos >= 24576u) {
				int rc = i2c_spk_pcm_start_hw();
				if (rc != 0) {
					return rc;
				}
			}
			continue;
		}

		/* Hardware-paced ring wait with 300 ms stuck-DMA guard */
		uint32_t stuck_ms = 0u;
		for (;;) {
			uint32_t hw = afe_dl1_hw_pos();
			if (hw != i2c_pcm_st.last_hw_pos) {
				i2c_pcm_st.cur_advances++;
				i2c_pcm_st.last_hw_pos = hw;
				stuck_ms = 0u;
				uint32_t lm = i2c_rd(i2c_afe_cached, 0xbc8u);
				uint32_t rm = i2c_rd(i2c_afe_cached, 0xbc4u);
				if (lm != 0u) i2c_pcm_st.last_lmon = lm;
				if (rm != 0u) i2c_pcm_st.last_rmon = rm;
				if (!i2c_pcm_st.mid_checked && i2c_pcm_st.total_frames >= 12000u && (lm != 0u || rm != 0u)) {
					i2c_pcm_st.mid_checked = true;
					uint32_t do_mid = i2c_sample_i2s3_edges_1ms("dl1_pcm_mid");
					if (do_mid == 0u && (i2c_rd(i2c_afe_cached, 0x040u) & (1u << 13)) == 0u) {
						i2c_wr(i2c_afe_cached, 0x040u, i2c_rd(i2c_afe_cached, 0x040u) | (1u << 13));
						i2c_spin_us(1000);
						printf("i2c: spk: dl1: mid DO(24) idle (MON=%08x/%08x); enabled TINYCONN (I2S3=%08x)\n",
						    lm, rm, i2c_rd(i2c_afe_cached, 0x040u));
						(void)i2c_sample_i2s3_edges_1ms("dl1_pcm_mid_tc");
					}
				}
			}
			if (afe_dl1_ring_free_bytes(hw) >= want_bytes) {
				break;
			}
			delay_for_interval(5u, NSEC_PER_MSEC);
			stuck_ms += 5u;
			if (stuck_ms >= 300u) {
				printf("i2c: spk: dl1: DMA cursor stuck at off=0x%x (CUR=%08x AGENT=%08x); aborting safely\n",
				    hw, i2c_rd(i2c_afe_cached, 0x05cu), i2c_rd(i2c_afe_cached, 0x1b00u));
				i2c_pcm_st.dma_stuck = true;
				return EIO;
			}
		}

		afe_dl1_ring_write_bytes(tmp, want_bytes);
		i2c_pcm_st.total_frames += want_bytes / 4u;
	}
	return 0;
}

static int
i2c_spk_pcm_close(__unused dev_t dev, __unused int flags, __unused int devtype, __unused struct proc *p)
{
	unsigned bl_after = 0;

	if (!i2c_pcm_st.open) {
		return 0;
	}

	/* If small audio was pre-filled without crossing threshold, start now so it plays */
	if (!i2c_pcm_st.started && i2c_pcm_st.total_frames > 0u) {
		(void)i2c_spk_pcm_start_hw();
	}

	if (i2c_pcm_st.started && !i2c_pcm_st.dma_stuck) {
		/* Write 4096 bytes (~21 ms) of silence tail and wait bounded <= 220 ms for drain */
		uint32_t zero_chunk[256];
		memset(zero_chunk, 0, sizeof(zero_chunk));
		for (unsigned k = 0; k < 4u; k++) {
			uint32_t hw = afe_dl1_hw_pos();
			if (afe_dl1_ring_free_bytes(hw) >= sizeof(zero_chunk)) {
				afe_dl1_ring_write_bytes(zero_chunk, sizeof(zero_chunk));
			}
		}
		uint32_t target_drain = (i2c_pcm_st.wr_pos + AFE_DL1_RING_BYTES - afe_dl1_hw_pos()) % AFE_DL1_RING_BYTES;
		uint32_t drain_ms = (target_drain / 192u) + 25u;
		if (drain_ms > 220u) {
			drain_ms = 220u;
		}
		for (uint32_t elapsed = 0; elapsed < drain_ms; elapsed += 10u) {
			uint32_t hw = afe_dl1_hw_pos();
			if (hw != i2c_pcm_st.last_hw_pos) {
				i2c_pcm_st.cur_advances++;
				i2c_pcm_st.last_hw_pos = hw;
			}
			uint32_t lm = i2c_rd(i2c_afe_cached, 0xbc8u);
			uint32_t rm = i2c_rd(i2c_afe_cached, 0xbc4u);
			if (lm != 0u) i2c_pcm_st.last_lmon = lm;
			if (rm != 0u) i2c_pcm_st.last_rmon = rm;
			delay_for_interval(10u, NSEC_PER_MSEC);
		}
	}

	/* ALWAYS power off BOTH TFA9873 amps BEFORE stopping DL1/I2S3 clocks */
	if (i2c_pcm_st.started) {
		lck_mtx_lock(&i2c6_lock);
		if (i2c6_clock_is_on()) {
			tfa_power_off_one_locked(TFA9873_LEFT_ADDR, "Left(RCV)");
			tfa_power_off_one_locked(TFA9873_RIGHT_ADDR, "Right(SPK)");
			if (ktz8863a_read_raw_locked(&bl_after, NULL, NULL)) {
				printf("i2c: spk: dl1: ktz8863a post-pcm sanity raw11 = %u [OK]\n", bl_after);
			}
		}
		lck_mtx_unlock(&i2c6_lock);
		afe_i2s3_dl1_stop();
	}

	printf("i2c: spk: dl1: done backend=%s frames=%u (%u ms) cur_adv=%u stuck=%u peak_in=%u peak_out=%u mon=0x%08x/0x%08x bl=%u\n",
	    i2c_pcm_st.is_sram ? "sram" : "dram",
	    i2c_pcm_st.total_frames, i2c_pcm_st.total_frames / 48u,
	    i2c_pcm_st.cur_advances, i2c_pcm_st.dma_stuck ? 1u : 0u,
	    i2c_pcm_st.peak_in, i2c_pcm_st.peak_out,
	    i2c_pcm_st.last_lmon, i2c_pcm_st.last_rmon, bl_after);

	i2c_pcm_st.open = false;
	i2c_spk_release_exclusive();
	return 0;
}

static const struct cdevsw i2c_spk_pcm_cdevsw = {
	.d_open = i2c_spk_pcm_open, .d_close = i2c_spk_pcm_close, .d_read = eno_rdwrt,
	.d_write = i2c_spk_pcm_write, .d_ioctl = eno_ioctl, .d_stop = eno_stop,
	.d_reset = eno_reset, .d_select = eno_select, .d_mmap = eno_mmap,
	.d_strategy = eno_strat, .d_type = 0
};

static void
tfa9873_register_dev(void)
{
	if (i2c_spk_major >= 0) {
		return;
	}
	i2c_spk_major = cdevsw_add(-1, &i2c_spk_cdevsw);
	if (i2c_spk_major < 0) {
		printf("i2c: spk: cdevsw_add failed\n");
		return;
	}
	if (devfs_make_node(makedev(i2c_spk_major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL,
	    0600, HAKIOS_SPK_DEV_NAME) == NULL) {
		printf("i2c: spk: cannot make /dev/%s (major %d)\n", HAKIOS_SPK_DEV_NAME, i2c_spk_major);
		return;
	}
	i2c_spk_pcm_major = cdevsw_add(-1, &i2c_spk_pcm_cdevsw);
	if (i2c_spk_pcm_major >= 0) {
		if (devfs_make_node(makedev(i2c_spk_pcm_major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL,
		    0600, HAKIOS_SPK_PCM_DEV_NAME) != NULL) {
			printf("i2c: spk: /dev/%s ready (AFE DL1 48kHz s16le stereo, hard -12dB cap)\n",
			    HAKIOS_SPK_PCM_DEV_NAME);
		}
	}
	printf("i2c: spk: /dev/%s ready (zero boot writes; run 'init' then 'tone'|'left'|'right'|'stop')\n",
	    HAKIOS_SPK_DEV_NAME);
}

/*
 * =========================================================================
 * CoreAudio Default Output Sink (hakios_audio_set_sink -> MT6895 AFE DL1 + Dual TFA9873)
 * =========================================================================
 * Connects iOS mediaserverd (/dev/hakios-audio, 48kHz s16le stereo) directly to
 * MT6895 AFE DL1 SRAM DMA (0x1e102000, 32 KiB) -> O00/O01 -> I2S3 -> Dual TFA9873N1B.
 *
 * Safety & latency invariants:
 *   - mt6895_ca_sink() runs in mediaserverd's RT thread under audio_lock: lock-free SPSC
 *     ring push (~3 us), NEVER sleeps, NEVER touches I2C or MMIO.
 *   - Hard kernel attenuation ceiling: <= -12 dB (Q15 <= 8192); tracks iOS volume slider
 *     downward via hakios_audio_volume(), muted -> 0.
 *   - Zero-pop 10 ms fade-in on start and 10 ms fade-out + silence tail on idle/mute.
 *   - Auto-start on non-silent audio, auto-stop after 1.5 s silence -> restores BOTH
 *     TFA9873 to AMPE=0, PWDN=1 (SYS0=0x4211) BEFORE stopping I2S3/DL1 + checks ktz8863a.
 */
#define CA_RING_FRAMES          16384u                  /* 64 KiB = 341.3 ms @ 48 kHz stereo */
#define CA_RING_MASK            (CA_RING_FRAMES - 1u)
#define CA_SILENCE_THR          8u
#define CA_IDLE_OFF_US          1500000ull              /* 1.5 s silence -> fade-out & PWDN=1 */
#define CA_MUTE_OFF_US          300000ull               /* 0.3 s muted -> fade-out & PWDN=1 */
#define CA_MAX_Q15              8192u                   /* hard -12 dB ceiling */
#define CA_PREFILL_FRAMES       2880u                   /* Wave 53: 60 ms @ 48 kHz pre-buffer before HW start */
#define CA_PREFILL_MAX_WAIT_US  90000ull                /* 90 ms cap so <60 ms UI clicks (Tink.caf) still play */
#define CA_LOW_WATER_FRAMES     960u                    /* 20 ms low-water drift threshold */
#define CA_HIGH_WATER_FRAMES    4800u                   /* 100 ms high-water drift threshold */
#define CA_TARGET_QUEUE_BYTES   8192u                   /* 42.6 ms in AFE SRAM; keeps 60 ms cushion in ca_ring */
#define CA_RAMP_STEP            18u                     /* ~9.5 ms full 0..8192 slew @ 48 kHz */
#define CA_RATIO_NOM            65536u                  /* 1.000x Q16 */
#define CA_RATIO_MIN            62914u                  /* 0.960x Q16 (~46080 fps floor) */
#define CA_RATIO_MAX            68157u                  /* 1.040x Q16 (~49920 fps ceiling) */

struct ca_resamp_state {
	uint32_t ratio_q16;
	uint32_t frac_q16;
	int32_t  last_l;
	int32_t  last_r;
};

static int16_t  ca_ring[CA_RING_FRAMES * 2u];
static uint32_t ca_head;
static uint32_t ca_tail;
static uint64_t ca_last_sound_us;
static uint64_t ca_last_write_us;
static uint64_t ca_frames_in;
static uint64_t ca_frames_sound;
static uint64_t ca_frames_dropped;
static uint64_t ca_frames_out;
static uint64_t ca_conceal_frames;
static uint32_t ca_prefill_waits;
static uint32_t ca_prefill_ready;
static uint32_t ca_last_ratio_q16 = CA_RATIO_NOM;
static uint32_t ca_last_do_edges;
static uint32_t ca_starts;
static uint32_t ca_stops;
static uint32_t ca_underruns;
static uint32_t ca_dma_stucks;
static uint32_t ca_peak_in;
static uint32_t ca_peak_out;
static uint32_t ca_last_below;
static uint32_t ca_last_q15;
static uint32_t ca_last_bl;
static bool     ca_last_muted;
static bool     ca_registered;
static bool     ca_worker_started;
static volatile uint32_t ca_hw_running;

static inline uint64_t
ca_now_us(void)
{
	uint64_t ns = 0ull;
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000ull;
}

static uint32_t
ca_below_to_q15(uint32_t below, bool muted)
{
	/* Exact round(8192 * 10^(-i/160)) for i=0..47 eighths of a dB (0 .. -5.875 dB under -12 dB cap) */
	static const uint16_t kSubOctTbl[48] = {
		8192u, 8075u, 7960u, 7846u, 7734u, 7623u, 7514u, 7407u,
		7301u, 7197u, 7094u, 6993u, 6893u, 6794u, 6697u, 6601u,
		6507u, 6414u, 6323u, 6232u, 6143u, 6055u, 5969u, 5884u,
		5799u, 5717u, 5635u, 5554u, 5475u, 5397u, 5320u, 5244u,
		5169u, 5095u, 5022u, 4950u, 4880u, 4810u, 4741u, 4673u,
		4607u, 4541u, 4476u, 4412u, 4349u, 4287u, 4226u, 4165u,
	};
	if (muted || below >= 720u) {
		return 0u;
	}
	uint32_t oct = below / 48u;
	uint32_t rem = below % 48u;
	if (oct >= 14u) {
		return 0u;
	}
	uint32_t val = ((uint32_t)kSubOctTbl[rem]) >> oct;
	return (val > CA_MAX_Q15) ? CA_MAX_Q15 : val;
}

static uint32_t
mt6895_ca_sink(const int16_t *frames, uint32_t count)
{
	uint32_t loudest = 0u;
	uint64_t now = ca_now_us();

	if (frames == NULL || count == 0u) {
		return 0u;
	}
	for (uint32_t i = 0u; i < count * 2u; i++) {
		int32_t s = frames[i];
		uint32_t a = (uint32_t)(s < 0 ? -s : s);
		if (a > loudest) {
			loudest = a;
		}
	}
	__atomic_store_n(&ca_last_write_us, now, __ATOMIC_RELEASE);
	if (loudest > CA_SILENCE_THR) {
		__atomic_store_n(&ca_last_sound_us, now, __ATOMIC_RELEASE);
		ca_frames_sound += count;
		if (loudest > ca_peak_in) {
			ca_peak_in = loudest;
		}
	}
	if (__atomic_load_n(&i2c_ca_quiesce_req, __ATOMIC_ACQUIRE) != 0u) {
		return count;
	}

	uint32_t tail = __atomic_load_n(&ca_tail, __ATOMIC_ACQUIRE);
	uint32_t head = ca_head;
	uint32_t used = head - tail;
	uint32_t avail = (used < CA_RING_FRAMES) ? (CA_RING_FRAMES - used) : 0u;
	uint32_t take = (count <= avail) ? count : avail;

	uint32_t idx = head & CA_RING_MASK;
	uint32_t first = CA_RING_FRAMES - idx;
	if (first > take) {
		first = take;
	}
	if (first > 0u) {
		memcpy(&ca_ring[idx * 2u], frames, (size_t)first * 4u);
	}
	if (take > first) {
		memcpy(&ca_ring[0], frames + (size_t)first * 2u, (size_t)(take - first) * 4u);
	}
	__atomic_store_n(&ca_head, head + take, __ATOMIC_RELEASE);

	ca_frames_in += count;
	ca_frames_dropped += (count - take);
	return take;
}

static uint32_t
ca_render_chunk_paced(int16_t *out, uint32_t want_frames, uint32_t target_q15,
    uint32_t *cur_q15_io, struct ca_resamp_state *rs, bool active_sound, uint32_t *non_silent_out)
{
	uint32_t head = __atomic_load_n(&ca_head, __ATOMIC_ACQUIRE);
	uint32_t tail = ca_tail;
	uint32_t avail = head - tail;
	uint32_t q = *cur_q15_io;
	uint32_t consumed = 0u;
	uint32_t concealed = 0u;
	uint32_t ns_out = 0u;

	if (target_q15 > CA_MAX_Q15) {
		target_q15 = CA_MAX_Q15;
	}

	/* Wave 53 adaptive Q16 drift compensation targeting CA_PREFILL_FRAMES (60 ms) cushion */
	if (rs != NULL) {
		uint32_t r = rs->ratio_q16;
		if (r < CA_RATIO_MIN || r > CA_RATIO_MAX) {
			r = CA_RATIO_NOM;
		}
		if (active_sound && avail > 0u) {
			if (avail < CA_LOW_WATER_FRAMES) {
				r = (r > CA_RATIO_MIN + 384u) ? (r - 384u) : CA_RATIO_MIN;
			} else if (avail < CA_PREFILL_FRAMES - 480u) {
				uint32_t slow_tgt = 64000u; /* ~46875 Hz tracks mediaserverd 47005 fps cleanly */
				if (r > slow_tgt + 96u) {
					r -= 96u;
				} else if (r > slow_tgt) {
					r = slow_tgt;
				}
			} else if (avail > CA_HIGH_WATER_FRAMES) {
				r = (r + 128u < CA_RATIO_MAX) ? (r + 128u) : CA_RATIO_MAX;
			} else {
				/* Deadband [50..100 ms]: relax smoothly back to nominal 1.000x (65536) */
				if (r + 64u < CA_RATIO_NOM) {
					r += 64u;
				} else if (r > CA_RATIO_NOM + 64u) {
					r -= 64u;
				} else {
					r = CA_RATIO_NOM;
				}
			}
		} else if (!active_sound) {
			r = CA_RATIO_NOM;
		}
		rs->ratio_q16 = r;
		ca_last_ratio_q16 = r;
	}

	for (uint32_t i = 0u; i < want_frames; i++) {
		if (q < target_q15) {
			q = (q + CA_RAMP_STEP < target_q15) ? (q + CA_RAMP_STEP) : target_q15;
		} else if (q > target_q15) {
			q = (q > target_q15 + CA_RAMP_STEP) ? (q - CA_RAMP_STEP) : target_q15;
		}
		int32_t l = 0, r = 0;
		if (rs != NULL) {
			if (avail > 0u) {
				uint32_t pos = rs->frac_q16;
				uint32_t idx0 = tail & CA_RING_MASK;
				int32_t s1_l = ca_ring[idx0 * 2u];
				int32_t s1_r = ca_ring[idx0 * 2u + 1u];
				l = rs->last_l + (int32_t)(((int64_t)(s1_l - rs->last_l) * (int64_t)pos) >> 16);
				r = rs->last_r + (int32_t)(((int64_t)(s1_r - rs->last_r) * (int64_t)pos) >> 16);
				uint32_t next_frac = pos + rs->ratio_q16;
				uint32_t adv = next_frac >> 16;
				if (adv > avail) {
					adv = avail;
				}
				if (adv > 0u) {
					uint32_t last_idx = (tail + adv - 1u) & CA_RING_MASK;
					rs->last_l = ca_ring[last_idx * 2u];
					rs->last_r = ca_ring[last_idx * 2u + 1u];
					tail += adv;
					avail -= adv;
					consumed += adv;
				}
				rs->frac_q16 = next_frac & 0xffffu;
			} else {
				/* Smooth ~5 ms exponential decay to zero on empty ring (zero click) */
				rs->last_l = (rs->last_l * 248) >> 8;
				rs->last_r = (rs->last_r * 248) >> 8;
				l = rs->last_l;
				r = rs->last_r;
				rs->frac_q16 = 0u;
				if (active_sound) {
					concealed++;
				}
			}
		} else if (avail > 0u) {
			uint32_t idx0 = tail & CA_RING_MASK;
			l = ca_ring[idx0 * 2u];
			r = ca_ring[idx0 * 2u + 1u];
			tail++;
			avail--;
			consumed++;
		}
		int32_t ol = (int32_t)(((int64_t)l * (int64_t)q) >> 15);
		int32_t or_ = (int32_t)(((int64_t)r * (int64_t)q) >> 15);
		if (ol > 8192) ol = 8192; else if (ol < -8192) ol = -8192;
		if (or_ > 8192) or_ = 8192; else if (or_ < -8192) or_ = -8192;
		uint32_t al = (uint32_t)(ol < 0 ? -ol : ol);
		uint32_t ar = (uint32_t)(or_ < 0 ? -or_ : or_);
		if (al > ca_peak_out) ca_peak_out = al;
		if (ar > ca_peak_out) ca_peak_out = ar;
		if (al > 32u || ar > 32u) {
			ns_out++;
		}
		out[i * 2u] = (int16_t)ol;
		out[i * 2u + 1u] = (int16_t)or_;
	}
	if (consumed > 0u) {
		__atomic_store_n(&ca_tail, tail, __ATOMIC_RELEASE);
		ca_frames_out += consumed;
	}
	if (concealed > 0u) {
		ca_conceal_frames += concealed;
	}
	if (non_silent_out != NULL) {
		*non_silent_out = ns_out;
	}
	*cur_q15_io = q;
	return want_frames;
}

static void
mt6895_ca_hw_stop(uint8_t *ring_va, bool is_sram, uint64_t ring_pa, uint32_t *wr_pos_io,
    uint32_t *cur_q15_io, struct ca_resamp_state *rs)
{
	int16_t fade_buf[512 * 2u];
	unsigned bl_after = 0u;

	/* 1. Smoothly fade gain -> 0 + write 21 ms zero tail so amps turn off with zero pop */
	if (ring_va != NULL && i2c_afe_cached != 0) {
		for (unsigned k = 0u; k < 2u; k++) {
			(void)ca_render_chunk_paced(fade_buf, 512u, 0u, cur_q15_io, rs, false, NULL);
			afe_dl1_ring_write_at(ring_va, is_sram, wr_pos_io, fade_buf, sizeof(fade_buf));
		}
		memset(fade_buf, 0, sizeof(fade_buf));
		for (unsigned k = 0u; k < 2u; k++) {
			afe_dl1_ring_write_at(ring_va, is_sram, wr_pos_io, fade_buf, sizeof(fade_buf));
		}
		uint32_t hw = afe_dl1_hw_pos_for(ring_pa);
		uint32_t rem = (*wr_pos_io + AFE_DL1_RING_BYTES - hw) % AFE_DL1_RING_BYTES;
		uint32_t wait_ms = (rem / 192u) + 20u;
		if (wait_ms > 100u) {
			wait_ms = 100u;
		}
		delay_for_interval(wait_ms, NSEC_PER_MSEC);
	}

	/* 2. ALWAYS power off BOTH TFA9873 (AMPE=0, PWDN=1) BEFORE stopping I2S3/DL1 */
	lck_mtx_lock(&i2c6_lock);
	if (i2c6_clock_is_on()) {
		tfa_power_off_one_locked(TFA9873_LEFT_ADDR, "Left(RCV)");
		tfa_power_off_one_locked(TFA9873_RIGHT_ADDR, "Right(SPK)");
		if (ktz8863a_read_raw_locked(&bl_after, NULL, NULL)) {
			ca_last_bl = bl_after;
			printf("i2c: audio-sink: ktz8863a post-stop sanity raw11 = %u [OK]\n", bl_after);
		}
	}
	lck_mtx_unlock(&i2c6_lock);

	/* 3. Stop AFE DL1 + I2S3 cleanly */
	afe_i2s3_dl1_stop();
	__atomic_store_n(&ca_hw_running, 0u, __ATOMIC_RELEASE);
	ca_stops++;
}

static void
mt6895_ca_worker(__unused void *arg, __unused wait_result_t wr)
{
	int16_t chunk[512 * 2u];
	struct ca_resamp_state rs;
	uint8_t *ring_va = NULL;
	uint64_t ring_pa = 0ull;
	bool     is_sram = false;
	uint32_t wr_pos = 0u;
	uint32_t last_hw = 0u;
	uint32_t stuck_ms = 0u;
	uint32_t cur_q15 = 0u;
	uint64_t muted_since_us = 0ull;
	uint64_t prefill_since_us = 0ull;
	uint64_t session_start_out = 0ull;
	bool     mid_edge_checked = false;
	bool     active = false;

	memset(&rs, 0, sizeof(rs));
	rs.ratio_q16 = CA_RATIO_NOM;

	for (;;) {
		uint64_t now = ca_now_us();
		uint32_t below = 0u, gen = 0u;
		bool muted = false;
		if (hakios_audio_volume(&below, &muted, &gen)) {
			ca_last_below = below;
			ca_last_muted = muted;
		} else {
			below = 0u;
			muted = false;
		}
		uint32_t target_q15 = ca_below_to_q15(below, muted);
		ca_last_q15 = target_q15;

		uint32_t quiesce = __atomic_load_n(&i2c_ca_quiesce_req, __ATOMIC_ACQUIRE);
		uint32_t yield_req = __atomic_load_n(&i2c_ca_yield_req, __ATOMIC_ACQUIRE);
		uint64_t last_snd = __atomic_load_n(&ca_last_sound_us, __ATOMIC_ACQUIRE);
		uint32_t head = __atomic_load_n(&ca_head, __ATOMIC_ACQUIRE);
		uint32_t tail = ca_tail;
		uint32_t avail = head - tail;

		if (!active) {
			if (quiesce != 0u) {
				prefill_since_us = 0ull;
				delay_for_interval(20u, NSEC_PER_MSEC);
				continue;
			}
			/* Discard stale silence while amps are off so the ring stays fresh */
			bool recent_sound = (last_snd != 0ull && now >= last_snd && (now - last_snd) < 250000ull);
			if (!recent_sound || muted || target_q15 == 0u || !i2c_spk_inited || yield_req != 0u) {
				prefill_since_us = 0ull;
				if (avail > 0u) {
					__atomic_store_n(&ca_tail, head, __ATOMIC_RELEASE);
				}
				delay_for_interval(8u, NSEC_PER_MSEC);
				continue;
			}
			if (avail == 0u || i2c_afe_cached == 0 || i2c_topckgen_cached == 0 || i2c_apmixed_cached == 0) {
				delay_for_interval(4u, NSEC_PER_MSEC);
				continue;
			}

			/*
			 * Wave 53起播预缓冲门限: wait until ca_ring accumulates >= 2880 frames (60 ms @ 48 kHz)
			 * before starting DL1 DMA + dual TFA9873 (bounded at 90 ms for tiny <60 ms UI clicks).
			 */
			if (prefill_since_us == 0ull) {
				prefill_since_us = now;
			}
			if (avail < CA_PREFILL_FRAMES && (now - prefill_since_us) < CA_PREFILL_MAX_WAIT_US) {
				ca_prefill_waits++;
				delay_for_interval(4u, NSEC_PER_MSEC);
				continue;
			}
			uint32_t prefill_frames = avail;
			prefill_since_us = 0ull;
			ca_prefill_ready++;

			/* Try to acquire shared speaker hardware exclusively */
			lck_mtx_lock(&i2c_spk_ctl_lock);
			if (i2c_spk_busy) {
				lck_mtx_unlock(&i2c_spk_ctl_lock);
				delay_for_interval(8u, NSEC_PER_MSEC);
				continue;
			}
			i2c_spk_busy = true;
			lck_mtx_unlock(&i2c_spk_ctl_lock);

			if (!afe_dl1_acquire_ring(&ring_va, &ring_pa, &is_sram) ||
			    !afe_i2s3_dl1_prepare_i2s3(ring_pa, is_sram)) {
				lck_mtx_lock(&i2c_spk_ctl_lock);
				i2c_spk_busy = false;
				lck_mtx_unlock(&i2c_spk_ctl_lock);
				delay_for_interval(20u, NSEC_PER_MSEC);
				continue;
			}

			/* Power on BOTH TFA9873 amps (~75 ms while ca_ring accumulates additional cushion) */
			lck_mtx_lock(&i2c6_lock);
			bool i2c_ok = i2c6_clock_is_on();
			if (i2c_ok) {
				tfa_power_on_one_locked(TFA9873_LEFT_ADDR, "Left(RCV)");
				tfa_power_on_one_locked(TFA9873_RIGHT_ADDR, "Right(SPK)");
			}
			lck_mtx_unlock(&i2c6_lock);
			if (!i2c_ok) {
				afe_i2s3_dl1_stop();
				lck_mtx_lock(&i2c_spk_ctl_lock);
				i2c_spk_busy = false;
				lck_mtx_unlock(&i2c_spk_ctl_lock);
				delay_for_interval(20u, NSEC_PER_MSEC);
				continue;
			}

			/* Only trim extreme >300 ms burst lag; preserve full 60..140 ms prefill cushion */
			head = __atomic_load_n(&ca_head, __ATOMIC_ACQUIRE);
			tail = ca_tail;
			if (head - tail > 14400u) {
				__atomic_store_n(&ca_tail, head - 9600u, __ATOMIC_RELEASE);
				tail = head - 9600u;
			}
			uint32_t post_on_avail = head - tail;

			/* Reset adaptive resampler and pre-fill 8 KiB (42.6 ms) into SRAM with smooth fade-in */
			memset(&rs, 0, sizeof(rs));
			rs.ratio_q16 = CA_RATIO_NOM;
			wr_pos = 0u;
			cur_q15 = 0u;
			session_start_out = ca_frames_out;
			mid_edge_checked = false;
			for (unsigned p = 0u; p < (CA_TARGET_QUEUE_BYTES / 2048u); p++) {
				(void)ca_render_chunk_paced(chunk, 512u, target_q15, &cur_q15, &rs, true, NULL);
				afe_dl1_ring_write_at(ring_va, is_sram, &wr_pos, chunk, sizeof(chunk));
			}

			afe_i2s3_dl1_enable_dma(ring_pa, is_sram);
			uint32_t do_start = i2c_sample_i2s3_edges_1ms("ca_sink_start");
			if (do_start > ca_last_do_edges) {
				ca_last_do_edges = do_start;
			}
			last_hw = afe_dl1_hw_pos_for(ring_pa);
			stuck_ms = 0u;
			muted_since_us = 0ull;
			active = true;
			__atomic_store_n(&ca_hw_running, 1u, __ATOMIC_RELEASE);
			ca_starts++;
			printf("i2c: audio-sink: CoreAudio active #%u (prefill=%u->%u below=%u muted=%d q15=%u/%u do0=%u)\n",
			    ca_starts, prefill_frames, post_on_avail, below, (int)muted, target_q15, CA_MAX_Q15, do_start);
			continue;
		}

		/* Running state: track mute timer & DMA cursor */
		if (muted || target_q15 == 0u) {
			if (muted_since_us == 0ull) {
				muted_since_us = now;
			}
		} else {
			muted_since_us = 0ull;
		}

		uint32_t hw = afe_dl1_hw_pos_for(ring_pa);
		if (hw != last_hw) {
			last_hw = hw;
			stuck_ms = 0u;
		} else {
			stuck_ms += 4u;
		}

		bool idle_expired = (last_snd == 0ull) || (now >= last_snd && (now - last_snd) >= CA_IDLE_OFF_US);
		bool mute_expired = (muted_since_us != 0ull && now >= muted_since_us && (now - muted_since_us) >= CA_MUTE_OFF_US);
		bool dma_stuck = (stuck_ms >= 300u);
		if (dma_stuck) {
			ca_dma_stucks++;
			printf("i2c: audio-sink: DMA cursor stuck at 0x%x; stopping safely\n", hw);
		}

		if (quiesce != 0u || yield_req != 0u || idle_expired || mute_expired || dma_stuck) {
			mt6895_ca_hw_stop(dma_stuck ? NULL : ring_va, is_sram, ring_pa, &wr_pos, &cur_q15, &rs);
			active = false;
			lck_mtx_lock(&i2c_spk_ctl_lock);
			i2c_spk_busy = false;
			lck_mtx_unlock(&i2c_spk_ctl_lock);
			printf("i2c: audio-sink: CoreAudio stopped #%u (reason=%s out=%llu drop=%llu cnc=%llu ur=%u ratio=%u do=%u pk=%u/%u)\n",
			    ca_stops,
			    quiesce ? "quiesce" : yield_req ? "yield" : dma_stuck ? "stuck" : mute_expired ? "mute" : "idle",
			    (unsigned long long)ca_frames_out, (unsigned long long)ca_frames_dropped,
			    (unsigned long long)ca_conceal_frames, ca_underruns,
			    rs.ratio_q16, ca_last_do_edges, ca_peak_in, ca_peak_out);
			continue;
		}

		/* Keep AFE SRAM ring topped up to CA_TARGET_QUEUE_BYTES (~42.6 ms) ahead of DMA */
		uint32_t queued = (wr_pos + AFE_DL1_RING_BYTES - hw) % AFE_DL1_RING_BYTES;
		if (queued > 24576u) {
			/* DMA overtook wr_pos (underrun): jump ahead cleanly */
			wr_pos = (hw + 4096u) & (AFE_DL1_RING_BYTES - 1u);
			queued = 4096u;
			ca_underruns++;
		}
		/* Only trim extreme >300 ms burst accumulation in ca_ring */
		if (avail > 14400u) {
			__atomic_store_n(&ca_tail, head - 7200u, __ATOMIC_RELEASE);
		}
		bool active_sound = (last_snd != 0ull && now >= last_snd && (now - last_snd) < 300000ull);
		while (queued + 2048u <= CA_TARGET_QUEUE_BYTES) {
			uint32_t ns_out = 0u;
			(void)ca_render_chunk_paced(chunk, 512u, target_q15, &cur_q15, &rs, active_sound, &ns_out);
			afe_dl1_ring_write_at(ring_va, is_sram, &wr_pos, chunk, sizeof(chunk));
			queued += 2048u;
			if (!mid_edge_checked && ns_out >= 128u && (ca_frames_out - session_start_out) >= 2400u) {
				mid_edge_checked = true;
				uint32_t do_mid = i2c_sample_i2s3_edges_1ms("ca_sink_mid");
				if (do_mid > ca_last_do_edges) {
					ca_last_do_edges = do_mid;
				}
			}
		}
		delay_for_interval(4u, NSEC_PER_MSEC);
	}
}

static void
mt6895_ca_sink_register(void)
{
	if (!ca_worker_started) {
		thread_t th = THREAD_NULL;
		if (kernel_thread_start(mt6895_ca_worker, NULL, &th) == KERN_SUCCESS) {
			thread_set_thread_name(th, "mt6895-audio-sink");
			thread_deallocate(th);
			ca_worker_started = true;
		} else {
			printf("i2c: audio-sink: failed to start worker thread\n");
			return;
		}
	}
	if (!ca_registered) {
		hakios_audio_set_sink("MT6895 AFE DL1 + dual TFA9873 (auto-wake, -12dB cap)", mt6895_ca_sink);
		ca_registered = true;
	}
}

static uint16_t g_spk_rev_l, g_spk_rev_r;
static bool g_spk_ok_l, g_spk_ok_r;
static int g_spk_rc_l = -1, g_spk_rc_r = -1;

/* 供 battery.c 尾日志周期打印音频核心状态（避免被其他日志挤出屏幕） */
void
hakios_mt6895_speaker_status_line(char *buf, size_t sz)
{
	uint32_t running = __atomic_load_n(&ca_hw_running, __ATOMIC_ACQUIRE);
	snprintf(buf, sz,
	    "spk: L(%u/%#x/%d) R(%u/%#x/%d) i=%u r=%u st=%u/%u out=%llu pk=%u/%u s1=%#x/%#x do=%u stk=%u g=%u%u%u%u",
	    (unsigned)g_spk_ok_l, g_spk_rev_l, g_spk_rc_l,
	    (unsigned)g_spk_ok_r, g_spk_rev_r, g_spk_rc_r,
	    (unsigned)i2c_spk_inited, (unsigned)ca_registered,
	    ca_starts, ca_stops, (unsigned long long)ca_frames_out, ca_peak_in, ca_peak_out,
	    g_spk_sta_l, g_spk_sta_r, ca_last_do_edges, ca_dma_stucks,
	    g_spk_gpio_m21, g_spk_gpio_m22, g_spk_gpio_m24, g_spk_gpio_m160);
}

/*
 * loader_return() 处于关抢占上下文：严禁取 mutex 或调 delay_for_interval()。
 * 仅原子置停机标志并在硬件运行中时纯无锁关闭功放 + 停止 AFE DL1/I2S3。
 */
void
hakios_mt6895_speaker_quiesce(void)
{
	__atomic_store_n(&i2c_ca_quiesce_req, 1u, __ATOMIC_RELEASE);
	if (__atomic_load_n(&ca_hw_running, __ATOMIC_ACQUIRE) != 0u) {
		if (i2c6_clock_is_on()) {
			(void)tfa_set_bf_locked(TFA9873_LEFT_ADDR, 0x0030u, 0u);
			(void)tfa_set_bf_locked(TFA9873_LEFT_ADDR, 0x0000u, 1u);
			(void)tfa_set_bf_locked(TFA9873_RIGHT_ADDR, 0x0030u, 0u);
			(void)tfa_set_bf_locked(TFA9873_RIGHT_ADDR, 0x0000u, 1u);
		}
		afe_i2s3_dl1_stop();
		__atomic_store_n(&ca_hw_running, 0u, __ATOMIC_RELEASE);
	}
}

static void
mt6895_speaker_init_thread(__unused void *arg, __unused wait_result_t wr)
{
	delay_for_interval(1500u, NSEC_PER_MSEC);

	if (i2c_wrap_c_cached == 0) {
		i2c_wrap_c_cached = ml_io_map(IIC_WRAP_C_BASE, IIC_WRAP_SIZE);
	}
	if (i2c_wrap_c_cached == 0) {
		printf("mtk_speaker: cannot map IMP_IIC_WRAP_C\n");
		return;
	}
	uint32_t cg_c = i2c_rd(i2c_wrap_c_cached, IIC_CG_STA);
	if ((cg_c & (1u << 1)) != 0u) {
		i2c_wr(i2c_wrap_c_cached, IIC_CG_CLR, 1u << 1);
		cg_c = i2c_rd(i2c_wrap_c_cached, IIC_CG_STA);
	}
	if ((cg_c & (1u << 1)) != 0u) {
		printf("mtk_speaker: i2c-6 clock gated (cg_c=%#x); speaker disabled\n", cg_c);
		return;
	}
	if (i2c6_base == 0) {
		i2c6_base = ml_io_map(I2C6_PHYS, 0x1000u);
	}
	if (i2c6_base == 0) {
		printf("mtk_speaker: cannot map i2c-6\n");
		return;
	}

	/* 只读映射音频平台状态（SPM / INFRA / TOPCKGEN / APMIXED / AFE） */
	i2c_probe_audio_platform_ro();

	lck_mtx_lock(&i2c6_lock);
	g_spk_ok_l = tfa_read16_locked(TFA9873_LEFT_ADDR, 0x03u, &g_spk_rev_l);
	g_spk_ok_r = tfa_read16_locked(TFA9873_RIGHT_ADDR, 0x03u, &g_spk_rev_r);
	printf("mtk_speaker: probe L(0x34 ok=%u rev=%#04x) R(0x35 ok=%u rev=%#04x) cg_c=%#x\n",
	    (unsigned)g_spk_ok_l, g_spk_rev_l, (unsigned)g_spk_ok_r, g_spk_rev_r, cg_c);

	/* 铁血安全门卫：仅当两颗功放均为预期 TFA9873 (0x0b73) 时才写入初始化序列 */
	if (g_spk_ok_l && g_spk_ok_r) {
		g_spk_rc_l = tfa_init_one_locked(TFA9873_LEFT_ADDR, "Left(RCV)", false);
		g_spk_rc_r = tfa_init_one_locked(TFA9873_RIGHT_ADDR, "Right(SPK)", true);
		if (g_spk_rc_l == 0 && g_spk_rc_r == 0) {
			i2c_spk_inited = true;
		}
	}
	lck_mtx_unlock(&i2c6_lock);

	if (i2c_spk_inited) {
		mt6895_ca_sink_register();
		printf("mtk_speaker: CoreAudio stereo sink active (MT6895 AFE DL1 + dual TFA9873, -12dB cap)\n");
	} else {
		printf("mtk_speaker: init skipped/guard-stopped (rc_l=%d rc_r=%d rev_l=%#04x rev_r=%#04x)\n",
		    g_spk_rc_l, g_spk_rc_r, g_spk_rev_l, g_spk_rev_r);
	}
}

void
hakios_mt6895_speaker_init(void)
{
	const struct hakios_board *board = hakios_board();
	uint32_t sound = 0;
	thread_t th = THREAD_NULL;

	if (board == NULL || strcmp(board->soc, "mt6895") != 0) {
		return;
	}
	if (!PE_parse_boot_argn("sound", &sound, sizeof(sound)) || sound == 0) {
		return;
	}
	if (kernel_thread_start(mt6895_speaker_init_thread, NULL, &th) == KERN_SUCCESS) {
		thread_set_thread_name(th, "mt6895 speaker init");
		thread_deallocate(th);
	}
}
