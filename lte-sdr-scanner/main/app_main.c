/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* RayScout Passive LTE SDR Scanner — built on Jonathan Muller's NoModem (receive-only engine).
 *
 * Dual-phase architecture (zero RF conflict between Wi-Fi and raw I/Q LTE SDR):
 *   Phase 1 (Setup / Upload): Runs BEFORE esp_sdr_init() using stock ESP-IDF Wi-Fi + WPA2 Setup Portal
 *                             or Orbic Hub HTTP POST (/api/v1/ingest), then soft-reboots (~150 ms).
 *   Phase 2 (Passive LTE SDR): Never touches Wi-Fi; runs pure receive-only NoModem esp_sdr + cell_scan
 *                              with live XIAO SSD1306 OLED / T-Deck 320x240 IPS HUD + USB CLI.
 */
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_idf_version.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <esp_sdr/esp_sdr.h>

#include "board_xtal.h"
#include "rs_config.h"
#include "rs_display.h"
#include "rs_wifi_portal.h"
#include "scan.h"
#include "sdr_os.h"

#define SCAN_CORE 1
#define P sdr_console_printf

static const char build_stamp[] = LTE_BUILD_STAMP;
static struct cell g_cells[SCAN_CELLS_MAX];
static int g_n = 0;
static int g_sel = 0;
static bool g_stored = false;
static int32_t g_xtal_ppb = 0;
static rs_rtc_state_t g_rtc;
static char g_hub_badge[20] = "";
static int g_pending_key = RS_KEY_NONE;

static int32_t mhz_to_khz(const char *s) { return (int32_t)lroundf(strtof(s, NULL) * 10.0f) * 100; }

static void update_hub_badge(void)
{
	if (!g_rs_cfg.hub_enabled) {
		g_hub_badge[0] = '\0';
	} else if (g_rtc.last_upload_code == 200) {
		snprintf(g_hub_badge, sizeof(g_hub_badge), "OK#%lu", (unsigned long)g_rtc.sweep_count);
	} else if (g_rtc.last_upload_code != 0) {
		snprintf(g_hub_badge, sizeof(g_hub_badge), "ERR");
	} else {
		snprintf(g_hub_badge, sizeof(g_hub_badge), "WAIT");
	}
}

static void return_to_rayscout_os(void)
{
	const esp_partition_t *running = esp_ota_get_running_partition();
	const esp_partition_t *ota0 = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
	uint8_t magic = 0;
	if (!ota0 || ota0 == running || esp_partition_read(ota0, 0, &magic, 1) != ESP_OK || magic != 0xE9) {
		P("[RayScout] Dual-boot RayScout OS slot (ota_0) not present on this image.\n");
		return;
	}
	P("[RayScout] Switching boot partition back to RayScout OS Cyberdeck (ota_0)...\n");
	rs_ui_status("RAYSCOUT OS", "Returning to RayScout OS Cyberdeck...", "BLE + LoRa + GPS + EFF Rayhunter HUD", "");
	vTaskDelay(pdMS_TO_TICKS(350));
	if (esp_ota_set_boot_partition(ota0) == ESP_OK) {
		esp_restart();
	}
}

static void reboot_into_phase(uint32_t phase, bool save_cells)
{
	g_rtc.phase = phase;
	if (save_cells) {
		int cnt = g_n > SCAN_CELLS_MAX ? SCAN_CELLS_MAX : (g_n < 0 ? 0 : g_n);
		g_rtc.ncells = (uint32_t)cnt;
		for (int i = 0; i < cnt; i++) rs_cell_to_wire(&g_cells[i], &g_rtc.cells[i]);
	}
	rs_rtc_save(&g_rtc);
	vTaskDelay(pdMS_TO_TICKS(80));
	esp_restart();
}

static void calibrate(void)
{
	enum { tolerance_ppb = 1000 };
	int32_t ppb, stored;
	int which;
	if (scan_xtal_measure(g_cells, g_n, &ppb, &which) != 0) return;
	if (labs(ppb) > SCAN_XTAL_MAX_PPB) {
		P("crystal: %ld ppb is beyond +-%d ppm: not used\n", (long)ppb, SCAN_XTAL_MAX_PPB / 1000);
		return;
	}
	const bool have = board_xtal_load(&stored) == 0;
	const bool store = !have || labs(stored - ppb) > tolerance_ppb;
	P("crystal: %ld ppb (cell at %ld.%ld MHz, PCI %d)", (long)ppb, (long)(g_cells[which].khz / 1000),
	  (long)(g_cells[which].khz % 1000 / 100), g_cells[which].pci);
	if (!store) {
		P(", stored %ld ppb is within %d ppb: kept\n", (long)stored, tolerance_ppb);
		ppb = stored;
	} else {
		g_stored = board_xtal_store(ppb) == 0;
		P("%s\n", g_stored ? ", stored" : ", NOT stored (NVS error)");
	}
	g_xtal_ppb = ppb;
	(void)esp_sdr_set_freq_corr_ppb(ppb);
}

static bool on_scan_progress(int32_t khz, int point_idx, int total_points, const struct cell *cells, int ncells)
{
	int pct = (total_points > 0) ? (point_idx * 100 / total_points) : 0;
	if (pct > 100) pct = 100;
	rs_hw_led(((point_idx / 10) & 1) == 0);
	rs_ui_scan_view(khz, pct, khz > 0, cells, ncells, g_sel, g_xtal_ppb, g_stored, g_hub_badge);

	int k = rs_hw_poll_key();
	if (k == RS_KEY_BACK || k == RS_KEY_SETUP || k == RS_KEY_BAND || k == RS_KEY_LOCK || k == RS_KEY_RAYSCOUT) {
		g_pending_key = k;
		return false;
	}
	if (k == RS_KEY_UP && g_sel > 0) g_sel--;
	if (k == RS_KEY_DOWN && g_sel + 1 < ncells) g_sel++;
	/* Also let Ctrl-C on USB serial interrupt a long sweep */
	int ch = sdr_console_getc();
	if (ch == 3) return false;
	return true;
}

static bool on_lock_tick(int32_t khz, bool found, int pci, float signal_db, float snr_db, float cfo_hz, bool image)
{
	rs_hw_led(found && !image);
	rs_ui_lock_view(khz, found, pci, signal_db, snr_db, cfo_hz, image);
	int k = rs_hw_poll_key();
	if (k != RS_KEY_NONE) return false;
	return true;
}

static void run_preset_sweep(void)
{
	int32_t ranges[5][2];
	int nranges = rs_preset_ranges(g_rs_cfg.preset, ranges);
	P("[RayScout] Starting passive LTE sweep (%s, %d ranges)...\n", rs_preset_name(g_rs_cfg.preset), nranges);
	g_n = scan_run((const int32_t (*)[2])ranges, nranges, g_stored ? 3 : CS_SHIFTS_WIDE, g_cells, SCAN_CELLS_MAX);
	if (g_sel >= g_n) g_sel = g_n > 0 ? g_n - 1 : 0;
	scan_print(g_cells, g_n);
	calibrate();
	g_rtc.sweep_count++;

	/* Check for rogue/barred anomalies -> quick LED alert + Serial banner */
	int rogues = 0, barred = 0;
	for (int i = 0; i < g_n; i++) {
		int a = rs_raw_cell_anomaly(&g_cells[i]);
		if (a == RS_ANOM_ROGUE) rogues++;
		else if (a == RS_ANOM_BARRED) barred++;
	}
	if (rogues > 0) P("[ALERT] HIGH: %d rogue/test PLMN LTE cell(s) detected!\n", rogues);
	if (barred > 0) P("[ALERT] WARN: %d barred LTE cell(s) detected!\n", barred);
	rs_hw_led(rogues > 0);
	rs_ui_scan_view(0, 100, false, g_cells, g_n, g_sel, g_xtal_ppb, g_stored, g_hub_badge);
}

static void cmd_scan(char **w, int n)
{
	int32_t r[5][2];
	int count = 0;
	if (n == 3) {
		r[0][0] = mhz_to_khz(w[1]);
		r[0][1] = mhz_to_khz(w[2]);
		count = 1;
	} else if (n == 2) {
		const int band = atoi(w[1]);
		r[0][0] = r[0][1] = 0;
		for (int32_t k = 1840000; k <= 2780000; k += 100)
			if (scan_band(k) == band) {
				if (!r[0][0]) r[0][0] = k;
				r[0][1] = k;
			}
		if (!r[0][0]) {
			P("scan: band %d is not an FDD band this radio reaches\n", band);
			return;
		}
		count = 1;
	} else {
		count = rs_preset_ranges(g_rs_cfg.preset, r);
	}
	g_n = scan_run((const int32_t (*)[2])r, count, g_stored ? 3 : CS_SHIFTS_WIDE, g_cells, SCAN_CELLS_MAX);
	if (g_sel >= g_n) g_sel = 0;
	scan_print(g_cells, g_n);
	calibrate();
	rs_ui_scan_view(0, 100, false, g_cells, g_n, g_sel, g_xtal_ppb, g_stored, g_hub_badge);
}

static void cmd_xtal(char **w, int n)
{
	int32_t ppb;
	if (n == 2 && !strcmp(w[1], "clear")) {
		g_stored = false;
		g_xtal_ppb = 0;
		P("xtal: %s\n", board_xtal_clear() == 0 ? "cleared" : "clear failed");
	} else if (board_xtal_load(&ppb) == 0) {
		P("xtal: %ld ppb (stored)\n", (long)ppb);
	} else {
		P("xtal: nothing stored yet\n");
	}
}

static void run_cli_cmd(char *line)
{
	char *w[8];
	int n = 0;
	for (char *p = line; *p && n < 8; ) {
		while (*p && isspace((unsigned char)*p)) p++;
		if (!*p) break;
		w[n++] = p;
		while (*p && !isspace((unsigned char)*p)) p++;
		if (*p) *p++ = '\0';
	}
	if (n == 0) return;

	if (!strcmp(w[0], "scan") && n <= 3) cmd_scan(w, n);
	else if (!strcmp(w[0], "lock") && (n == 2 || n == 3)) {
		scan_lock(mhz_to_khz(w[1]), n == 3 ? atoi(w[2]) : -1, g_stored ? 3 : CS_SHIFTS_WIDE);
		rs_ui_scan_view(0, 100, false, g_cells, g_n, g_sel, g_xtal_ppb, g_stored, g_hub_badge);
	}
	else if (!strcmp(w[0], "xtal")) cmd_xtal(w, n);
	else if (!strcmp(w[0], "selftest")) scan_selftest();
	else if (!strcmp(w[0], "diag") && n == 2) {
		const int32_t k = mhz_to_khz(w[1]), r[1][2] = {{k, k}};
		scan_diag = 1;
		P("diag: ppb %ld\n", (long)esp_sdr_get_freq_corr_ppb());
		g_n = scan_run(r, 1, CS_SHIFTS_WIDE, g_cells, SCAN_CELLS_MAX);
		scan_diag = 0;
		scan_print(g_cells, g_n);
	}
	else if (!strcmp(w[0], "gain") && n == 2) P("gain %s: %d\n", w[1], esp_sdr_rx_set_gain(atoi(w[1])));
	else if (!strcmp(w[0], "ppb") && n == 2) P("ppb %s: %d\n", w[1], esp_sdr_set_freq_corr_ppb(atoi(w[1])));
	else if (!strcmp(w[0], "preset") && n == 2) {
		if (!strcmp(w[1], "us")) g_rs_cfg.preset = RS_PRESET_US;
		else if (!strcmp(w[1], "eu")) g_rs_cfg.preset = RS_PRESET_EU;
		else g_rs_cfg.preset = RS_PRESET_ALL;
		rs_config_save();
		P("preset: %s (saved)\n", rs_preset_name(g_rs_cfg.preset));
		rs_ui_scan_view(0, 100, false, g_cells, g_n, g_sel, g_xtal_ppb, g_stored, g_hub_badge);
	}
	else if (!strcmp(w[0], "mode") && n == 2) {
		g_rs_cfg.hub_enabled = (!strcmp(w[1], "hub"));
		rs_config_save();
		update_hub_badge();
		P("mode: %s (saved)\n", g_rs_cfg.hub_enabled ? "Orbic Hub Feed" : "Standalone Solo");
		rs_ui_scan_view(0, 100, false, g_cells, g_n, g_sel, g_xtal_ppb, g_stored, g_hub_badge);
	}
	else if (!strcmp(w[0], "setup")) {
		P("Rebooting into WPA2 Setup Portal...\n");
		reboot_into_phase(RS_PHASE_SETUP, false);
	}
	else if (!strcmp(w[0], "rayscout")) {
		return_to_rayscout_os();
	}
	else if (!strcmp(w[0], "upload")) {
		if (!rs_config_has_wifi()) P("upload: no Orbic Wi-Fi configured (run 'setup' first)\n");
		else if (g_n <= 0) P("upload: no cells scanned yet\n");
		else { P("Rebooting to upload %d cells to Orbic Hub...\n", g_n); reboot_into_phase(RS_PHASE_UPLOAD, true); }
	}
	else if (!strcmp(w[0], "status")) {
		P("RayScout LTE SDR %s | preset=%s | mode=%s | ssid=%s | cells=%d | xtal=%ldppb | sweeps=%lu | last_http=%ld\n",
		  build_stamp, rs_preset_name(g_rs_cfg.preset), g_rs_cfg.hub_enabled ? "hub" : "solo",
		  g_rs_cfg.ssid[0] ? g_rs_cfg.ssid : "(none)", g_n, (long)g_xtal_ppb,
		  (unsigned long)g_rtc.sweep_count, (long)g_rtc.last_upload_code);
	}
	else if (!strcmp(w[0], "heap")) {
		P("heap int_free=%u int_min=%u stack_unused=%u\n",
		  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
		  (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
		  (unsigned)uxTaskGetStackHighWaterMark(NULL));
	}
	else if (!strcmp(w[0], "version")) {
		P("version: %s\n", build_stamp);
	}
	else {
		P("Commands: scan [band|from to], lock <MHz> [PCI], xtal [clear], selftest, diag <MHz>, "
		  "preset <us|eu|all>, mode <solo|hub>, upload, setup, status, heap\n");
	}
}

static void handle_hw_key(int k)
{
	if (k == RS_KEY_NONE) return;
	if (k == RS_KEY_UP && g_n > 0) {
		g_sel = (g_sel > 0) ? g_sel - 1 : g_n - 1;
		rs_ui_scan_view(0, 100, false, g_cells, g_n, g_sel, g_xtal_ppb, g_stored, g_hub_badge);
	} else if (k == RS_KEY_DOWN && g_n > 0) {
		g_sel = (g_sel + 1) % g_n;
		rs_ui_scan_view(0, 100, false, g_cells, g_n, g_sel, g_xtal_ppb, g_stored, g_hub_badge);
	} else if (k == RS_KEY_SELECT) {
#if CONFIG_RAYSCOUT_BOARD_XIAO
		if (g_n > 1) {
			g_sel = (g_sel + 1) % g_n;
			rs_ui_scan_view(0, 100, false, g_cells, g_n, g_sel, g_xtal_ppb, g_stored, g_hub_badge);
		} else {
			run_preset_sweep();
		}
#else
		if (g_n > 0 && g_sel < g_n) {
			scan_lock(g_cells[g_sel].khz, g_cells[g_sel].pci, g_stored ? 3 : CS_SHIFTS_WIDE);
			rs_ui_scan_view(0, 100, false, g_cells, g_n, g_sel, g_xtal_ppb, g_stored, g_hub_badge);
		} else {
			run_preset_sweep();
		}
#endif
	} else if (k == RS_KEY_LOCK && g_n > 0 && g_sel < g_n) {
		scan_lock(g_cells[g_sel].khz, g_cells[g_sel].pci, g_stored ? 3 : CS_SHIFTS_WIDE);
		rs_ui_scan_view(0, 100, false, g_cells, g_n, g_sel, g_xtal_ppb, g_stored, g_hub_badge);
	} else if (k == RS_KEY_SCAN) {
		run_preset_sweep();
	} else if (k == RS_KEY_BAND) {
		g_rs_cfg.preset = (uint8_t)((g_rs_cfg.preset + 1) % 3);
		rs_config_save();
		P("preset: %s\n", rs_preset_name(g_rs_cfg.preset));
		rs_ui_scan_view(0, 100, false, g_cells, g_n, g_sel, g_xtal_ppb, g_stored, g_hub_badge);
	} else if (k == RS_KEY_MODE) {
		g_rs_cfg.hub_enabled = !g_rs_cfg.hub_enabled;
		rs_config_save();
		update_hub_badge();
		P("mode: %s\n", g_rs_cfg.hub_enabled ? "Orbic Hub Feed" : "Standalone Solo");
		rs_ui_scan_view(0, 100, false, g_cells, g_n, g_sel, g_xtal_ppb, g_stored, g_hub_badge);
	} else if (k == RS_KEY_UPLOAD && rs_config_has_wifi() && g_n > 0) {
		reboot_into_phase(RS_PHASE_UPLOAD, true);
	} else if (k == RS_KEY_SETUP) {
		reboot_into_phase(RS_PHASE_SETUP, false);
	} else if (k == RS_KEY_RAYSCOUT) {
		return_to_rayscout_os();
	}
}

static void scan_task(void *arg)
{
	(void)arg;
	/* Yield briefly so app_main()'s task stack is reclaimed before allocating 64 KB FFT buffers. */
	vTaskDelay(pdMS_TO_TICKS(60));
	P("RayScout LTE SDR %s | idf %s | reset=%d | heap_free=%u largest=%u (receive-only NoModem engine)\n",
	  build_stamp, IDF_VER, (int)esp_reset_reason(),
	  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
	  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
	g_stored = board_xtal_load(&g_xtal_ppb) == 0;

	const char *fail_step = NULL;
	int rc = esp_sdr_set_freq_corr_ppb(g_xtal_ppb);
	if (rc != 0) fail_step = "freq_corr";
	if (rc == 0) {
		rc = scan_init();
		if (rc != 0) fail_step = "scan_init (heap)";
	}
	if (rc == 0) {
		rc = esp_sdr_init();
		if (rc != 0) fail_step = "esp_sdr_init";
	}
	if (rc == 0) {
		rc = esp_sdr_rx_set_lpf(0);
		if (rc != 0) fail_step = "set_lpf";
	}
	if (rc == 0) {
		int grc = esp_sdr_rx_set_gain(40);
		if (grc != 0) {
			P("lte_sdr: fixed gain 40 unsupported (%d), falling back to AUTO AGC\n", grc);
			rc = esp_sdr_rx_set_gain(ESP_SDR_RX_GAIN_AUTO);
			if (rc != 0) fail_step = "set_gain";
		}
	}
	if (rc != 0) {
		char l1[64], l2[64], l3[64];
		unsigned hfree = (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
		unsigned hmax  = (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
		snprintf(l1, sizeof(l1), "Step: %.24s (rc=%d)", fail_step ? fail_step : "unknown", rc);
		snprintf(l2, sizeof(l2), "Heap free:%u B  max:%u B", hfree, hmax);
		snprintf(l3, sizeof(l3), "[R] RayScout OS | [C] Wi-Fi Setup");
		P("lte_sdr: %s | %s\n", l1, l2);
		rs_ui_status("SDR INIT ERROR", l1, l2, l3);
		for (;;) {
			int k = rs_hw_poll_key();
			if (k == RS_KEY_SETUP) reboot_into_phase(RS_PHASE_SETUP, false);
			if (k == RS_KEY_RAYSCOUT || k == RS_KEY_BACK) return_to_rayscout_os();
			vTaskDelay(pdMS_TO_TICKS(50));
		}
	}

	scan_progress_cb = on_scan_progress;
	scan_lock_cb = on_lock_tick;
	update_hub_badge();

	/* Run an initial sweep automatically right after boot so the device is immediately useful! */
	run_preset_sweep();
	if (g_pending_key != RS_KEY_NONE) {
		int k = g_pending_key;
		g_pending_key = RS_KEY_NONE;
		handle_hw_key(k);
	}

	/* If Hub Feed is enabled and we found cells, hop briefly to Phase 1 to push them to Orbic Hub. */
	if (g_rs_cfg.hub_enabled && rs_config_has_wifi() && g_n > 0) {
		P("[RayScout] Hub Feed active: uploading %d LTE cell(s) to Orbic...\n", g_n);
		reboot_into_phase(RS_PHASE_UPLOAD, true);
	}

	P("lte> ");
	char line[128];
	size_t pos = 0;
	int64_t last_hub_sweep = esp_timer_get_time() / 1000;

	for (;;) {
		/* Poll hardware buttons / Trackball / T-Deck keyboard */
		int k = rs_hw_poll_key();
		if (k != RS_KEY_NONE) handle_hw_key(k);

		/* Non-blocking USB-Serial CLI */
		int ch;
		while ((ch = sdr_console_getc()) >= 0) {
			if (ch == '\r' || ch == '\n') {
				P("\n");
				line[pos] = '\0';
				run_cli_cmd(line);
				pos = 0;
				P("lte> ");
			} else if ((ch == 0x08 || ch == 0x7F) && pos > 0) {
				pos--;
				P("\b \b");
			} else if (ch == 3) {
				pos = 0;
				P("^C\nlte> ");
			} else if (ch >= 32 && ch <= 126 && pos + 1 < sizeof(line)) {
				line[pos++] = (char)ch;
				P("%c", ch);
			}
		}

		/* In continuous Hub Feed mode when previous sweep had 0 cells, retry every 30s */
		if (g_rs_cfg.hub_enabled && rs_config_has_wifi() &&
		    ((esp_timer_get_time() / 1000) - last_hub_sweep) > 30000) {
			last_hub_sweep = esp_timer_get_time() / 1000;
			run_preset_sweep();
			if (g_n > 0) reboot_into_phase(RS_PHASE_UPLOAD, true);
		}
		vTaskDelay(pdMS_TO_TICKS(25));
	}
}

void app_main(void)
{
	sdr_os_init();
	esp_log_set_vprintf(sdr_console_vprintf);
	rs_config_load();
	rs_hw_init();

	bool rtc_ok = rs_rtc_load(&g_rtc);
	if (!rtc_ok) memset(&g_rtc, 0, sizeof(g_rtc));

	/* Phase 1A: WPA2 Setup Portal (runs BEFORE esp_sdr_init -> pure stock Wi-Fi) */
	if (rs_hw_boot_held() || (rtc_ok && g_rtc.phase == RS_PHASE_SETUP)) {
		rs_run_wpa2_setup_portal();
		g_rtc.phase = RS_PHASE_SCAN;
		g_rtc.ncells = 0;
		rs_rtc_save(&g_rtc);
		esp_restart();
	}

	/* Phase 1B: Orbic Hub Batch Upload (runs BEFORE esp_sdr_init -> pure stock Wi-Fi) */
	if (rtc_ok && g_rtc.phase == RS_PHASE_UPLOAD && g_rtc.ncells > 0) {
		int code = rs_upload_cells_to_hub(g_rtc.cells, (int)g_rtc.ncells);
		g_rtc.last_upload_code = code;
		g_rtc.phase = RS_PHASE_SCAN;
		g_rtc.ncells = 0;
		rs_rtc_save(&g_rtc);
		vTaskDelay(pdMS_TO_TICKS(150));
		esp_restart();
	}

	/* Phase 2: Pure Receive-Only NoModem LTE SDR Scanner */
	rs_ui_splash(rs_preset_name(g_rs_cfg.preset));
	vTaskDelay(pdMS_TO_TICKS(900));

	if (xTaskCreatePinnedToCore(scan_task, "scan", 16384, NULL, 5, NULL, SCAN_CORE) != pdPASS)
		P("lte_sdr: no memory for scan task\n");
}
