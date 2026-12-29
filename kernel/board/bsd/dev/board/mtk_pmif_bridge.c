#include <stddef.h>
/*
 * 桥接 ref-hakios-xaga 的 <sys/hakios.pmif.h> 接口到 rubens 已验证的加锁 SPMI/PMIF 封装 (mtk_fts.c)。
 */
#include <sys/hakios.pmif.h>

extern int hakios_mtk_pmif_read8(uint8_t sid, uint16_t addr, uint8_t *out);
extern int hakios_mtk_pmif_write8(uint8_t sid, uint16_t addr, uint8_t val);

static uint32_t g_pmif_last_before;
static uint32_t g_pmif_last_after;

pmif_status_t
pmif_init(void)
{
	return PMIF_OK;
}

pmif_status_t
pmif_read8(uint32_t sid, uint32_t addr, uint8_t *out)
{
	pmif_status_t adm = pmif_hdr_admit(sid, addr, false);
	if (adm != PMIF_OK) {
		return adm;
	}
	if (out == NULL) {
		return PMIF_E_ARG;
	}
	int rc = hakios_mtk_pmif_read8((uint8_t)sid, (uint16_t)addr, out);
	return rc == 0 ? PMIF_OK : PMIF_E_TIMEOUT;
}

pmif_status_t
pmif_write8(uint32_t sid, uint32_t addr, uint32_t value)
{
	pmif_status_t adm = pmif_hdr_admit(sid, addr, true);
	if (adm != PMIF_OK) {
		return adm;
	}
	if (value > 0xffu) {
		return PMIF_E_ARG;
	}
	int rc = hakios_mtk_pmif_write8((uint8_t)sid, (uint16_t)addr, (uint8_t)value);
	return rc == 0 ? PMIF_OK : PMIF_E_TIMEOUT;
}

pmif_status_t
pmif_recover(void)
{
	return PMIF_OK;
}

void
pmif_last_sta(uint32_t *before, uint32_t *after)
{
	if (before != NULL) {
		*before = g_pmif_last_before;
	}
	if (after != NULL) {
		*after = g_pmif_last_after;
	}
}

const char *
pmif_status_name(pmif_status_t status)
{
	switch (status) {
	case PMIF_OK: return "ok";
	case PMIF_E_SID: return "bad-sid";
	case PMIF_E_OFFSET: return "bad-offset";
	case PMIF_E_REG: return "bad-reg";
	case PMIF_E_CMD: return "bad-cmd";
	case PMIF_E_ARG: return "bad-arg";
	case PMIF_E_BUSY: return "busy";
	case PMIF_E_NAK: return "nak";
	case PMIF_E_TIMEOUT: return "timeout";
	case PMIF_E_STUCK: return "stuck";
	case PMIF_E_ACK: return "ack";
	case PMIF_E_DEAD: return "dead";
	default: return "unknown";
	}
}
