/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Boot Phase 1 Wi-Fi subsystem: Hardened WPA2 Setup Portal + Orbic Hub Batch Uploader.
 * Runs exclusively BEFORE esp_sdr_init() so Wi-Fi and raw I/Q SDR never touch the PHY in the same boot.
 */
#include "rs_wifi_portal.h"
#include "rs_display.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "sdr_os.h"

#define P sdr_console_printf
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

static EventGroupHandle_t s_wifi_ev;
static int s_retry_cnt;
static volatile bool s_portal_saved;

#if CONFIG_RAYSCOUT_BOARD_TDECK
static void generate_setup_passcode(char out[9])
{
	static const char k_alpha[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
	for (int i = 0; i < 8; i++) out[i] = k_alpha[esp_random() % (sizeof(k_alpha) - 1)];
	out[8] = '\0';
}
#endif

static void html_escape(const char *in, char *out, size_t cap)
{
	size_t o = 0;
	for (; in && *in && o + 7 < cap; in++) {
		const char *rep = NULL;
		if (*in == '&') rep = "&amp;";
		else if (*in == '<') rep = "&lt;";
		else if (*in == '>') rep = "&gt;";
		else if (*in == '"') rep = "&quot;";
		else if (*in == '\'') rep = "&#39;";
		if (rep) {
			size_t rl = strlen(rep);
			if (o + rl >= cap) break;
			memcpy(out + o, rep, rl);
			o += rl;
		} else {
			out[o++] = *in;
		}
	}
	out[o] = '\0';
}

static int hex_val(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static void url_decode(const char *src, size_t srclen, char *dst, size_t dstcap)
{
	size_t o = 0;
	for (size_t i = 0; i < srclen && o + 1 < dstcap; i++) {
		if (src[i] == '+') {
			dst[o++] = ' ';
		} else if (src[i] == '%' && i + 2 < srclen) {
			int hi = hex_val(src[i + 1]), lo = hex_val(src[i + 2]);
			if (hi >= 0 && lo >= 0) {
				dst[o++] = (char)((hi << 4) | lo);
				i += 2;
			}
		} else {
			dst[o++] = src[i];
		}
	}
	dst[o] = '\0';
}

static bool form_get(const char *body, const char *key, char *out, size_t cap)
{
	out[0] = '\0';
	size_t klen = strlen(key);
	const char *p = body;
	while (p && *p) {
		const char *amp = strchr(p, '&');
		size_t pair_len = amp ? (size_t)(amp - p) : strlen(p);
		if (pair_len > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
			url_decode(p + klen + 1, pair_len - klen - 1, out, cap);
			return true;
		}
		p = amp ? amp + 1 : NULL;
	}
	return false;
}

static void trim_str(char *s)
{
	char *p = s;
	while (*p && isspace((unsigned char)*p)) p++;
	if (p != s) memmove(s, p, strlen(p) + 1);
	size_t n = strlen(s);
	while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
}

static esp_err_t portal_get_handler(httpd_req_t *req)
{
	char esc_ssid[96], esc_hub[256], esc_node[96];
	html_escape(g_rs_cfg.ssid, esc_ssid, sizeof(esc_ssid));
	html_escape(g_rs_cfg.hub_url, esc_hub, sizeof(esc_hub));
	html_escape(g_rs_cfg.node_id, esc_node, sizeof(esc_node));

	const char *pass_hint = rs_config_has_saved_pass() ? "Leave blank to keep saved password" : "Enter Orbic Wi-Fi password";
	char *html = (char *)malloc(3200);
	if (!html) return httpd_resp_send_500(req);

	snprintf(html, 3200,
		"<!DOCTYPE html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
		"<title>RayScout LTE SDR Setup</title><style>"
		"body{font-family:monospace;background:#070b12;color:#f1f5f9;padding:20px;max-width:460px;margin:auto}"
		"input,select{width:100%%;padding:10px;margin:6px 0 14px;background:#111926;color:#fff;border:1px solid #23364d;border-radius:6px;box-sizing:border-box}"
		"button{width:100%%;padding:12px;background:#0c4a6e;color:#fff;border:1px solid #38bdf8;border-radius:6px;font-weight:bold;font-size:15px}"
		"</style></head><body>"
		"<h2 style='color:#38bdf8'>RayScout LTE SDR Setup</h2>"
		"<p style='color:#8294aa'>Receive-only passive LTE scanner (NoModem). Saved passwords are never echoed back.</p>"
		"<form method='POST' action='/save'>"
		"<label>Operating Mode</label><select name='hub_en'>"
		"<option value='0'%s>Standalone Pocket LTE Scanner (No Orbic Required)</option>"
		"<option value='1'%s>Orbic Hub Feed (Upload LTE Towers After Sweep)</option></select>"
		"<label>LTE Band Preset</label><select name='preset'>"
		"<option value='0'%s>US Mid-Band (B2/B4/B25/B30/B66)</option>"
		"<option value='1'%s>EU / Global (B1/B3/B7)</option>"
		"<option value='2'%s>All Reachable FDD (1840-2690 MHz)</option></select>"
		"<label>Orbic Wi-Fi SSID (for Hub Feed)</label><input name='ssid' value='%s' placeholder='Orbic-Speed-4G'>"
		"<label>Orbic Wi-Fi Password</label><input name='pass' type='password' value='' placeholder='%s'>"
		"<label>Orbic Hub Ingest URL</label><input name='hub_url' value='%s' required>"
		"<label>Node ID</label><input name='node_id' value='%s' required>"
#if CONFIG_RAYSCOUT_BOARD_XIAO
		"<label>Setup AP Password (optional, min 8 chars)</label><input name='ap_pass' type='password' value='' minlength='8' placeholder='Leave blank to keep current'>"
#endif
		"<button type='submit'>Save &amp; Reboot to LTE SDR</button></form></body></html>",
		!g_rs_cfg.hub_enabled ? " selected" : "",
		g_rs_cfg.hub_enabled ? " selected" : "",
		g_rs_cfg.preset == RS_PRESET_US ? " selected" : "",
		g_rs_cfg.preset == RS_PRESET_EU ? " selected" : "",
		g_rs_cfg.preset == RS_PRESET_ALL ? " selected" : "",
		esc_ssid, pass_hint, esc_hub, esc_node);

	httpd_resp_set_type(req, "text/html");
	esp_err_t rc = httpd_resp_send(req, html, HTTPD_RESP_USE_STRLEN);
	free(html);
	return rc;
}

static esp_err_t portal_save_handler(httpd_req_t *req)
{
	int total = req->content_len;
	if (total <= 0 || total > 1024) {
		httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid form size");
		return ESP_FAIL;
	}
	char *body = (char *)malloc((size_t)total + 1);
	if (!body) return httpd_resp_send_500(req);
	int got = 0;
	while (got < total) {
		int r = httpd_req_recv(req, body + got, total - got);
		if (r <= 0) { free(body); return ESP_FAIL; }
		got += r;
	}
	body[total] = '\0';

	char ssid[33], pass[65], ap_pass[65], hub[128], node[33], preset_s[8], hub_en_s[8];
	form_get(body, "ssid", ssid, sizeof(ssid));
	form_get(body, "pass", pass, sizeof(pass));
	form_get(body, "ap_pass", ap_pass, sizeof(ap_pass));
	form_get(body, "hub_url", hub, sizeof(hub));
	form_get(body, "node_id", node, sizeof(node));
	form_get(body, "preset", preset_s, sizeof(preset_s));
	form_get(body, "hub_en", hub_en_s, sizeof(hub_en_s));
	free(body);

	trim_str(ssid); trim_str(hub); trim_str(node);
	if (ap_pass[0] != '\0' && strlen(ap_pass) < 8) {
		httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Setup AP password must be at least 8 characters.");
		return ESP_OK;
	}
	strlcpy(g_rs_cfg.ssid, ssid, sizeof(g_rs_cfg.ssid));
	if (pass[0] != '\0' || !rs_config_has_saved_pass()) {
		strlcpy(g_rs_cfg.pass, pass, sizeof(g_rs_cfg.pass));
	}
	if (strlen(ap_pass) >= 8) strlcpy(g_rs_cfg.ap_pass, ap_pass, sizeof(g_rs_cfg.ap_pass));
	if (hub[0] != '\0') strlcpy(g_rs_cfg.hub_url, hub, sizeof(g_rs_cfg.hub_url));
	if (node[0] != '\0') strlcpy(g_rs_cfg.node_id, node, sizeof(g_rs_cfg.node_id));
	int pr = atoi(preset_s);
	if (pr >= 0 && pr <= RS_PRESET_ALL) g_rs_cfg.preset = (uint8_t)pr;
	g_rs_cfg.hub_enabled = (atoi(hub_en_s) != 0);
	rs_config_save();

	httpd_resp_set_type(req, "text/html");
	httpd_resp_sendstr(req,
		"<html><body style='font-family:monospace;background:#070b12;color:#22c55e;padding:24px'>"
		"<h2>Saved!</h2><p>Rebooting into RayScout Passive LTE SDR Scanner...</p></body></html>");
	s_portal_saved = true;
	return ESP_OK;
}

void rs_run_wpa2_setup_portal(void)
{
	char ap_pass[65];
#if CONFIG_RAYSCOUT_BOARD_TDECK
	char rand_pw[9];
	generate_setup_passcode(rand_pw);
	strlcpy(ap_pass, rand_pw, sizeof(ap_pass));
#else
	strlcpy(ap_pass, strlen(g_rs_cfg.ap_pass) >= 8 ? g_rs_cfg.ap_pass : RS_DEFAULT_SETUP_AP_PASS, sizeof(ap_pass));
#endif
	P("[Setup] Starting WPA2 Setup AP '%s' pass='%s' -> http://192.168.4.1\n", RS_SETUP_AP_SSID, ap_pass);
	rs_ui_setup_portal(RS_SETUP_AP_SSID, ap_pass, "Open http://192.168.4.1 (3 min)");

	ESP_ERROR_CHECK(esp_netif_init());
	ESP_ERROR_CHECK(esp_event_loop_create_default());
	esp_netif_create_default_wifi_ap();

	wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
	ESP_ERROR_CHECK(esp_wifi_init(&cfg));
	wifi_config_t ap_cfg = {0};
	strlcpy((char *)ap_cfg.ap.ssid, RS_SETUP_AP_SSID, sizeof(ap_cfg.ap.ssid));
	ap_cfg.ap.ssid_len = (uint8_t)strlen(RS_SETUP_AP_SSID);
	strlcpy((char *)ap_cfg.ap.password, ap_pass, sizeof(ap_cfg.ap.password));
	ap_cfg.ap.channel = 6;
	ap_cfg.ap.max_connection = 4;
	ap_cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
	ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
	ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
	ESP_ERROR_CHECK(esp_wifi_start());

	httpd_handle_t srv = NULL;
	httpd_config_t hcfg = HTTPD_DEFAULT_CONFIG();
	hcfg.lru_purge_enable = true;
	if (httpd_start(&srv, &hcfg) == ESP_OK) {
		httpd_uri_t u_root = {.uri = "/", .method = HTTP_GET, .handler = portal_get_handler};
		httpd_uri_t u_save = {.uri = "/save", .method = HTTP_POST, .handler = portal_save_handler};
		httpd_register_uri_handler(srv, &u_root);
		httpd_register_uri_handler(srv, &u_save);
	}

	s_portal_saved = false;
	int64_t t0 = esp_timer_get_time() / 1000;
	while (!s_portal_saved && ((esp_timer_get_time() / 1000) - t0) < 180000) {
		rs_hw_led((((esp_timer_get_time() / 1000) / 300) & 1) == 0);
		int k = rs_hw_poll_key();
		if (k == RS_KEY_BACK) break;
		vTaskDelay(pdMS_TO_TICKS(50));
	}
	vTaskDelay(pdMS_TO_TICKS(500));
	if (srv) httpd_stop(srv);
	esp_wifi_stop();
	esp_wifi_deinit();
	rs_hw_led(false);
}

static void wifi_sta_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
	(void)arg; (void)data;
	if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
		esp_wifi_connect();
	} else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
		if (s_retry_cnt < 3) {
			s_retry_cnt++;
			esp_wifi_connect();
		} else {
			xEventGroupSetBits(s_wifi_ev, WIFI_FAIL_BIT);
		}
	} else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
		xEventGroupSetBits(s_wifi_ev, WIFI_CONNECTED_BIT);
	}
}

int rs_upload_cells_to_hub(const rs_cell_wire_t *cells, int ncells)
{
	if (!rs_config_has_wifi() || ncells <= 0) return -1;
	char msg[64];
	snprintf(msg, sizeof(msg), "Connecting to %.32s...", g_rs_cfg.ssid);
	rs_ui_status("ORBIC HUB SYNC", msg, g_rs_cfg.hub_url, "Uploading LTE SDR sweep...");
	P("[HubSync] Connecting to '%s' to upload %d LTE cells...\n", g_rs_cfg.ssid, ncells);

	s_wifi_ev = xEventGroupCreate();
	s_retry_cnt = 0;
	ESP_ERROR_CHECK(esp_netif_init());
	ESP_ERROR_CHECK(esp_event_loop_create_default());
	esp_netif_create_default_wifi_sta();

	wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
	ESP_ERROR_CHECK(esp_wifi_init(&wcfg));
	ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_sta_handler, NULL));
	ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_sta_handler, NULL));

	wifi_config_t sta = {0};
	strlcpy((char *)sta.sta.ssid, g_rs_cfg.ssid, sizeof(sta.sta.ssid));
	strlcpy((char *)sta.sta.password, g_rs_cfg.pass, sizeof(sta.sta.password));
	ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
	ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
	ESP_ERROR_CHECK(esp_wifi_start());

	EventBits_t bits = xEventGroupWaitBits(s_wifi_ev, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT, pdFALSE, pdFALSE, pdMS_TO_TICKS(10000));
	int status_code = -2;
	if (bits & WIFI_CONNECTED_BIT) {
		/* Build CompanionIngestBatch JSON payload */
		size_t cap = 512 + (size_t)ncells * 260;
		char *json = (char *)malloc(cap);
		if (json) {
			size_t o = (size_t)snprintf(json, cap,
				"{\"node_id\":\"%s\",\"role\":\"lte_sdr\",\"has_lora\":false,\"has_gps\":false,\"has_oled\":%s,\"observations\":[",
				g_rs_cfg.node_id, rs_hw_has_display() ? "true" : "false");
			for (int i = 0; i < ncells && o + 240 < cap; i++) {
				const rs_cell_wire_t *c = &cells[i];
				char id[64], name[64], auth[80];
				bool has_sib1 = (c->flags & 1U) != 0;
				bool barred = (c->flags & 2U) != 0;
				if (has_sib1 && c->mcc > 0 && c->cell_id > 0) {
					int mnc_w = (c->mnc_digits == 3) ? 3 : 2;
					snprintf(id, sizeof(id), "%03u%0*u_%u_%lu",
						 (unsigned)c->mcc, mnc_w, (unsigned)c->mnc,
						 (unsigned)c->tac, (unsigned long)c->cell_id);
					snprintf(name, sizeof(name), "%.24s B%u", rs_carrier_name(c->mcc, c->mnc), (unsigned)c->band);
				} else {
					snprintf(id, sizeof(id), "SDR_B%u_%ld_P%d", (unsigned)c->band, (long)c->khz, (int)c->pci);
					snprintf(name, sizeof(name), "LTE-SDR B%u PCI%d", (unsigned)c->band, (int)c->pci);
				}
				snprintf(auth, sizeof(auth), "LTE-SDR B%u SNR:%.1fdB%s",
					 (unsigned)c->band, (double)c->snr_x10 / 10.0, barred ? " [BARRED]" : "");
				/* Approximate dBm from relative dBFS (~ -45 dB offset typical on ESP32-S3 RX) */
				int rssi_dbm = (c->sig_x10 / 10) - 45;
				if (rssi_dbm > -35) rssi_dbm = -35;
				if (rssi_dbm < -125) rssi_dbm = -125;
				o += (size_t)snprintf(json + o, cap - o,
					"%s{\"type\":\"LTE\",\"id\":\"%s\",\"name\":\"%s\",\"auth_mode\":\"%s\","
					"\"frequency\":%ld,\"rssi\":%d,\"cell_mcc\":%u,\"cell_mnc\":%u,"
					"\"cell_tac\":%u,\"cell_cid\":%lu,\"cell_pci\":%d,\"source\":\"nomodem_sdr\"}",
					i ? "," : "", id, name, auth, (long)((c->khz + 500) / 1000), rssi_dbm,
					(unsigned)c->mcc, (unsigned)c->mnc, (unsigned)c->tac,
					(unsigned long)c->cell_id, (int)c->pci);
			}
			o += (size_t)snprintf(json + o, cap - o, "]}");

			esp_http_client_config_t hcfg = {.url = g_rs_cfg.hub_url, .timeout_ms = 5000};
			esp_http_client_handle_t cli = esp_http_client_init(&hcfg);
			if (cli) {
				esp_http_client_set_method(cli, HTTP_METHOD_POST);
				esp_http_client_set_header(cli, "Content-Type", "application/json");
				esp_http_client_set_post_field(cli, json, (int)o);
				if (esp_http_client_perform(cli) == ESP_OK) {
					status_code = esp_http_client_get_status_code(cli);
				} else {
					status_code = -3;
				}
				esp_http_client_cleanup(cli);
			}
			free(json);
		}
		P("[HubSync] HTTP POST %s -> %d\n", g_rs_cfg.hub_url, status_code);
	} else {
		P("[HubSync] Could not reach Orbic AP '%s' (skipping upload, resuming SDR scan)\n", g_rs_cfg.ssid);
	}

	esp_wifi_stop();
	esp_wifi_deinit();
	vEventGroupDelete(s_wifi_ev);
	return status_code;
}
