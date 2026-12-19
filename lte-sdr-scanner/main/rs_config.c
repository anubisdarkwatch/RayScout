/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "rs_config.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "esp_attr.h"
#include "nvs.h"
#include "nvs_flash.h"

#define RS_RTC_MAGIC 0x52534C54U /* "RSLT" */

rs_config_t g_rs_cfg;
static RTC_NOINIT_ATTR rs_rtc_state_t s_rtc_buf;

static uint32_t crc32_simple(const uint8_t *p, size_t n)
{
	uint32_t c = 0xFFFFFFFFU;
	for (size_t i = 0; i < n; i++) {
		c ^= p[i];
		for (int b = 0; b < 8; b++) c = (c >> 1) ^ (0xEDB88320U & (-(int32_t)(c & 1U)));
	}
	return ~c;
}

static void init_defaults(void)
{
	memset(&g_rs_cfg, 0, sizeof(g_rs_cfg));
	strlcpy(g_rs_cfg.ap_pass, RS_DEFAULT_SETUP_AP_PASS, sizeof(g_rs_cfg.ap_pass));
	strlcpy(g_rs_cfg.hub_url, RS_DEFAULT_HUB_URL, sizeof(g_rs_cfg.hub_url));
#if CONFIG_RAYSCOUT_BOARD_TDECK
	strlcpy(g_rs_cfg.node_id, "tdeck-lte-sdr", sizeof(g_rs_cfg.node_id));
#else
	strlcpy(g_rs_cfg.node_id, "xiao-lte-sdr", sizeof(g_rs_cfg.node_id));
#endif
	g_rs_cfg.preset = RS_PRESET_US;
	g_rs_cfg.hub_enabled = false;
}

void rs_config_load(void)
{
	init_defaults();
	esp_err_t err = nvs_flash_init();
	if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
		nvs_flash_erase();
		nvs_flash_init();
	}
	nvs_handle_t h;
	if (nvs_open("rs_lte", NVS_READONLY, &h) != ESP_OK) return;

	size_t len = sizeof(g_rs_cfg.ssid);
	(void)nvs_get_str(h, "ssid", g_rs_cfg.ssid, &len);
	len = sizeof(g_rs_cfg.pass);
	(void)nvs_get_str(h, "pass", g_rs_cfg.pass, &len);
	len = sizeof(g_rs_cfg.ap_pass);
	if (nvs_get_str(h, "ap_pass", g_rs_cfg.ap_pass, &len) != ESP_OK || strlen(g_rs_cfg.ap_pass) < 8)
		strlcpy(g_rs_cfg.ap_pass, RS_DEFAULT_SETUP_AP_PASS, sizeof(g_rs_cfg.ap_pass));
	len = sizeof(g_rs_cfg.hub_url);
	(void)nvs_get_str(h, "hub_url", g_rs_cfg.hub_url, &len);
	len = sizeof(g_rs_cfg.node_id);
	(void)nvs_get_str(h, "node_id", g_rs_cfg.node_id, &len);

	uint8_t v = 0;
	if (nvs_get_u8(h, "preset", &v) == ESP_OK && v <= RS_PRESET_ALL) g_rs_cfg.preset = v;
	if (nvs_get_u8(h, "hub_en", &v) == ESP_OK) g_rs_cfg.hub_enabled = (v != 0);
	nvs_close(h);

#if CONFIG_RAYSCOUT_BOARD_TDECK
	/* Dual-Boot convenience: if rs_lte has no Wi-Fi yet, inherit saved Orbic credentials from RayScout OS (rs_tdeck). */
	if (g_rs_cfg.ssid[0] == '\0') {
		nvs_handle_t th;
		if (nvs_open("rs_tdeck", NVS_READONLY, &th) == ESP_OK) {
			size_t sl = sizeof(g_rs_cfg.ssid);
			if (nvs_get_str(th, "ssid", g_rs_cfg.ssid, &sl) == ESP_OK &&
			    strcmp(g_rs_cfg.ssid, "Orbic-Speed-4G") == 0) {
				g_rs_cfg.ssid[0] = '\0';
			}
			if (g_rs_cfg.ssid[0] != '\0') {
				size_t pl = sizeof(g_rs_cfg.pass);
				(void)nvs_get_str(th, "pass", g_rs_cfg.pass, &pl);
				char base[96] = "";
				size_t hl = sizeof(base);
				if (nvs_get_str(th, "hub", base, &hl) == ESP_OK && base[0] != '\0') {
					snprintf(g_rs_cfg.hub_url, sizeof(g_rs_cfg.hub_url), "%.95s/api/v1/ingest", base);
				}
			}
			nvs_close(th);
		}
	}
#endif
}

void rs_config_save(void)
{
	nvs_handle_t h;
	if (nvs_open("rs_lte", NVS_READWRITE, &h) != ESP_OK) return;
	(void)nvs_set_str(h, "ssid", g_rs_cfg.ssid);
	(void)nvs_set_str(h, "pass", g_rs_cfg.pass);
	if (strlen(g_rs_cfg.ap_pass) >= 8) (void)nvs_set_str(h, "ap_pass", g_rs_cfg.ap_pass);
	(void)nvs_set_str(h, "hub_url", g_rs_cfg.hub_url);
	(void)nvs_set_str(h, "node_id", g_rs_cfg.node_id);
	(void)nvs_set_u8(h, "preset", g_rs_cfg.preset);
	(void)nvs_set_u8(h, "hub_en", g_rs_cfg.hub_enabled ? 1 : 0);
	(void)nvs_commit(h);
	nvs_close(h);
}

bool rs_config_has_wifi(void)
{
	return g_rs_cfg.ssid[0] != '\0' && strcmp(g_rs_cfg.ssid, "Orbic-Speed-4G") != 0;
}

bool rs_config_has_saved_pass(void)
{
	return g_rs_cfg.pass[0] != '\0';
}

bool rs_rtc_load(rs_rtc_state_t *out)
{
	if (s_rtc_buf.magic != RS_RTC_MAGIC || s_rtc_buf.ncells > SCAN_CELLS_MAX) return false;
	uint32_t want = crc32_simple((const uint8_t *)&s_rtc_buf, offsetof(rs_rtc_state_t, crc));
	if (want != s_rtc_buf.crc) return false;
	*out = s_rtc_buf;
	return true;
}

void rs_rtc_save(const rs_rtc_state_t *st)
{
	rs_rtc_state_t tmp = *st;
	tmp.magic = RS_RTC_MAGIC;
	if (tmp.ncells > SCAN_CELLS_MAX) tmp.ncells = SCAN_CELLS_MAX;
	tmp.crc = crc32_simple((const uint8_t *)&tmp, offsetof(rs_rtc_state_t, crc));
	s_rtc_buf = tmp;
}

void rs_rtc_clear(void)
{
	memset(&s_rtc_buf, 0, sizeof(s_rtc_buf));
}

void rs_cell_to_wire(const struct cell *in, rs_cell_wire_t *out)
{
	memset(out, 0, sizeof(*out));
	out->khz = in->khz;
	out->pci = (int16_t)in->pci;
	out->band = (uint8_t)((in->sib1 && in->si.band < 64) ? in->si.band : in->band);
	out->nprb = (uint8_t)in->nprb;
	out->ports = (uint8_t)in->ports;
	out->flags = (in->sib1 ? 1U : 0U) | (in->sib1 && in->si.barred ? 2U : 0U) |
		     (in->layout >= CS_TDD_NORMAL ? 4U : 0U);
	out->sig_x10 = (int16_t)lroundf(in->signal_db * 10.0f);
	out->snr_x10 = (int16_t)lroundf(in->snr_db * 10.0f);
	out->cfo_hz = (int32_t)lroundf(in->cfo_hz);
	if (in->sib1) {
		if (in->si.nplmn > 0) {
			out->mcc = (uint16_t)in->si.plmn[0].mcc;
			out->mnc = (uint16_t)in->si.plmn[0].mnc;
			out->mnc_digits = (uint8_t)in->si.plmn[0].mnc_digits;
		}
		out->tac = (uint16_t)in->si.tac;
		out->cell_id = in->si.cell_id;
	}
}

const char *rs_preset_name(uint8_t preset)
{
	switch (preset) {
	case RS_PRESET_US:  return "US Mid-Band";
	case RS_PRESET_EU:  return "EU B1/B3/B7";
	default:            return "All FDD";
	}
}

int rs_preset_ranges(uint8_t preset, int32_t out_ranges[5][2])
{
	if (preset == RS_PRESET_US) {
		/* US FDD mid-band: B2/B25 (1930-1995), B4/B66 (2110-2180), B30 (2350-2360) */
		out_ranges[0][0] = 1930000; out_ranges[0][1] = 1995000;
		out_ranges[1][0] = 2110000; out_ranges[1][1] = 2180000;
		out_ranges[2][0] = 2350000; out_ranges[2][1] = 2360000;
		return 3;
	}
	if (preset == RS_PRESET_EU) {
		/* EU / Global: B3 (1840-1880), B1 (2110-2170), B7 (2620-2690) */
		out_ranges[0][0] = 1840000; out_ranges[0][1] = 1880000;
		out_ranges[1][0] = 2110000; out_ranges[1][1] = 2170000;
		out_ranges[2][0] = 2620000; out_ranges[2][1] = 2690000;
		return 3;
	}
	/* All reachable FDD blocks */
	out_ranges[0][0] = 1840000; out_ranges[0][1] = 1880000;
	out_ranges[1][0] = 1930000; out_ranges[1][1] = 2020000;
	out_ranges[2][0] = 2110000; out_ranges[2][1] = 2200000;
	out_ranges[3][0] = 2350000; out_ranges[3][1] = 2360000;
	out_ranges[4][0] = 2620000; out_ranges[4][1] = 2690000;
	return 5;
}

const char *rs_carrier_name(uint16_t mcc, uint16_t mnc)
{
	if (mcc == 1 || mcc == 999) return "TEST/ROGUE";
	if (mcc == 310 || mcc == 311 || mcc == 312 || mcc == 313) {
		if (mcc == 311 && mnc == 480) return "Verizon";
		if (mcc == 310 && (mnc == 410 || mnc == 150 || mnc == 170 || mnc == 380)) return "AT&T";
		if (mcc == 313 && mnc == 100) return "FirstNet";
		if (mcc == 310 && (mnc == 260 || mnc == 120 || mnc == 200 || mnc == 210 || mnc == 220 || mnc == 230 || mnc == 240 || mnc == 250 || mnc == 660)) return "T-Mobile";
		if (mcc == 311 && mnc == 490) return "T-Mobile";
		if (mcc == 313 && mnc == 340) return "Dish 5G";
		if (mcc == 311 && mnc == 580) return "UScellular";
		return "US LTE";
	}
	if (mcc == 302) {
		if (mnc == 220 || mnc == 221) return "Telus";
		if (mnc == 610) return "Bell";
		if (mnc == 720) return "Rogers";
		return "CA LTE";
	}
	if (mcc == 234) return "UK LTE";
	if (mcc == 262) return "DE LTE";
	if (mcc == 208) return "FR LTE";
	return "LTE";
}

int rs_cell_anomaly(const rs_cell_wire_t *c)
{
	if (!(c->flags & 1U)) return RS_ANOM_NONE;
	if (c->mcc == 1 || c->mcc == 999) return RS_ANOM_ROGUE;
	if (c->flags & 2U) return RS_ANOM_BARRED;
	return RS_ANOM_NONE;
}

int rs_raw_cell_anomaly(const struct cell *c)
{
	if (!c->sib1) return RS_ANOM_NONE;
	for (int i = 0; i < c->si.nplmn; i++) {
		if (c->si.plmn[i].mcc == 1 || c->si.plmn[i].mcc == 999) return RS_ANOM_ROGUE;
	}
	if (c->si.barred) return RS_ANOM_BARRED;
	return RS_ANOM_NONE;
}
