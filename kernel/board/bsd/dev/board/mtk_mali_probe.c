/*
 * MT6895 (rubens) Mali-G610 / MFG Stage-1, Stage-2a, Stage-2b & Stage-2d probe.
 *   mali=0 mali_probe=1 : strictly read-only snapshot of MFG/SPM/PLL/BP/VBUCK2 regs.
 *   mali=1              : Stage 1 power/BP/VBUCK2/26MHz (+ optional pdc/pll/gates).
 *   mali=2              : Stage 1 + Stage 2a (L2 on, FLUSH_CACHES, timestamp tick).
 *   mali=3 / 4          : Stage 1 + Stage 2a + load_firmware (4 KiB leaves, high DRAM)
 *                         + AS0 enable & readback (stops before MCU AUTO).
 *   mali=5              : Stage 3 + MCU_CONTROL=AUTO, poll GLOBAL_IF / sentinel, then DISABLE.
 *
 * Stage-2d GPUEB isolation (zero-recompile boot-args):
 *   mali_eb=0           : read 0x13c62000 TX_STS/RX_STS only.
 *   mali_eb=1           : read-only SRAM (0x13c5fd80) TX/RX + optional 0x7c300000[0..1].
 *   mali_eb=2           : write INIT_SHARED payload to SRAM TX[0..7] and read back (NO IRQ_SET).
 *   mali_eb=3           : send INIT_SHARED only (NO POWER_ON / POWER_OFF).
 *   mali_eb=4           : send INIT_SHARED + POWER_ON (and POWER_OFF if mali_eboff=1).
 *   mali_ebsh=0/1       : read 0x7c300000[0..1] when mali_eb >= 1 (default 1).
 *   mali_eb_only=1      : stop right after GPUEB step without touching SPM/GPU.
 *   mali_eb_nospm=1     : skip manual aoc_up/domain_on when mali_eb >= 4.
 *   mali_delay=<ms>     : initial worker delay in ms (default 2000, max 60000).
 *
 * Safety:
 *   - Uses kmem_alloc() high DRAM (mali_low=0 semantics) to stay clear of 0x50000000 UEFI FD.
 *   - 0x7c300000 (size 0x200000) verified as rubens me_GPUEB_SHARED in pl_lk.log; read-only here.
 *   - Never touches forbidden addresses: 0x13bfee00, 0x13c40000, 0x13f91034.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/vm_types.h>
#include <pexpert/pexpert.h>
#include <sys/systm.h>
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>

#include "hakios_mali_fw.h"
#include "log.h"

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern uint64_t kvtophys(vm_offset_t va);
extern void FlushPoC_DcacheRegion(vm_offset_t va, size_t length);
extern int hakios_mtk_pmif_read8(uint32_t sid, uint16_t addr, uint8_t *out);
extern int hakios_mtk_pmif_write8(uint32_t sid, uint16_t addr, uint8_t val);

/* Physical bases verified against rubens.dts / rubens_iomem.txt / pl_lk.log */
#define MALI_SPM_PHYS           0x1c001000UL
#define MALI_TOPCKGEN_PHYS      0x10000000UL
#define MALI_INFRACFG_PHYS      0x10001000UL
#define MALI_MFGRPC_PHYS        0x13f91000UL
#define MALI_MFGPLL_PHYS        0x13fa0000UL
#define MALI_MFGCFG_PHYS        0x13fbf000UL
#define MALI_GPU_PHYS           0x13000000UL
#define MALI_GPUEB_SRAM_PHYS    0x13c5fd80UL
#define MALI_GPUEB_SRAM_SIZE    0x280UL
#define MALI_GPUEB_CTL_PHYS     0x13c62000UL
#define MALI_GPUEB_CTL_SIZE     0x80UL

/* GPUEB mailbox protocol (ref-hakios-xaga + rubens.dts + pl_lk.log mblock-R[37]) */
#define EB_CTL_TX_STS           0x00u
#define EB_CTL_IRQ_SET          0x04u
#define EB_CTL_IRQ_CLR          0x74u
#define EB_CTL_RX_STS           0x78u
#define EB_CHAN_MASK            (1u << 1)
#define EB_TX_OFF               0x010u
#define EB_RX_OFF               0x0bcu
#define EB_MSG_WORDS            8u
#define EB_CMD_INIT_SHARED      0u
#define EB_CMD_POWER            6u
#define EB_CMD_COMMIT           7u
#define EB_TARGET_GPU           1u
#define EB_TARGET_STACK         2u
#define EB_POWER_OFF            0u
#define EB_POWER_ON             1u
#define EB_SHARED_PHYS          0x7c300000u
#define EB_GPUFREQ_MEM_SIZE     0x1000u
#define EB_GPUFREQ_STATUS_SZ    0x400u

/* SPM registers */
#define SPM_SEMA_M4             0x06acu
#define SPM_MFG0_PWR_CON        0x0eb8u
#define SPM_MFG1_PWR_CON        0x0ebcu
#define SPM_BUCK_ISO            0x0f30u
#define AOC_VGPU_SRAM_ISO       (1u << 9)
#define AOC_VGPU_LATCH          (1u << 10)
#define SPM_PWR_STATUS          0x0f34u
#define SPM_PWR_STATUS2         0x0f38u
#define SPM_PWR_STATUS_GF       0x0f3cu
#define MFG_PWR_MASK            0x3ffcu

#define SPM_PWR_RST_B           (1u << 0)
#define SPM_PWR_ISO             (1u << 1)
#define SPM_PWR_ON              (1u << 2)
#define SPM_PWR_ON_2ND          (1u << 3)
#define SPM_PWR_CLK_DIS         (1u << 4)
#define SPM_SRAM_PDN            (1u << 8)
#define SPM_SRAM_ACK            (1u << 12)
#define SPM_STA_MASK            0xc0000000u

/* TOPCKGEN registers */
#define CLK_UPDATE              0x0004u
#define CLK_CFG_4               0x0050u
#define CLK_CFG_4_CLR           0x0058u
#define CLK_CFG_5               0x0060u
#define CLK_CFG_5_SET           0x0064u
#define CLK_CFG_5_CLR           0x0068u
#define CLK_CFG_30              0x01f0u
#define CLK_CFG_30_SET          0x01f4u
#define CLK_CFG_30_CLR          0x01f8u
#define MFG_REF_MASK            0x03000000u
#define MFG_REF_SHIFT           19u
#define MFG_SEL_1_MASK          0x00000003u
#define MFG_SEL_0_BIT           (1u << 16)

/* Bus protect registers */
#define BP_MD0_EN               0x0ca0u
#define BP_MD0_CLR              0x0ca8u
#define BP_MD0_STA              0x0cacu
#define BP_MD0_MASK             0x0000000fu
#define BP_EMI0_CLR             0x0c68u
#define BP_EMI0_STA             0x0c6cu
#define BP_EMI0_MASK            0x000c0000u
#define BP_EMI1_CLR             0x0c78u
#define BP_EMI1_STA             0x0c7cu
#define BP_EMI1_MASK            0x000c0000u
#define BP_MFGRPC_CLR           0x0044u
#define BP_MFGRPC_STA           0x0048u
#define BP_MFGRPC_MASK          0x000f0000u

/* MFGPLL registers */
#define MFGPLL_CON0             0x0008u
#define MFGPLL_CON1             0x000cu
#define MFGPLL_CON3             0x0014u
#define MFGPLL_GPUEB_EN         0x0808u
#define MFGPLL_GPUEB_CTRL       0x0840u
#define PLL_PWR_ON              (1u << 0)
#define PLL_ISO_EN              (1u << 1)
#define PLL_EN                  (1u << 0)
#define PLL_PCW_CHG             (1u << 31)
#define PLL_POSDIV_8            (3u << 24)
#define PLL_PCW_300MHZ          0x1713b1u

/* MFGCFG registers */
#define MFGCFG_STA              0x0000u
#define MFGCFG_CLR              0x0008u
#define MFGCFG_BG3D             (1u << 0)
#define MFG_DCM_CON_0           0x0010u
#define MFG_ASYNC_CON           0x0020u
#define MFG_ASYNC_CON_1         0x0024u
#define MFG_GLOBAL_CON          0x00b0u
#define MFG_QCHANNEL_CON        0x00b4u
#define MFG_ACTIVE_SEL          (1u << 0)
#define MFG_TIMESTAMP           0x0130u
#define MFG_AXCOHERENCE         0x0168u
#define MFG_DEBUG_SEL           0x0170u
#define MFG_DEBUG_TOP_SEL       0x00000003u
#define MFG_DEBUG_TOP           0x0178u
#define MFG_I2M_OSTD            0x0f40u
#define MFG_I2M_CFG_00          0x0f60u
#define MFG_I2M_CFG_01          0x0f64u
#define MFG_I2M_CFG_02          0x0f68u
#define MFG_I2M_CFG_03          0x0fa8u
#define MFG_MEM0_MST_CG         (1u << 22)
#define MFG_MEM0_SLV_CG         (1u << 23)
#define MFG_MEM1_MST_CG         (1u << 24)
#define MFG_MEM1_SLV_CG         (1u << 25)
#define MFG_FAXI_SOC_IN_EN      (1u << 0)
#define MFG_QCHANNEL_EN         (1u << 4)
#define PDC_SC_BASE             0x0400u
#define PDC_SC_STEP             0x0018u
#define PDC_SC_RSV              0x0004u
#define PDC_CORES               10u

/* Mali-G610 registers (verified against ref-hakios-xaga) */
#define GPU_ID_OFF              0x000u
#define GPU_MMU_FEAT_OFF        0x014u
#define GPU_AS_PRESENT_OFF      0x018u
#define GPU_CSF_ID_OFF          0x01cu
#define GPU_INT_RAW_OFF         0x020u
#define GPU_INT_CLEAR_OFF       0x024u
#define GPU_INT_MASK_OFF        0x028u
#define GPU_CMD_OFF             0x030u
#define GPU_STATUS_OFF          0x034u
#define GPU_FAULT_STATUS_OFF    0x03cu
#define GPU_L2_CONFIG_OFF       0x048u
#define GPU_PWR_KEY_OFF         0x050u
#define GPU_CYCLE_COUNT_OFF     0x090u
#define GPU_TIMESTAMP_OFF       0x098u
#define GPU_THREAD_MAX_OFF      0x0a0u
#define GPU_SHADER_PRESENT_OFF  0x100u
#define GPU_TILER_PRESENT_OFF   0x110u
#define GPU_L2_PRESENT_OFF      0x120u
#define GPU_SHADER_READY_OFF    0x140u
#define GPU_TILER_READY_OFF     0x150u
#define GPU_L2_READY_OFF        0x160u
#define GPU_L2_PWRON_OFF        0x1a0u
#define GPU_L2_PWRTRANS_OFF     0x220u
#define GPU_L2_PWRACTIVE_OFF    0x260u
#define GPU_COH_FEATURES_OFF    0x300u
#define GPU_COH_PROTOCOL_OFF    0x304u
#define GPU_MCU_CONTROL_OFF     0x700u
#define GPU_MCU_STATUS_OFF      0x704u
#define GPU_STACK_PRESENT_OFF   0xe00u
#define GPU_STACK_READY_OFF     0xe10u
#define GPU_JOB_INT_RAW_OFF     0x1000u
#define GPU_JOB_INT_CLEAR_OFF   0x1004u
#define GPU_JOB_INT_MASK_OFF    0x1008u
#define GPU_JOB_INT_STATUS_OFF  0x100cu
#define GPU_MMU_INT_RAW_OFF     0x2000u
#define GPU_MMU_INT_CLEAR_OFF   0x2004u
#define GPU_MMU_INT_MASK_OFF    0x2008u

#define AS_REG(as, off)         (0x2400u + ((as) << 6) + (off))
#define AS_TRANSTAB             0x00u
#define AS_MEMATTR              0x08u
#define AS_COMMAND              0x18u
#define AS_FAULTSTATUS          0x1cu
#define AS_FAULTADDR            0x20u
#define AS_STATUS               0x28u
#define AS_TRANSCFG             0x30u
#define AS_CMD_UPDATE           1u

#define GPU_CMD_SOFT_RESET      0x101u
#define GPU_CMD_FLUSH_CACHES    0x3304u
#define GPU_IRQ_RESET_COMPLETED (1u << 8)
#define GPU_IRQ_CLEAN_CACHES    (1u << 17)
#define GPU_IRQ_MASK_VENDOR     0x00080503u
#define GPU_JOB_GLOBAL_IF       (1u << 31)
#define GPU_COHERENCY_NONE      31u
#define GPU_PWR_KEY_UNLOCK      0x2968a819u
#define GPU_MCU_CTRL_DISABLE    0u
#define GPU_MCU_CTRL_ENABLE     1u
#define GPU_MCU_CTRL_AUTO       2u

/* CSF firmware & AArch64 4 KiB page table definitions */
#define FW_MAGIC                0xc3f13a6eu
#define FW_ENTRY_IFACE          0u
#define SEC_WR                  (1u << 1)
#define SEC_EX                  (1u << 2)
#define SEC_CACHE_MASK          (3u << 3)
#define SEC_CACHED              (1u << 3)
#define SEC_SHARED              (1u << 30)
#define MALI_SHARED_VA          0x04000000ULL
#define SENTINEL_VERSION        0xff5aa5f0u

#define PT_LEAF_GRANULE         0x1000ULL
#define MALI_MEMATTR            0x00084c8d888d8f88ULL
#define MALI_TRANSCFG_AS0       ((2ULL << 24) | (1ULL << 30) | 6ULL)
#define IDX_CACHE               0u
#define IDX_NC                  5u
#define PTE_TABLE               3ULL
#define PTE_PAGE                3ULL
#define PTE_UNPRIV              (1ULL << 6)
#define PTE_RDONLY              (3ULL << 6)
#define PTE_SH_OS               (2ULL << 8)
#define PTE_SH_IS               (3ULL << 8)
#define PTE_AF                  (1ULL << 10)
#define PTE_NG                  (1ULL << 11)
#define PTE_XN                  (1ULL << 54)
#define PTE_ADDRESS             0x0000fffffffff000ULL
#define MP_MAX_SECT             16u
#define MP_MAX_PT               64u

/* MT6368 VBUCK2 (SID 5) */
#define MT6368_SID              5u
#define VBUCK2_EN               0x0240u
#define VBUCK2_EN_SET           0x0241u
#define VBUCK2_EN_MASK          (1u << 2)
#define VBUCK2_VSEL             0x024eu

char g_mali_probe_buf[4096];
static size_t g_mp_off;

static unsigned g_mali_lvl;
static unsigned g_mali_probe;
static unsigned g_mali_pdc;
static unsigned g_mali_pll;
static unsigned g_mali_gates;
static unsigned g_mali_sema;
static unsigned g_mali_l2 = 1;
static unsigned g_mali_flush = 1;
static unsigned g_mali_reset;
static unsigned g_mali_coh;
static unsigned g_mali_pwrkey;
static unsigned g_mali_ptv;
static unsigned g_mali_ao;
static unsigned g_mali_fwnc;
static unsigned g_mali_fwx;
static unsigned g_mali_seq;
static unsigned g_mali_eb;
static unsigned g_mali_ebsh = 1;
static unsigned g_mali_eboff = 1;
static unsigned g_mali_eb_only;
static unsigned g_mali_eb_nospm;
static unsigned g_mali_gpm;
static unsigned g_mali_delay_ms = 2000;
static int32_t g_mali_opp = -1;
static int32_t g_mali_top_opp = -1;

static vm_offset_t g_eb_sram;
static vm_offset_t g_eb_ctl;
static vm_offset_t g_eb_shared;
static bool g_eb_inited;
static bool g_eb_held;

struct mp_mem {
	vm_offset_t kva;
	size_t size;
};

struct mp_pt {
	uint64_t pa;
	uint64_t *kva;
};

static struct mp_pt g_pt[MP_MAX_PT];
static unsigned g_pt_cnt;
static uint64_t *g_mcu_root;
static uint64_t g_mcu_root_pa;
static struct mp_mem g_sect_mem[MP_MAX_SECT];
static unsigned g_sect_cnt;
static unsigned g_leaf_cnt;
static struct mp_mem g_shared_mem;
static bool g_have_shared;

static inline uint32_t
mp_rd(vm_offset_t base, uint32_t off)
{
	return *(volatile uint32_t *)(base + off);
}

static inline void
mp_wr(vm_offset_t base, uint32_t off, uint32_t val)
{
	*(volatile uint32_t *)(base + off) = val;
}

static inline uint64_t
mp_rd64(vm_offset_t base, uint32_t off)
{
	uint64_t lo = mp_rd(base, off);
	uint64_t hi = mp_rd(base, off + 4u);
	return lo | (hi << 32);
}

static inline void
mp_wr64(vm_offset_t base, uint32_t off, uint64_t val)
{
	mp_wr(base, off, (uint32_t)val);
	mp_wr(base, off + 4u, (uint32_t)(val >> 32));
}

static inline uint32_t
mp_le32(const unsigned char *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	    ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void
mp_append(const char *fmt, ...)
{
	if (g_mp_off >= sizeof(g_mali_probe_buf) - 1) {
		return;
	}
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(g_mali_probe_buf + g_mp_off,
	    sizeof(g_mali_probe_buf) - g_mp_off, fmt, ap);
	va_end(ap);
	if (n > 0) {
		size_t add = (size_t)n;
		if (add >= sizeof(g_mali_probe_buf) - g_mp_off) {
			g_mp_off = sizeof(g_mali_probe_buf) - 1;
		} else {
			g_mp_off += add;
		}
	}
	__asm__ volatile ("dsb sy" ::: "memory");
}

static uint32_t
mp_select_debug_top(vm_offset_t mfgcfg)
{
	mp_wr(mfgcfg, MFG_QCHANNEL_CON, mp_rd(mfgcfg, MFG_QCHANNEL_CON) | MFG_ACTIVE_SEL);
	mp_wr(mfgcfg, MFG_DEBUG_SEL, mp_rd(mfgcfg, MFG_DEBUG_SEL) | MFG_DEBUG_TOP_SEL);
	__asm__ volatile ("dsb sy" ::: "memory");
	delay(2);
	return mp_rd(mfgcfg, MFG_DEBUG_SEL);
}

static bool
mp_gpueb_map_ctl(void)
{
	if (g_eb_ctl != 0) {
		return true;
	}
	g_eb_ctl = ml_io_map(MALI_GPUEB_CTL_PHYS, MALI_GPUEB_CTL_SIZE);
	return g_eb_ctl != 0;
}

static bool
mp_gpueb_map_sram(void)
{
	if (g_eb_sram != 0) {
		return true;
	}
	g_eb_sram = ml_io_map(MALI_GPUEB_SRAM_PHYS, MALI_GPUEB_SRAM_SIZE);
	return g_eb_sram != 0;
}

static bool
mp_gpueb_map_shared(void)
{
	if (!g_mali_ebsh) {
		return false;
	}
	if (g_eb_shared != 0) {
		return true;
	}
	g_eb_shared = ml_io_map(EB_SHARED_PHYS, EB_GPUFREQ_MEM_SIZE);
	return g_eb_shared != 0;
}

static int
mp_gpueb_xfer(const uint32_t msg[EB_MSG_WORDS], uint32_t reply_out[EB_MSG_WORDS], int *ack)
{
	if (!mp_gpueb_map_ctl() || !mp_gpueb_map_sram()) {
		return -5;
	}
	if ((mp_rd(g_eb_ctl, EB_CTL_RX_STS) & EB_CHAN_MASK) != 0u) {
		return -2;
	}
	unsigned sp = 0;
	for (; sp < 10000u; sp++) {
		if ((mp_rd(g_eb_ctl, EB_CTL_TX_STS) & EB_CHAN_MASK) == 0u) {
			break;
		}
		delay(100);
	}
	if (sp >= 10000u) {
		return -3;
	}
	for (uint32_t w = 0; w < EB_MSG_WORDS; w++) {
		mp_wr(g_eb_sram, EB_TX_OFF + w * 4u, msg[w]);
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	mp_wr(g_eb_ctl, EB_CTL_IRQ_SET, EB_CHAN_MASK);

	sp = 0;
	for (; sp < 10000u; sp++) {
		if ((mp_rd(g_eb_ctl, EB_CTL_RX_STS) & EB_CHAN_MASK) != 0u) {
			break;
		}
		delay(100);
	}
	if (sp >= 10000u) {
		mp_wr(g_eb_ctl, EB_CTL_IRQ_CLR, EB_CHAN_MASK);
		return -1;
	}
	uint32_t reply[EB_MSG_WORDS];
	for (uint32_t w = 0; w < EB_MSG_WORDS; w++) {
		reply[w] = mp_rd(g_eb_sram, EB_RX_OFF + w * 4u);
		if (reply_out != NULL) {
			reply_out[w] = reply[w];
		}
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	mp_wr(g_eb_ctl, EB_CTL_IRQ_CLR, EB_CHAN_MASK);
	if (ack != NULL) {
		*ack = (int)reply[2];
	}
	return 0;
}

static void
mp_gpueb_stage(vm_offset_t spm)
{
	if (!mp_gpueb_map_ctl()) {
		mp_append("eb: ctl-map-fail\n");
		return;
	}
	uint32_t tx_pre = mp_rd(g_eb_ctl, EB_CTL_TX_STS);
	uint32_t rx_pre = mp_rd(g_eb_ctl, EB_CTL_RX_STS);

	if (g_mali_eb == 0u) {
		mp_append("eb0: t=%x/%x\n", tx_pre, rx_pre);
		return;
	}
	if (!mp_gpueb_map_sram()) {
		mp_append("eb: sram-map-fail\n");
		return;
	}

	uint32_t sh0 = 0xdead0000u, sh1 = 0xdead0001u;
	if (g_mali_eb == 1u) {
		uint32_t tw0 = mp_rd(g_eb_sram, EB_TX_OFF);
		uint32_t tw2 = mp_rd(g_eb_sram, EB_TX_OFF + 8u);
		uint32_t rw0 = mp_rd(g_eb_sram, EB_RX_OFF);
		uint32_t rw2 = mp_rd(g_eb_sram, EB_RX_OFF + 8u);
		if (mp_gpueb_map_shared()) {
			sh0 = mp_rd(g_eb_shared, 0x00u);
			sh1 = mp_rd(g_eb_shared, 0x04u);
		}
		mp_append("eb1: t=%x/%x w=%x/%x r=%x/%x sh=%x/%x\n",
		    tx_pre, rx_pre, tw0, tw2, rw0, rw2, sh0, sh1);
		return;
	}

	uint32_t init_msg[EB_MSG_WORDS] = { 0 };
	init_msg[0] = EB_CMD_INIT_SHARED;
	init_msg[2] = EB_SHARED_PHYS;
	init_msg[4] = EB_SHARED_PHYS + EB_GPUFREQ_STATUS_SZ;
	init_msg[6] = EB_GPUFREQ_STATUS_SZ;
	init_msg[7] = EB_GPUFREQ_MEM_SIZE - EB_GPUFREQ_STATUS_SZ;

	if (g_mali_eb == 2u) {
		for (uint32_t w = 0; w < EB_MSG_WORDS; w++) {
			mp_wr(g_eb_sram, EB_TX_OFF + w * 4u, init_msg[w]);
		}
		__asm__ volatile ("dsb sy" ::: "memory");
		mp_append("eb2: wb=%x/%x/%x/%x\n",
		    mp_rd(g_eb_sram, EB_TX_OFF),
		    mp_rd(g_eb_sram, EB_TX_OFF + 8u),
		    mp_rd(g_eb_sram, EB_TX_OFF + 16u),
		    mp_rd(g_eb_sram, EB_TX_OFF + 24u));
		return;
	}

	int irc = 0, iack = 0;
	uint32_t irep[EB_MSG_WORDS] = { 0 };
	irc = mp_gpueb_xfer(init_msg, irep, &iack);
	if (irc == 0 && iack >= 0) {
		g_eb_inited = true;
	}
	if (g_mali_eb == 3u) {
		if (mp_gpueb_map_shared()) {
			sh0 = mp_rd(g_eb_shared, 0x00u);
			sh1 = mp_rd(g_eb_shared, 0x04u);
		}
		mp_append("eb3: i=%d/%d r=%x/%x/%x sh=%x/%x\n",
		    irc, iack, irep[0], irep[1], irep[2], sh0, sh1);
		return;
	}

	int prc = -9, pack = 0;
	if (g_eb_inited) {
		uint32_t pmsg[EB_MSG_WORDS] = { 0 };
		pmsg[0] = EB_CMD_POWER;
		pmsg[2] = EB_POWER_ON;
		prc = mp_gpueb_xfer(pmsg, NULL, &pack);
		if (prc == 0 && pack >= 0) {
			g_eb_held = true;
		}
	}
	if (g_eb_held && g_mali_opp >= 0) {
		int oack = 0;
		uint32_t msg[EB_MSG_WORDS] = { 0 };
		msg[0] = EB_CMD_COMMIT;
		msg[1] = EB_TARGET_STACK;
		msg[2] = (uint32_t)g_mali_opp;
		(void)mp_gpueb_xfer(msg, NULL, &oack);
		int top_opp = (g_mali_top_opp >= 0) ? g_mali_top_opp : (g_mali_opp == 0 ? 0 : -1);
		if (top_opp >= 0) {
			uint32_t tmsg[EB_MSG_WORDS] = { 0 };
			tmsg[0] = EB_CMD_COMMIT;
			tmsg[1] = EB_TARGET_GPU;
			tmsg[2] = (uint32_t)top_opp;
			(void)mp_gpueb_xfer(tmsg, NULL, &oack);
		}
	}
	mp_append("eb4: i=%d/%d p=%d/%d m1=%x gf=%x\n",
	    irc, iack, prc, pack,
	    mp_rd(spm, SPM_MFG1_PWR_CON),
	    mp_rd(spm, SPM_PWR_STATUS_GF) & MFG_PWR_MASK);
}

static void
mp_gpueb_power_off(int *out_rc, int *out_ack)
{
	if (!g_eb_held || !g_mali_eboff) {
		*out_rc = 9;
		*out_ack = 0;
		return;
	}
	uint32_t msg[EB_MSG_WORDS] = { 0 };
	msg[0] = EB_CMD_POWER;
	msg[2] = EB_POWER_OFF;
	int ack = 0;
	int rc = mp_gpueb_xfer(msg, NULL, &ack);
	if (rc == 0 && ack >= 0) {
		g_eb_held = false;
	}
	*out_rc = rc;
	*out_ack = ack;
}

static bool
mp_alloc_high(struct mp_mem *m, size_t size)
{
	vm_offset_t kva = 0;
	size = (size + PAGE_MASK) & ~(size_t)PAGE_MASK;
	if (size == 0) {
		return false;
	}
	if (kmem_alloc(kernel_map, &kva, size, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
	    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		return false;
	}
	for (size_t off = 0; off < size; off += PT_LEAF_GRANULE) {
		if (kvtophys(kva + off) == 0) {
			return false;
		}
	}
	m->kva = kva;
	m->size = size;
	__asm__ volatile ("dsb sy" ::: "memory");
	return true;
}

static void
mp_flush_mem(const struct mp_mem *m)
{
	FlushPoC_DcacheRegion(m->kva, m->size);
	__asm__ volatile ("dsb sy" ::: "memory");
}

static uint64_t *
mp_pt_kva(uint64_t pa)
{
	for (unsigned i = 0; i < g_pt_cnt; i++) {
		if (g_pt[i].pa == pa) {
			return g_pt[i].kva;
		}
	}
	return NULL;
}

static uint64_t *
mp_pt_new(uint64_t *out_pa)
{
	if (g_pt_cnt >= MP_MAX_PT) {
		return NULL;
	}
	struct mp_mem m;
	if (!mp_alloc_high(&m, PAGE_SIZE)) {
		return NULL;
	}
	mp_flush_mem(&m);
	uint64_t pa = kvtophys(m.kva);
	g_pt[g_pt_cnt].pa = pa;
	g_pt[g_pt_cnt].kva = (uint64_t *)m.kva;
	g_pt_cnt++;
	*out_pa = pa;
	return (uint64_t *)m.kva;
}

static bool
mp_pt_map(uint64_t *root, uint64_t va, uint64_t pa, uint64_t leaf)
{
	uint64_t *table = root;
	for (int level = 0; level < 3; level++) {
		unsigned idx = (unsigned)((va >> (39 - 9 * level)) & 0x1ffu);
		if (!(table[idx] & 1ULL)) {
			uint64_t child_pa = 0;
			if (mp_pt_new(&child_pa) == NULL) {
				return false;
			}
			table[idx] = (child_pa & PTE_ADDRESS) | PTE_TABLE | PTE_AF;
			FlushPoC_DcacheRegion((vm_offset_t)&table[idx], sizeof(uint64_t));
			__asm__ volatile ("dsb sy" ::: "memory");
		}
		table = mp_pt_kva(table[idx] & PTE_ADDRESS);
		if (table == NULL) {
			return false;
		}
	}
	unsigned l3 = (unsigned)((va >> 12) & 0x1ffu);
	table[l3] = (pa & PTE_ADDRESS) | leaf;
	FlushPoC_DcacheRegion((vm_offset_t)&table[l3], sizeof(uint64_t));
	__asm__ volatile ("dsb sy" ::: "memory");
	return true;
}

static bool
mp_load_fw(void)
{
	g_pt_cnt = 0;
	g_sect_cnt = 0;
	g_leaf_cnt = 0;
	g_have_shared = false;

	if (MALI_FW_LENGTH < 20u || mp_le32(kMaliFirmware) != FW_MAGIC) {
		return false;
	}
	uint32_t tbl_end = mp_le32(kMaliFirmware + 16);
	if (kMaliFirmware[5] != 0 || tbl_end > MALI_FW_LENGTH) {
		return false;
	}
	g_mcu_root = mp_pt_new(&g_mcu_root_pa);
	if (g_mcu_root == NULL) {
		return false;
	}

	uint32_t off = 20u;
	while (off + 4u <= tbl_end) {
		uint32_t ehdr = mp_le32(kMaliFirmware + off);
		uint32_t type = ehdr & 0xffu;
		uint32_t esize = (ehdr >> 8) & 0xffu;
		if (esize < 4u || (esize & 3u) || off + esize > tbl_end) {
			return false;
		}
		if (type == FW_ENTRY_IFACE) {
			const unsigned char *e = kMaliFirmware + off + 4u;
			if (esize < 24u) {
				return false;
			}
			uint32_t flags = mp_le32(e);
			uint64_t va_start = mp_le32(e + 4);
			uint64_t va_end = mp_le32(e + 8);
			uint32_t data_start = mp_le32(e + 12);
			uint32_t data_end = mp_le32(e + 16);
			if (va_end < va_start || (va_start & 0xfffu) || (va_end & 0xfffu) ||
			    data_end < data_start || data_end > MALI_FW_LENGTH ||
			    (uint64_t)(data_end - data_start) > (va_end - va_start)) {
				return false;
			}
			if (va_end > va_start) {
				if (g_sect_cnt >= MP_MAX_SECT) {
					return false;
				}
				struct mp_mem *sm = &g_sect_mem[g_sect_cnt];
				if (!mp_alloc_high(sm, (size_t)(va_end - va_start))) {
					return false;
				}
				if (data_end > data_start) {
					memcpy((void *)sm->kva, kMaliFirmware + data_start,
					    data_end - data_start);
				}
				mp_flush_mem(sm);

				unsigned index = (g_mali_fwnc || (flags & SEC_CACHE_MASK) != SEC_CACHED)
				    ? IDX_NC : IDX_CACHE;
				bool cached = (index == IDX_CACHE);
				uint64_t leaf = PTE_PAGE | PTE_AF | PTE_UNPRIV | ((uint64_t)index << 2);
				if (!g_mali_ptv) {
					leaf |= PTE_NG | (cached ? PTE_SH_IS : PTE_SH_OS);
				}
				if (!(flags & SEC_WR) && !g_mali_fwx) {
					leaf |= PTE_RDONLY;
				}
				if (!(flags & SEC_EX) && !g_mali_fwx) {
					leaf |= PTE_XN;
				}
				for (uint64_t va = va_start; va < va_end; va += PT_LEAF_GRANULE) {
					uint64_t pa = kvtophys(sm->kva + (size_t)(va - va_start));
					if (!mp_pt_map(g_mcu_root, va, pa, leaf)) {
						return false;
					}
					g_leaf_cnt++;
				}
				if (va_start == MALI_SHARED_VA) {
					if (!(flags & SEC_SHARED)) {
						return false;
					}
					g_shared_mem = *sm;
					g_have_shared = true;
				}
				g_sect_cnt++;
			}
		}
		off += esize;
	}
	return g_have_shared && g_sect_cnt > 0;
}

static bool
mp_as_ready(vm_offset_t gpu, unsigned as)
{
	for (unsigned i = 0; i < 100000u; i++) {
		if ((mp_rd(gpu, AS_REG(as, AS_STATUS)) & 1u) == 0u) {
			return true;
		}
		delay(1);
	}
	return false;
}

static bool
mp_domain_on(vm_offset_t spm, uint32_t at)
{
	uint32_t v = mp_rd(spm, at);
	if ((v & SPM_STA_MASK) == SPM_STA_MASK &&
	    !(v & (SPM_PWR_ISO | SPM_PWR_CLK_DIS)) &&
	    (v & SPM_PWR_RST_B) && !(v & SPM_SRAM_PDN)) {
		return true;
	}
	v |= SPM_PWR_ON;
	mp_wr(spm, at, v);
	v |= SPM_PWR_ON_2ND;
	mp_wr(spm, at, v);
	for (unsigned i = 0; i < 20000u; i++) {
		if ((mp_rd(spm, at) & SPM_STA_MASK) == SPM_STA_MASK) {
			break;
		}
		delay(10);
	}
	v = mp_rd(spm, at);
	if ((v & SPM_STA_MASK) != SPM_STA_MASK) {
		return false;
	}
	v &= ~SPM_PWR_CLK_DIS;
	mp_wr(spm, at, v);
	v &= ~SPM_PWR_ISO;
	mp_wr(spm, at, v);
	v |= SPM_PWR_RST_B;
	mp_wr(spm, at, v);
	v = mp_rd(spm, at);
	v &= ~SPM_SRAM_PDN;
	mp_wr(spm, at, v);
	for (unsigned i = 0; i < 20000u; i++) {
		if ((mp_rd(spm, at) & SPM_SRAM_ACK) == 0) {
			break;
		}
		delay(10);
	}
	uint32_t now = mp_rd(spm, at);
	return (now & SPM_STA_MASK) == SPM_STA_MASK &&
	    !(now & SPM_SRAM_PDN) && !(now & SPM_SRAM_ACK);
}

static void
mp_aoc_up(vm_offset_t spm)
{
	uint32_t iso = mp_rd(spm, SPM_BUCK_ISO);
	if ((iso & (AOC_VGPU_SRAM_ISO | AOC_VGPU_LATCH)) == 0) {
		return;
	}
	if (g_mali_sema) {
		for (unsigned i = 0; i < 20000u; i++) {
			mp_wr(spm, SPM_SEMA_M4, mp_rd(spm, SPM_SEMA_M4) | 1u);
			if ((mp_rd(spm, SPM_SEMA_M4) & 1u) == 1u) {
				break;
			}
			delay(1);
		}
	}
	iso = mp_rd(spm, SPM_BUCK_ISO) & ~AOC_VGPU_SRAM_ISO;
	mp_wr(spm, SPM_BUCK_ISO, iso);
	iso = mp_rd(spm, SPM_BUCK_ISO) & ~AOC_VGPU_LATCH;
	mp_wr(spm, SPM_BUCK_ISO, iso);
	__asm__ volatile ("dsb sy" ::: "memory");
	if (g_mali_sema) {
		mp_wr(spm, SPM_SEMA_M4, mp_rd(spm, SPM_SEMA_M4) | 1u);
		__asm__ volatile ("dsb sy" ::: "memory");
	}
}

static void
mp_pdc_enable(vm_offset_t mfgcfg)
{
	static const uint16_t kGroups[] = { 0xc0, 0x98, 0x100, 0x118, 0x120, 0x140, 0x1c0 };
	for (unsigned i = 0; i < PDC_CORES; i++) {
		uint32_t at = PDC_SC_BASE + i * PDC_SC_STEP;
		mp_wr(mfgcfg, at, mp_rd(mfgcfg, at) | 1u);
		mp_wr(mfgcfg, at + PDC_SC_RSV, mp_rd(mfgcfg, at + PDC_SC_RSV) | (1u << 31));
	}
	for (unsigned i = 0; i < sizeof(kGroups) / sizeof(kGroups[0]); i++) {
		mp_wr(mfgcfg, kGroups[i], mp_rd(mfgcfg, kGroups[i]) | 1u);
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	delay(50);
}

static void
mp_acp_and_gates(vm_offset_t mfgcfg)
{
	static const struct { uint32_t at, val; } kGals[] = {
		{ 0x8e0u, 0x855u }, { 0x8e8u, 0x855u }, { 0x910u, 0x855u }, { 0x918u, 0x855u },
		{ 0x900u, 0x055u }, { 0x908u, 0x055u }, { 0x920u, 0x055u }, { 0x928u, 0x055u },
	};
	mp_wr(mfgcfg, MFG_AXCOHERENCE, mp_rd(mfgcfg, MFG_AXCOHERENCE) | 0xfu);
	__asm__ volatile ("dsb sy" ::: "memory");
	for (unsigned i = 0; i < sizeof(kGals) / sizeof(kGals[0]); i++) {
		mp_wr(mfgcfg, kGals[i].at, mp_rd(mfgcfg, kGals[i].at) | kGals[i].val);
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	delay(10);

	uint32_t dcm = mp_rd(mfgcfg, MFG_DCM_CON_0);
	dcm |= 0x3fu;
	dcm &= ~(1u << 6);
	dcm |= (1u << 15);
	mp_wr(mfgcfg, MFG_DCM_CON_0, dcm);

	uint32_t a0 = mp_rd(mfgcfg, MFG_ASYNC_CON);
	a0 |= MFG_MEM0_SLV_CG | MFG_MEM1_SLV_CG | MFG_MEM0_MST_CG | MFG_MEM1_MST_CG;
	mp_wr(mfgcfg, MFG_ASYNC_CON, a0);

	mp_wr(mfgcfg, MFG_ASYNC_CON_1, mp_rd(mfgcfg, MFG_ASYNC_CON_1) | MFG_FAXI_SOC_IN_EN);

	uint32_t g = mp_rd(mfgcfg, MFG_GLOBAL_CON);
	g &= ~((1u << 8) | (1u << 10) | (1u << 21));
	g |= (1u << 13) | (1u << 14) | (1u << 17) | (1u << 18);
	mp_wr(mfgcfg, MFG_GLOBAL_CON, g);

	mp_wr(mfgcfg, MFG_QCHANNEL_CON, mp_rd(mfgcfg, MFG_QCHANNEL_CON) | MFG_QCHANNEL_EN);
	delay(2);
}

static void
mp_gpm_arm(vm_offset_t mfgcfg)
{
	mp_wr(mfgcfg, MFG_I2M_CFG_00, 0x20300316u);
	mp_wr(mfgcfg, MFG_I2M_CFG_01, 0x1800000cu);
	mp_wr(mfgcfg, MFG_I2M_CFG_02, 0x01010802u);
	mp_wr(mfgcfg, MFG_I2M_CFG_03, 0x000227f3u);
	__asm__ volatile ("dsb sy" ::: "memory");
	delay(1);
	mp_wr(mfgcfg, MFG_I2M_CFG_00, 0x20300317u);
	__asm__ volatile ("dsb sy" ::: "memory");
	delay(2);
}

static bool
mp_do_flush_caches(vm_offset_t gpu, unsigned *out_sp, uint32_t *out_ir)
{
	mp_wr(gpu, GPU_INT_CLEAR_OFF, GPU_IRQ_CLEAN_CACHES);
	mp_wr(gpu, GPU_CMD_OFF, GPU_CMD_FLUSH_CACHES);
	unsigned sp = 0;
	for (; sp < 100000u; sp++) {
		if (mp_rd(gpu, GPU_INT_RAW_OFF) & GPU_IRQ_CLEAN_CACHES) {
			break;
		}
		delay(1);
	}
	uint32_t ir = mp_rd(gpu, GPU_INT_RAW_OFF);
	if (sp < 100000u) {
		mp_wr(gpu, GPU_INT_CLEAR_OFF, GPU_IRQ_CLEAN_CACHES);
	}
	if (out_sp != NULL) {
		*out_sp = sp;
	}
	if (out_ir != NULL) {
		*out_ir = ir;
	}
	return sp < 100000u;
}

static void
mp_stage2a(vm_offset_t gpu, vm_offset_t infra, unsigned up, uint8_t vb_pre, uint8_t vb_post)
{
	uint32_t md0_en = mp_rd(infra, BP_MD0_EN) & BP_MD0_MASK;
	mp_append("s1: on=%u/12 vb=%02x>%02x m0e=%x gid=%08x\n",
	    up, vb_pre, vb_post, md0_en, mp_rd(gpu, GPU_ID_OFF));

	mp_append("s2pre: gs=%x ir=%x l2=%x/%x/%x cf=%x cp=%x lc=%x\n",
	    mp_rd(gpu, GPU_STATUS_OFF), mp_rd(gpu, GPU_INT_RAW_OFF),
	    mp_rd(gpu, GPU_L2_READY_OFF), mp_rd(gpu, GPU_L2_PWRACTIVE_OFF),
	    mp_rd(gpu, GPU_L2_PWRTRANS_OFF), mp_rd(gpu, GPU_COH_FEATURES_OFF),
	    mp_rd(gpu, GPU_COH_PROTOCOL_OFF), mp_rd(gpu, GPU_L2_CONFIG_OFF));

	if (g_mali_reset) {
		mp_wr(gpu, GPU_INT_CLEAR_OFF, GPU_IRQ_RESET_COMPLETED);
		mp_wr(gpu, GPU_CMD_OFF, GPU_CMD_SOFT_RESET);
		unsigned sp = 0;
		for (; sp < 100000u; sp++) {
			if (mp_rd(gpu, GPU_INT_RAW_OFF) & GPU_IRQ_RESET_COMPLETED) {
				break;
			}
			delay(1);
		}
		uint32_t ir = mp_rd(gpu, GPU_INT_RAW_OFF);
		if (sp < 100000u) {
			mp_wr(gpu, GPU_INT_CLEAR_OFF, GPU_IRQ_RESET_COMPLETED);
		}
		mp_append("rst: ok=%u sp=%u ir=%x gs=%x\n",
		    sp < 100000u ? 1u : 0u, sp, ir, mp_rd(gpu, GPU_STATUS_OFF));
		if (sp >= 100000u) {
			return;
		}
	}

	if (g_mali_pwrkey) {
		mp_wr(gpu, GPU_PWR_KEY_OFF, GPU_PWR_KEY_UNLOCK);
		__asm__ volatile ("dsb sy" ::: "memory");
	}
	if (g_mali_coh) {
		mp_wr(gpu, GPU_COH_PROTOCOL_OFF, GPU_COHERENCY_NONE);
		__asm__ volatile ("dsb sy" ::: "memory");
	}

	bool l2_ok = (mp_rd(gpu, GPU_L2_READY_OFF) & 1u) != 0u;
	if (g_mali_l2) {
		unsigned tsp = 0;
		for (; tsp < 100000u; tsp++) {
			if ((mp_rd(gpu, GPU_L2_PWRTRANS_OFF) & 1u) == 0u) {
				break;
			}
			delay(1);
		}
		mp_wr(gpu, GPU_L2_PWRON_OFF, 1u);
		unsigned sp = 0;
		for (; sp < 5000u; sp++) {
			if ((mp_rd(gpu, GPU_L2_READY_OFF) & 1u) == 1u) {
				break;
			}
			if (sp == 1500u) {
				mp_wr(gpu, GPU_L2_PWRON_OFF, 1u);
			}
			delay(1);
		}
		l2_ok = (sp < 5000u);
		mp_append("l2: ok=%u tsp=%u sp=%u r=%x a=%x t=%x ir=%x gs=%x\n",
		    l2_ok ? 1u : 0u, tsp, sp,
		    mp_rd(gpu, GPU_L2_READY_OFF), mp_rd(gpu, GPU_L2_PWRACTIVE_OFF),
		    mp_rd(gpu, GPU_L2_PWRTRANS_OFF), mp_rd(gpu, GPU_INT_RAW_OFF),
		    mp_rd(gpu, GPU_STATUS_OFF));
	}

	if (g_mali_flush && l2_ok) {
		unsigned sp = 0;
		uint32_t ir = 0;
		bool fl_ok = mp_do_flush_caches(gpu, &sp, &ir);
		mp_append("fl: ok=%u sp=%u ir=%x gs=%x fs=%x\n",
		    fl_ok ? 1u : 0u, sp, ir,
		    mp_rd(gpu, GPU_STATUS_OFF), mp_rd(gpu, GPU_FAULT_STATUS_OFF));
	}

	uint32_t ts0 = mp_rd(gpu, GPU_TIMESTAMP_OFF);
	delay(1000);
	uint32_t ts1 = mp_rd(gpu, GPU_TIMESTAMP_OFF);
	mp_append("rdy: sh=%x tl=%x sk=%x ts=%x>%x cy=%x\n",
	    mp_rd(gpu, GPU_SHADER_READY_OFF), mp_rd(gpu, GPU_TILER_READY_OFF),
	    mp_rd(gpu, GPU_STACK_READY_OFF), ts0, ts1, mp_rd(gpu, GPU_CYCLE_COUNT_OFF));
}

static void
mp_stage2b(vm_offset_t mfgcfg, vm_offset_t gpu, unsigned up, uint8_t vb_pre, uint8_t vb_post)
{
	if (g_mali_reset) {
		mp_wr(gpu, GPU_INT_CLEAR_OFF, GPU_IRQ_RESET_COMPLETED);
		mp_wr(gpu, GPU_CMD_OFF, GPU_CMD_SOFT_RESET);
		for (unsigned sp = 0; sp < 100000u; sp++) {
			if (mp_rd(gpu, GPU_INT_RAW_OFF) & GPU_IRQ_RESET_COMPLETED) {
				mp_wr(gpu, GPU_INT_CLEAR_OFF, GPU_IRQ_RESET_COMPLETED);
				break;
			}
			delay(1);
		}
	}
	if (g_mali_pwrkey) {
		mp_wr(gpu, GPU_PWR_KEY_OFF, GPU_PWR_KEY_UNLOCK);
	}
	if (g_mali_coh) {
		mp_wr(gpu, GPU_COH_PROTOCOL_OFF, GPU_COHERENCY_NONE);
	}

	/* Pre-start IRQ masks (all 1s = unmasked) matching ref-hakios-xaga */
	mp_wr(gpu, GPU_INT_CLEAR_OFF, GPU_IRQ_MASK_VENDOR);
	mp_wr(gpu, GPU_INT_MASK_OFF, GPU_IRQ_MASK_VENDOR);
	mp_wr(gpu, GPU_JOB_INT_CLEAR_OFF, 0xffffffffu);
	mp_wr(gpu, GPU_JOB_INT_MASK_OFF, 0xffffffffu);
	mp_wr(gpu, GPU_MMU_INT_CLEAR_OFF, 0xffffffffu);
	mp_wr(gpu, GPU_MMU_INT_MASK_OFF, 0x0000ffffu);

	/* L2 power-on & cache flush */
	for (unsigned tsp = 0; tsp < 100000u; tsp++) {
		if ((mp_rd(gpu, GPU_L2_PWRTRANS_OFF) & 1u) == 0u) {
			break;
		}
		delay(1);
	}
	mp_wr(gpu, GPU_L2_PWRON_OFF, 1u);
	bool l2_ok = false;
	for (unsigned sp = 0; sp < 5000u; sp++) {
		if ((mp_rd(gpu, GPU_L2_READY_OFF) & 1u) == 1u) {
			l2_ok = true;
			break;
		}
		if (sp == 1500u) {
			mp_wr(gpu, GPU_L2_PWRON_OFF, 1u);
		}
		delay(1);
	}
	bool fl_ok = l2_ok ? mp_do_flush_caches(gpu, NULL, NULL) : false;
	mp_append("s1: %u/12 vb=%02x>%02x g=%08x l2=%u fl=%u\n",
	    up, vb_pre, vb_post, mp_rd(gpu, GPU_ID_OFF),
	    l2_ok ? 1u : 0u, fl_ok ? 1u : 0u);
	if (!l2_ok) {
		mp_append("STOP: l2 off\n");
		return;
	}

	/* Load rubens mali_csffw.bin into high DRAM with 4 KiB GPU leaf mappings */
	if (!mp_load_fw()) {
		mp_append("STOP: fw fail s=%u p=%u l=%u\n", g_sect_cnt, g_pt_cnt, g_leaf_cnt);
		return;
	}
	uint64_t sh_pa = kvtophys(g_shared_mem.kva);
	mp_append("fw: s=%u p=%u l=%u rt=%llx sh=%llx\n",
	    g_sect_cnt, g_pt_cnt, g_leaf_cnt,
	    (unsigned long long)g_mcu_root_pa, (unsigned long long)sh_pa);

	/* Program AS0 */
	mp_wr(gpu, GPU_MMU_INT_CLEAR_OFF, 0xffffffffu);
	__asm__ volatile ("dsb sy" ::: "memory");
	bool as_rdy0 = mp_as_ready(gpu, 0);
	if (g_mali_ao) {
		mp_wr64(gpu, AS_REG(0, AS_TRANSCFG), MALI_TRANSCFG_AS0);
		mp_wr64(gpu, AS_REG(0, AS_TRANSTAB), g_mcu_root_pa);
		mp_wr64(gpu, AS_REG(0, AS_MEMATTR), MALI_MEMATTR);
	} else {
		mp_wr64(gpu, AS_REG(0, AS_TRANSTAB), g_mcu_root_pa);
		mp_wr64(gpu, AS_REG(0, AS_MEMATTR), MALI_MEMATTR);
		mp_wr64(gpu, AS_REG(0, AS_TRANSCFG), MALI_TRANSCFG_AS0);
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	mp_wr(gpu, AS_REG(0, AS_COMMAND), AS_CMD_UPDATE);
	__asm__ volatile ("dsb sy" ::: "memory");
	bool as_rdy1 = mp_as_ready(gpu, 0);
	mp_append("as0: %u/%u tt=%llx tc=%llx ma=%llx\n",
	    as_rdy0 ? 1u : 0u, as_rdy1 ? 1u : 0u,
	    (unsigned long long)mp_rd64(gpu, AS_REG(0, AS_TRANSTAB)),
	    (unsigned long long)mp_rd64(gpu, AS_REG(0, AS_TRANSCFG)),
	    (unsigned long long)mp_rd64(gpu, AS_REG(0, AS_MEMATTR)));
	mp_append("a0f: mir=%x st=%x fs=%x fa=%llx gf=%x\n",
	    mp_rd(gpu, GPU_MMU_INT_RAW_OFF), mp_rd(gpu, AS_REG(0, AS_STATUS)),
	    mp_rd(gpu, AS_REG(0, AS_FAULTSTATUS)),
	    (unsigned long long)mp_rd64(gpu, AS_REG(0, AS_FAULTADDR)),
	    mp_rd(gpu, GPU_FAULT_STATUS_OFF));

	if (g_mali_lvl < 5 || !as_rdy1) {
		return;
	}

	/* Write sentinel to shared interface version word and flush to DRAM */
	volatile uint32_t *ver_ptr = (volatile uint32_t *)g_shared_mem.kva;
	*ver_ptr = SENTINEL_VERSION;
	mp_flush_mem(&g_shared_mem);

	mp_wr(gpu, GPU_JOB_INT_CLEAR_OFF, 0xffffffffu);
	mp_wr(gpu, GPU_MMU_INT_CLEAR_OFF, 0xffffffffu);
	uint32_t ds = mp_select_debug_top(mfgcfg);
	mp_append("pre: mc=%x ms=%x jir=%x ir=%x ds=%x dt=%x os=%x\n",
	    mp_rd(gpu, GPU_MCU_CONTROL_OFF), mp_rd(gpu, GPU_MCU_STATUS_OFF),
	    mp_rd(gpu, GPU_JOB_INT_RAW_OFF), mp_rd(gpu, GPU_INT_RAW_OFF),
	    ds, mp_rd(mfgcfg, MFG_DEBUG_TOP), mp_rd(mfgcfg, MFG_I2M_OSTD));

	/* Start MCU */
	if (g_mali_seq) {
		mp_wr(gpu, GPU_MCU_CONTROL_OFF, GPU_MCU_CTRL_ENABLE);
		__asm__ volatile ("dsb sy" ::: "memory");
		delay(5);
	}
	mp_wr(gpu, GPU_MCU_CONTROL_OFF, GPU_MCU_CTRL_AUTO);
	__asm__ volatile ("dsb sy" ::: "memory");

	bool booted = false, saw_halt = false, saw_fatal = false;
	unsigned sp = 0;
	for (; sp < 500000u; sp++) {
		uint32_t jis = mp_rd(gpu, GPU_JOB_INT_STATUS_OFF);
		uint32_t ms = mp_rd(gpu, GPU_MCU_STATUS_OFF);
		if (ms == 2u) {
			saw_halt = true;
		}
		if (ms == 3u) {
			saw_fatal = true;
		}
		if (jis & GPU_JOB_GLOBAL_IF) {
			booted = true;
			break;
		}
		delay(1);
	}
	mp_flush_mem(&g_shared_mem);
	uint32_t ver_after = *ver_ptr;
	if (!booted && ver_after != SENTINEL_VERSION) {
		booted = true;
	}
	uint32_t dt_end = mp_rd(mfgcfg, MFG_DEBUG_TOP);
	uint32_t os_end = mp_rd(mfgcfg, MFG_I2M_OSTD);
	mp_append("mcu: ok=%u sp=%u ms=%x jr=%x js=%x mr=%x\n",
	    booted ? 1u : 0u, sp, mp_rd(gpu, GPU_MCU_STATUS_OFF),
	    mp_rd(gpu, GPU_JOB_INT_RAW_OFF), mp_rd(gpu, GPU_JOB_INT_STATUS_OFF),
	    mp_rd(gpu, GPU_MMU_INT_RAW_OFF));
	mp_append("end: v=%08x hf=%u/%u dt=%x os=%x fs=%x gs=%x\n",
	    ver_after, saw_halt ? 1u : 0u, saw_fatal ? 1u : 0u,
	    dt_end, os_end, mp_rd(gpu, AS_REG(0, AS_FAULTSTATUS)),
	    mp_rd(gpu, GPU_STATUS_OFF));

	/* Quiesce MCU, IRQs and GPUEB power ref cleanly before loader_return */
	uint32_t ts0 = mp_rd(gpu, GPU_TIMESTAMP_OFF);
	mp_wr(gpu, GPU_MCU_CONTROL_OFF, GPU_MCU_CTRL_DISABLE);
	__asm__ volatile ("dsb sy" ::: "memory");
	delay(2000);
	mp_wr(gpu, GPU_JOB_INT_CLEAR_OFF, 0xffffffffu);
	mp_wr(gpu, GPU_JOB_INT_MASK_OFF, 0u);
	mp_wr(gpu, GPU_INT_CLEAR_OFF, GPU_IRQ_MASK_VENDOR);
	mp_wr(gpu, GPU_INT_MASK_OFF, 0u);
	mp_wr(gpu, GPU_MMU_INT_CLEAR_OFF, 0xffffffffu);
	mp_wr(gpu, GPU_MMU_INT_MASK_OFF, 0u);
	int po_rc = 9, po_ack = 0;
	mp_gpueb_power_off(&po_rc, &po_ack);
	uint32_t ts1 = mp_rd(gpu, GPU_TIMESTAMP_OFF);
	mp_append("dis: mc=%x ms=%x po=%d/%d ts=%x>%x\n",
	    mp_rd(gpu, GPU_MCU_CONTROL_OFF), mp_rd(gpu, GPU_MCU_STATUS_OFF),
	    po_rc, po_ack, ts0, ts1);
}

static void
mali_probe_worker(void *arg, wait_result_t res)
{
	(void)arg;
	(void)res;
	if (g_mali_delay_ms > 60000u) {
		g_mali_delay_ms = 60000u;
	}
	delay(g_mali_delay_ms * 1000u);

	g_mp_off = 0;
	g_mali_probe_buf[0] = '\0';
	if (g_mali_lvl >= 3) {
		mp_append("m: l=%u pd=%u pl=%u g=%u eb=%u gp=%u pv=%u ao=%u\n",
		    g_mali_lvl, g_mali_pdc, g_mali_pll, g_mali_gates,
		    g_mali_eb, g_mali_gpm, g_mali_ptv, g_mali_ao);
	} else if (g_mali_lvl >= 2) {
		mp_append("mali: l=%u pdc=%u pll=%u g=%u l2=%u fl=%u rst=%u coh=%u pk=%u\n",
		    g_mali_lvl, g_mali_pdc, g_mali_pll, g_mali_gates,
		    g_mali_l2, g_mali_flush, g_mali_reset, g_mali_coh, g_mali_pwrkey);
	} else {
		mp_append("mali: l=%u pr=%u pdc=%u pll=%u g=%u sm=%u\n",
		    g_mali_lvl, g_mali_probe, g_mali_pdc, g_mali_pll, g_mali_gates, g_mali_sema);
	}

	vm_offset_t spm = ml_io_map(MALI_SPM_PHYS, 0x1000);
	vm_offset_t topck = ml_io_map(MALI_TOPCKGEN_PHYS, 0x1000);
	vm_offset_t infra = ml_io_map(MALI_INFRACFG_PHYS, 0x1000);
	vm_offset_t mfgrpc = ml_io_map(MALI_MFGRPC_PHYS, 0x1000);
	vm_offset_t mfgpll = ml_io_map(MALI_MFGPLL_PHYS, 0x1000);
	if (!spm || !topck || !infra || !mfgrpc || !mfgpll) {
		mp_append("err: map base failed\n");
		return;
	}

	uint8_t vb_en = 0xff, vb_vs = 0xff;
	int r_en = hakios_mtk_pmif_read8(MT6368_SID, VBUCK2_EN, &vb_en);
	int r_vs = hakios_mtk_pmif_read8(MT6368_SID, VBUCK2_VSEL, &vb_vs);
	uint8_t vb_pre = vb_en;

	if (g_mali_lvl < 2) {
		mp_append("pre: m0=%08x m1=%08x st=%x/%x/%x b=%x sm=%x\n",
		    mp_rd(spm, SPM_MFG0_PWR_CON), mp_rd(spm, SPM_MFG1_PWR_CON),
		    mp_rd(spm, SPM_PWR_STATUS) & MFG_PWR_MASK,
		    mp_rd(spm, SPM_PWR_STATUS2) & MFG_PWR_MASK,
		    mp_rd(spm, SPM_PWR_STATUS_GF) & MFG_PWR_MASK,
		    mp_rd(spm, SPM_BUCK_ISO), mp_rd(spm, SPM_SEMA_M4) & 1u);
		mp_append("clk: c4=%08x c5=%08x c30=%08x p=%08x/%08x/%08x\n",
		    mp_rd(topck, CLK_CFG_4), mp_rd(topck, CLK_CFG_5), mp_rd(topck, CLK_CFG_30),
		    mp_rd(mfgpll, MFGPLL_CON0), mp_rd(mfgpll, MFGPLL_CON1), mp_rd(mfgpll, MFGPLL_CON3));
		mp_append("eb: 808=%x 840=%08x vb=%02x/%02x(%d,%d) bp=%x/%x/%x/%x\n",
		    mp_rd(mfgpll, MFGPLL_GPUEB_EN), mp_rd(mfgpll, MFGPLL_GPUEB_CTRL),
		    vb_en, vb_vs, r_en, r_vs,
		    mp_rd(infra, BP_MD0_STA) & BP_MD0_MASK,
		    mp_rd(mfgrpc, BP_MFGRPC_STA) & BP_MFGRPC_MASK,
		    mp_rd(infra, BP_EMI0_STA) & BP_EMI0_MASK,
		    mp_rd(infra, BP_EMI1_STA) & BP_EMI1_MASK);
	}

	if (g_mali_lvl == 0) {
		mp_append("ro-done\n");
		hakios_say("%s", g_mali_probe_buf);
		return;
	}

	if (g_mali_lvl >= 3) {
		mp_gpueb_stage(spm);
		if (g_mali_eb_only) {
			int po_rc = 9, po_ack = 0;
			mp_gpueb_power_off(&po_rc, &po_ack);
			mp_append("eb-only po=%d/%d\n", po_rc, po_ack);
			hakios_say("%s", g_mali_probe_buf);
			return;
		}
		r_en = hakios_mtk_pmif_read8(MT6368_SID, VBUCK2_EN, &vb_en);
	}

	if (!(g_mali_eb_nospm && g_mali_eb >= 4u)) {
		mp_aoc_up(spm);
		for (unsigned pass = 0; pass < 2u; pass++) {
			for (unsigned i = 0; i < 12u; i++) {
				(void)mp_domain_on(spm, SPM_MFG1_PWR_CON + i * 4u);
			}
		}
	}
	unsigned up = 0;
	uint32_t ps = mp_rd(spm, SPM_PWR_STATUS);
	for (unsigned i = 0; i < 12u; i++) {
		if (ps & (1u << (2u + i))) {
			up++;
		}
	}
	uint32_t m1_now = mp_rd(spm, SPM_MFG1_PWR_CON);
	if (g_mali_lvl < 2) {
		mp_append("on: %u/12 m0=%08x m1=%08x m2=%08x st=%x/%x/%x\n",
		    up, mp_rd(spm, SPM_MFG0_PWR_CON), m1_now, mp_rd(spm, SPM_MFG1_PWR_CON + 4u),
		    ps & MFG_PWR_MASK, mp_rd(spm, SPM_PWR_STATUS2) & MFG_PWR_MASK,
		    mp_rd(spm, SPM_PWR_STATUS_GF) & MFG_PWR_MASK);
	}

	if ((m1_now & SPM_STA_MASK) != SPM_STA_MASK) {
		int po_rc = 9, po_ack = 0;
		mp_gpueb_power_off(&po_rc, &po_ack);
		mp_append("STOP: mfg1 off m1=%08x po=%d/%d\n", m1_now, po_rc, po_ack);
		hakios_say("%s", g_mali_probe_buf);
		return;
	}

	/* Release AXI bus protection */
	mp_wr(infra, BP_MD0_CLR, BP_MD0_MASK);
	mp_wr(mfgrpc, BP_MFGRPC_CLR, BP_MFGRPC_MASK);
	mp_wr(infra, BP_EMI0_CLR, BP_EMI0_MASK);
	mp_wr(infra, BP_EMI1_CLR, BP_EMI1_MASK);
	delay(20);

	/* Enable MT6368 VBUCK2 stack rail if still off */
	if (r_en == 0 && !(vb_en & VBUCK2_EN_MASK)) {
		(void)hakios_mtk_pmif_write8(MT6368_SID, VBUCK2_EN_SET, VBUCK2_EN_MASK);
		delay(2000);
		(void)hakios_mtk_pmif_read8(MT6368_SID, VBUCK2_EN, &vb_en);
	}

	/* Safe to map mfgcfg & GPU only after MFG1 STA_MASK is confirmed */
	vm_offset_t mfgcfg = ml_io_map(MALI_MFGCFG_PHYS, 0x1000);
	vm_offset_t gpu = ml_io_map(MALI_GPU_PHYS, g_mali_lvl >= 3 ? 0x4000 : 0x1000);
	if (!mfgcfg || !gpu) {
		int po_rc = 9, po_ack = 0;
		mp_gpueb_power_off(&po_rc, &po_ack);
		mp_append("err: map mfgcfg/gpu failed\n");
		return;
	}

	/* Switch to always-on 26 MHz crystal and ungate BG3D */
	mp_wr(topck, CLK_CFG_4_CLR, 1u << 31);
	mp_wr(topck, CLK_CFG_4_CLR, MFG_REF_MASK);
	mp_wr(topck, CLK_UPDATE, 1u << MFG_REF_SHIFT);
	delay(2);
	mp_wr(topck, CLK_CFG_30_CLR, MFG_SEL_0_BIT);
	delay(2);
	mp_wr(mfgcfg, MFGCFG_CLR, MFGCFG_BG3D);
	delay(50);

	if (g_mali_pdc) {
		mp_pdc_enable(mfgcfg);
	}

	uint32_t gpu_id = mp_rd(gpu, GPU_ID_OFF);
	if (g_mali_lvl < 2) {
		mp_append("id26: g=%08x c=%08x sh=%x t=%x l2=%x sk=%x as=%x m=%x\n",
		    gpu_id, mp_rd(gpu, GPU_CSF_ID_OFF), mp_rd(gpu, GPU_SHADER_PRESENT_OFF),
		    mp_rd(gpu, GPU_TILER_PRESENT_OFF), mp_rd(gpu, GPU_L2_PRESENT_OFF),
		    mp_rd(gpu, GPU_STACK_PRESENT_OFF), mp_rd(gpu, GPU_AS_PRESENT_OFF),
		    mp_rd(gpu, GPU_MMU_FEAT_OFF) & 0xffffu);
		mp_append("bpa: %x/%x/%x/%x sta=%x vb=%02x\n",
		    mp_rd(infra, BP_MD0_STA) & BP_MD0_MASK,
		    mp_rd(mfgrpc, BP_MFGRPC_STA) & BP_MFGRPC_MASK,
		    mp_rd(infra, BP_EMI0_STA) & BP_EMI0_MASK,
		    mp_rd(infra, BP_EMI1_STA) & BP_EMI1_MASK,
		    mp_rd(mfgcfg, MFGCFG_STA), vb_en);
	}

	if (gpu_id == 0 || gpu_id == 0xffffffffu) {
		int po_rc = 9, po_ack = 0;
		mp_gpueb_power_off(&po_rc, &po_ack);
		mp_append("STOP: bad gpu_id=%08x\n", gpu_id);
		hakios_say("%s", g_mali_probe_buf);
		return;
	}

	if (g_mali_pll) {
		mp_wr(mfgpll, MFGPLL_CON3, PLL_PWR_ON);
		delay(2);
		mp_wr(mfgpll, MFGPLL_CON3, mp_rd(mfgpll, MFGPLL_CON3) & ~PLL_ISO_EN);
		delay(2);
		mp_wr(mfgpll, MFGPLL_CON1, PLL_PCW_CHG | PLL_POSDIV_8 | PLL_PCW_300MHZ);
		mp_wr(mfgpll, MFGPLL_CON0, mp_rd(mfgpll, MFGPLL_CON0) | PLL_EN);
		delay(50);
		mp_wr(topck, CLK_CFG_30_SET, MFG_SEL_0_BIT);
		delay(2);
		mp_wr(topck, CLK_CFG_5_CLR, MFG_SEL_1_MASK);
		mp_wr(topck, CLK_CFG_5_SET, 2u);
		delay(2);
		mp_wr(mfgcfg, MFG_TIMESTAMP, 3u);
		delay(2);
	}
	if (g_mali_gates) {
		mp_acp_and_gates(mfgcfg);
	}
	if (g_mali_gpm) {
		mp_gpm_arm(mfgcfg);
	}
	if (g_mali_lvl < 2 && (g_mali_pll || g_mali_gates)) {
		mp_append("p: g=%08x p0=%x p1=%x c30=%x thr=%x\n",
		    mp_rd(gpu, GPU_ID_OFF), mp_rd(mfgpll, MFGPLL_CON0),
		    mp_rd(mfgpll, MFGPLL_CON1), mp_rd(topck, CLK_CFG_30),
		    mp_rd(gpu, GPU_THREAD_MAX_OFF));
	}

	if (g_mali_lvl == 2) {
		mp_stage2a(gpu, infra, up, vb_pre, vb_en);
	} else if (g_mali_lvl >= 3) {
		mp_stage2b(mfgcfg, gpu, up, vb_pre, vb_en);
	}
	hakios_say("%s", g_mali_probe_buf);
}

void
hakios_mtk_mali_probe_init(void)
{
	(void)PE_parse_boot_argn("mali", &g_mali_lvl, sizeof(g_mali_lvl));
	(void)PE_parse_boot_argn("mali_probe", &g_mali_probe, sizeof(g_mali_probe));
	(void)PE_parse_boot_argn("mali_pdc", &g_mali_pdc, sizeof(g_mali_pdc));
	(void)PE_parse_boot_argn("mali_pll", &g_mali_pll, sizeof(g_mali_pll));
	(void)PE_parse_boot_argn("mali_gates", &g_mali_gates, sizeof(g_mali_gates));
	(void)PE_parse_boot_argn("mali_sema", &g_mali_sema, sizeof(g_mali_sema));
	(void)PE_parse_boot_argn("mali_l2", &g_mali_l2, sizeof(g_mali_l2));
	(void)PE_parse_boot_argn("mali_flush", &g_mali_flush, sizeof(g_mali_flush));
	(void)PE_parse_boot_argn("mali_reset", &g_mali_reset, sizeof(g_mali_reset));
	(void)PE_parse_boot_argn("mali_coh", &g_mali_coh, sizeof(g_mali_coh));
	(void)PE_parse_boot_argn("mali_pwrkey", &g_mali_pwrkey, sizeof(g_mali_pwrkey));
	(void)PE_parse_boot_argn("mali_ptv", &g_mali_ptv, sizeof(g_mali_ptv));
	(void)PE_parse_boot_argn("mali_ao", &g_mali_ao, sizeof(g_mali_ao));
	(void)PE_parse_boot_argn("mali_fwnc", &g_mali_fwnc, sizeof(g_mali_fwnc));
	(void)PE_parse_boot_argn("mali_fwx", &g_mali_fwx, sizeof(g_mali_fwx));
	(void)PE_parse_boot_argn("mali_seq", &g_mali_seq, sizeof(g_mali_seq));
	(void)PE_parse_boot_argn("mali_eb", &g_mali_eb, sizeof(g_mali_eb));
	(void)PE_parse_boot_argn("mali_ebsh", &g_mali_ebsh, sizeof(g_mali_ebsh));
	(void)PE_parse_boot_argn("mali_eboff", &g_mali_eboff, sizeof(g_mali_eboff));
	(void)PE_parse_boot_argn("mali_eb_only", &g_mali_eb_only, sizeof(g_mali_eb_only));
	(void)PE_parse_boot_argn("mali_eb_nospm", &g_mali_eb_nospm, sizeof(g_mali_eb_nospm));
	(void)PE_parse_boot_argn("mali_gpm", &g_mali_gpm, sizeof(g_mali_gpm));
	(void)PE_parse_boot_argn("mali_delay", &g_mali_delay_ms, sizeof(g_mali_delay_ms));
	(void)PE_parse_boot_argn("mali_opp", &g_mali_opp, sizeof(g_mali_opp));
	(void)PE_parse_boot_argn("mali_top_opp", &g_mali_top_opp, sizeof(g_mali_top_opp));

	if (g_mali_lvl == 0 && g_mali_probe == 0) {
		return;
	}
	thread_t th = THREAD_NULL;
	if (kernel_thread_start(mali_probe_worker, NULL, &th) == KERN_SUCCESS) {
		thread_deallocate(th);
		hakios_say("mali_probe: worker started (mali=%u eb=%u ebsh=%u gpm=%u dly=%u)\n",
		    g_mali_lvl, g_mali_eb, g_mali_ebsh, g_mali_gpm, g_mali_delay_ms);
	} else {
		hakios_say("mali_probe: failed to start worker\n");
	}
}


/* =========================================================================
 * MT6895 CSRAM CPU DVFS 提频（移植自 ref-hakios-xaga，纯写工厂 LUT PERF_STATE，不动 PMIC）
 * 由 boot-arg cpufreq_mhz=N 控制（例如 2850；0 或未设时仅只读采样当前主频）。
 * ========================================================================= */

static inline uint32_t
mt6895_cf_rd32(vm_offset_t base, uint32_t off)
{
	uint32_t v = *(volatile uint32_t *)(base + off);
	__asm__ volatile ("dsb sy" ::: "memory");
	return v;
}

static inline void
mt6895_cf_wr32(vm_offset_t base, uint32_t off, uint32_t val)
{
	*(volatile uint32_t *)(base + off) = val;
	__asm__ volatile ("dsb sy" ::: "memory");
}

static uint32_t
mt6895_cf_pll_mhz(vm_offset_t apmixed, uint32_t con1_off)
{
	uint32_t con1 = mt6895_cf_rd32(apmixed, con1_off);
	uint32_t post = (con1 >> 24) & 7u;
	uint32_t pcw = con1 & 0x3fffffu;
	uint32_t vco = (uint32_t)((26ull * (uint64_t)pcw) >> 14);
	return (post < 8u) ? (vco >> post) : 0u;
}

void
hakios_mt6895_cpufreq_init(void)
{
	int target_mhz = 0;
	(void)PE_parse_boot_argn("cpufreq_mhz", &target_mhz, sizeof(target_mhz));

	vm_offset_t apmixed = ml_io_map(0x1000c000ULL, 0x1000u);
	vm_offset_t csram = ml_io_map(0x0011b000ULL, 0x2000u);
	if (apmixed == 0 || csram == 0) {
		printf("mt6895-cpufreq: map failed\n");
		return;
	}

	static const struct {
		uint32_t csram_off;
		uint32_t pll_con1_off;
	} doms[3] = {
		{ 0xc10u, 0x20cu }, /* dom0: A55 0..3 */
		{ 0xd30u, 0x21cu }, /* dom1: A78 4..6 */
		{ 0xe50u, 0x22cu }, /* dom2: A78 7 */
	};

	uint32_t pre[3], post[3];
	for (unsigned i = 0; i < 3; i++) {
		pre[i] = post[i] = mt6895_cf_pll_mhz(apmixed, doms[i].pll_con1_off);
	}

	uint32_t hdr0 = mt6895_cf_rd32(csram, 0xc00u);
	uint32_t hdr2 = mt6895_cf_rd32(csram, 0xc08u);
	if (hdr0 != 0x55aa55aau || hdr2 != 0x55aa55aau) {
		printf("mt6895-cpufreq: bad csram %x/%x pll=%u/%u/%u\n", hdr0, hdr2, pre[0], pre[1], pre[2]);
		return;
	}

	if (target_mhz > 0) {
		unsigned tgt = (unsigned)target_mhz;
		if (tgt < 1000u) tgt = 1000u;
		if (tgt > 2850u) tgt = 2850u;
		for (unsigned i = 0; i < 3; i++) {
			uint32_t base = doms[i].csram_off;
			uint32_t orig_en = mt6895_cf_rd32(csram, base + 0x84u);
			uint32_t orig_perf = mt6895_cf_rd32(csram, base + 0x88u);
			uint32_t orig_hw = mt6895_cf_rd32(csram, base + 0x8cu);
			if (orig_hw == 0u) continue;
			unsigned best_row = 32u;
			for (unsigned row = 0; row < 32u; row++) {
				uint32_t entry = mt6895_cf_rd32(csram, base + row * 4u);
				uint32_t mhz = entry & 0xfffu;
				if (entry == 0u || mhz == 0u) break;
				if (mhz <= tgt) {
					best_row = row;
					break;
				}
			}
			if (best_row >= 32u) continue;
			if ((orig_en & 1u) == 0u) {
				mt6895_cf_wr32(csram, base + 0x84u, 1u);
				delay(2000u);
			}
			if (orig_perf == best_row) {
				mt6895_cf_wr32(csram, base + 0x88u, (best_row == 0u) ? 5u : 0u);
				delay(5000u);
			}
			mt6895_cf_wr32(csram, base + 0x88u, best_row);
			delay(10000u);
			post[i] = mt6895_cf_pll_mhz(apmixed, doms[i].pll_con1_off);
		}
	}
	printf("mt6895-cpufreq: tgt=%d LL=%u->%u BL=%u->%u B=%u->%u MHz\n",
	    target_mhz, pre[0], post[0], pre[1], post[1], pre[2], post[2]);
}


/* =========================================================================
 * MT6895 DVFSRC LPDDR5 内存带宽提频（移植自 ref-hakios-xaga，纯走 TF-A 官方 SMC + SW_REQ）
 * boot-arg: dvfsrc=0(关闭), 1(只读查表), 2(INIT + SW_REQ[15:12]=dvfsrc_dram，默认 7=6400MHz)
 * ========================================================================= */
static void
mt6895_dvfsrc_smc(uint64_t sub, uint64_t a2, uint64_t a3, uint64_t *r0, uint64_t *r1)
{
	register uint64_t x0 __asm__("x0") = 0xc2000506ull; /* MTK_SIP_VCOREFS_CONTROL */
	register uint64_t x1 __asm__("x1") = sub;
	register uint64_t x2 __asm__("x2") = a2;
	register uint64_t x3 __asm__("x3") = a3;
	register uint64_t x4 __asm__("x4") = 0;
	register uint64_t x5 __asm__("x5") = 0;
	register uint64_t x6 __asm__("x6") = 0;
	register uint64_t x7 __asm__("x7") = 0;

	__asm__ volatile ("smc #0"
	    : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3),
	      "+r" (x4), "+r" (x5), "+r" (x6), "+r" (x7)
	    :
	    : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
	if (r0 != NULL) *r0 = x0;
	if (r1 != NULL) *r1 = x1;
}

void
hakios_mt6895_dvfsrc_init(void)
{
	int mode = 0;
	int target_dram = 7;
	(void)PE_parse_boot_argn("dvfsrc", &mode, sizeof(mode));
	(void)PE_parse_boot_argn("dvfsrc_dram", &target_dram, sizeof(target_dram));
	if (mode <= 0) {
		return;
	}
	if (target_dram < 0) target_dram = 0;
	if (target_dram > 7) target_dram = 7;

	uint32_t dram_khz[9] = { 0 };
	uint64_t r0 = 0, r1 = 0;
	for (unsigned i = 0; i < 9u; i++) {
		mt6895_dvfsrc_smc(5ull, i, 0, &r0, &r1); /* GET_DRAM_FREQ */
		if (r0 == 0 && r1 <= 0xffffffffull) {
			dram_khz[i] = (uint32_t)r1;
		}
	}

	vm_offset_t dvf = ml_io_map(0x1c00f000ULL, 0x1000u);
	if (dvf == 0) {
		printf("mt6895-dvfsrc: map failed\n");
		return;
	}
	uint32_t b_basic = mt6895_cf_rd32(dvf, 0x000u);
	uint32_t b_req   = mt6895_cf_rd32(dvf, 0x018u);
	uint32_t b_lvl   = mt6895_cf_rd32(dvf, 0x5f0u);

	if (mode == 1) {
		printf("mt6895-dvfsrc: ro basic=%x req=%x lvl=%x d0=%u d6=%u d7=%u\n",
		    b_basic, b_req, b_lvl, dram_khz[0], dram_khz[6], dram_khz[7]);
		return;
	}
	if (dram_khz[target_dram] == 0u) {
		printf("mt6895-dvfsrc: refuse gear=%d freq=0\n", target_dram);
		return;
	}

	uint64_t init_r0 = 0, init_r1 = 0;
	mt6895_dvfsrc_smc(0ull, 0, 0, &init_r0, &init_r1); /* MTK_SIP_DVFSRC_INIT */
	if (init_r0 != 0) {
		printf("mt6895-dvfsrc: init fail r0=%lld\n", (long long)init_r0);
		return;
	}

	uint32_t init_req = mt6895_cf_rd32(dvf, 0x018u);
	uint32_t new_req = (init_req & ~0xf000u) | (((uint32_t)target_dram & 0xfu) << 12);
	mt6895_cf_wr32(dvf, 0x018u, new_req);

	/* 按 xaga 实机验证：target_dram >= 7 时保留 BL31 INIT 设定的 OPP 26 (6400MHz) boot lock，
	 * 仅在 target_dram < 7 时发 START，避免回返 Android 时掉至 800MHz */
	if (target_dram < 7) {
		mt6895_dvfsrc_smc(1ull, 0, 0, &r0, &r1); /* MTK_SIP_DVFSRC_START */
	}

	delay(10u);
	uint32_t a_lvl = 0;
	for (unsigned i = 0; i < 200u; i++) {
		a_lvl = mt6895_cf_rd32(dvf, 0x5f0u);
		if (((a_lvl >> 16) & 1u) == 0u) break;
		delay(50u);
	}
	uint32_t a_basic = mt6895_cf_rd32(dvf, 0x000u);
	uint32_t raw_opp = a_lvl & 0x3fu;
	int dec_opp = (raw_opp < 27u) ? (int)(26u - raw_opp) : -1;
	printf("mt6895-dvfsrc: g=%d(%uMHz) basic=%x->%x lvl=%x->%x opp=%d\n",
	    target_dram, dram_khz[target_dram] / 1000u, b_basic, a_basic, b_lvl, a_lvl, dec_opp);
}
