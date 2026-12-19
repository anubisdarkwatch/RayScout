/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Lightweight native ESP-IDF 6.x display + input driver for:
 *   - CONFIG_RAYSCOUT_BOARD_XIAO : Auto-detect 0.96" I2C SSD1306 OLED (SDA=5, SCL=6, 0x3C) + LED (21) + BOOT (0)
 *   - CONFIG_RAYSCOUT_BOARD_TDECK: LilyGO T-Deck / T-Deck Plus ST7789 320x240 IPS + Trackball + I2C QWERTY (0x55)
 * Kept ultra-lean in static RAM so esp_sdr's radio_guard.ld (_bss_end <= 0x3fcb0000) always passes comfortably.
 */
#include "rs_display.h"

#include <stdio.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if CONFIG_RAYSCOUT_BOARD_TDECK
#include "driver/spi_master.h"
#endif

/* Compact 5x7 ASCII font (0x20..0x7E, 95 chars * 5 bytes = 475 bytes in .rodata). */
static const uint8_t k_font5x7[95][5] = {
	{0x00,0x00,0x00,0x00,0x00}, {0x00,0x00,0x5F,0x00,0x00}, {0x00,0x07,0x00,0x07,0x00},
	{0x14,0x7F,0x14,0x7F,0x14}, {0x24,0x2A,0x7F,0x2A,0x12}, {0x23,0x13,0x08,0x64,0x62},
	{0x36,0x49,0x55,0x22,0x50}, {0x00,0x05,0x03,0x00,0x00}, {0x00,0x1C,0x22,0x41,0x00},
	{0x00,0x41,0x22,0x1C,0x00}, {0x14,0x08,0x3E,0x08,0x14}, {0x08,0x08,0x3E,0x08,0x08},
	{0x00,0x50,0x30,0x00,0x00}, {0x08,0x08,0x08,0x08,0x08}, {0x00,0x60,0x60,0x00,0x00},
	{0x20,0x10,0x08,0x04,0x02}, {0x3E,0x51,0x49,0x45,0x3E}, {0x00,0x42,0x7F,0x40,0x00},
	{0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4B,0x31}, {0x18,0x14,0x12,0x7F,0x10},
	{0x27,0x45,0x45,0x45,0x39}, {0x3C,0x4A,0x49,0x49,0x30}, {0x01,0x71,0x09,0x05,0x03},
	{0x36,0x49,0x49,0x49,0x36}, {0x06,0x49,0x49,0x29,0x1E}, {0x00,0x36,0x36,0x00,0x00},
	{0x00,0x56,0x36,0x00,0x00}, {0x08,0x14,0x22,0x41,0x00}, {0x14,0x14,0x14,0x14,0x14},
	{0x00,0x41,0x22,0x14,0x08}, {0x02,0x01,0x51,0x09,0x06}, {0x32,0x49,0x79,0x41,0x3E},
	{0x7E,0x11,0x11,0x11,0x7E}, {0x7F,0x49,0x49,0x49,0x36}, {0x3E,0x41,0x41,0x41,0x22},
	{0x7F,0x41,0x41,0x22,0x1C}, {0x7F,0x49,0x49,0x49,0x41}, {0x7F,0x09,0x09,0x09,0x01},
	{0x3E,0x41,0x49,0x49,0x7A}, {0x7F,0x08,0x08,0x08,0x7F}, {0x00,0x41,0x7F,0x41,0x00},
	{0x20,0x40,0x41,0x3F,0x01}, {0x7F,0x08,0x14,0x22,0x41}, {0x7F,0x40,0x40,0x40,0x40},
	{0x7F,0x02,0x0C,0x02,0x7F}, {0x7F,0x04,0x08,0x10,0x7F}, {0x3E,0x41,0x41,0x41,0x3E},
	{0x7F,0x09,0x09,0x09,0x06}, {0x3E,0x41,0x51,0x21,0x5E}, {0x7F,0x09,0x19,0x29,0x46},
	{0x46,0x49,0x49,0x49,0x31}, {0x01,0x01,0x7F,0x01,0x01}, {0x3F,0x40,0x40,0x40,0x3F},
	{0x1F,0x20,0x40,0x20,0x1F}, {0x3F,0x40,0x38,0x40,0x3F}, {0x63,0x14,0x08,0x14,0x63},
	{0x07,0x08,0x70,0x08,0x07}, {0x61,0x51,0x49,0x45,0x43}, {0x00,0x7F,0x41,0x41,0x00},
	{0x02,0x04,0x08,0x10,0x20}, {0x00,0x41,0x41,0x7F,0x00}, {0x04,0x02,0x01,0x02,0x04},
	{0x40,0x40,0x40,0x40,0x40}, {0x00,0x01,0x02,0x04,0x00}, {0x20,0x54,0x54,0x54,0x78},
	{0x7F,0x48,0x44,0x44,0x38}, {0x38,0x44,0x44,0x44,0x20}, {0x38,0x44,0x44,0x48,0x7F},
	{0x38,0x54,0x54,0x54,0x18}, {0x08,0x7E,0x09,0x01,0x02}, {0x0C,0x52,0x52,0x52,0x3E},
	{0x7F,0x08,0x04,0x04,0x78}, {0x00,0x44,0x7D,0x40,0x00}, {0x20,0x40,0x44,0x3D,0x00},
	{0x7F,0x10,0x28,0x44,0x00}, {0x00,0x41,0x7F,0x40,0x00}, {0x7C,0x04,0x18,0x04,0x78},
	{0x7C,0x08,0x04,0x04,0x78}, {0x38,0x44,0x44,0x44,0x38}, {0x7C,0x14,0x14,0x14,0x08},
	{0x08,0x14,0x14,0x18,0x7C}, {0x7C,0x08,0x04,0x04,0x08}, {0x48,0x54,0x54,0x54,0x20},
	{0x04,0x3F,0x44,0x40,0x20}, {0x3C,0x40,0x40,0x20,0x7C}, {0x1C,0x20,0x40,0x20,0x1C},
	{0x3C,0x40,0x30,0x40,0x3C}, {0x44,0x28,0x10,0x28,0x44}, {0x0C,0x50,0x50,0x50,0x3C},
	{0x44,0x64,0x54,0x4C,0x44}, {0x00,0x08,0x36,0x41,0x00}, {0x00,0x00,0x7F,0x00,0x00},
	{0x00,0x41,0x36,0x08,0x00}, {0x10,0x08,0x08,0x10,0x08}
};

static int band_of_raw(const struct cell *c)
{
	return (c->sib1 && c->si.band < 64) ? c->si.band : c->band;
}

#if CONFIG_RAYSCOUT_BOARD_XIAO
/* ============================================================================
 *  Seeed XIAO ESP32-S3: Optional 0.96" SSD1306 OLED (SDA=5, SCL=6, 0x3C)
 * ============================================================================ */
#define XIAO_LED_PIN   21
#define XIAO_BOOT_PIN  0
#define XIAO_OLED_SDA  5
#define XIAO_OLED_SCL  6
#define XIAO_OLED_ADDR 0x3C

static i2c_master_bus_handle_t s_i2c_bus;
static i2c_master_dev_handle_t s_oled_dev;
static bool s_oled_ok;
static uint8_t s_fb[128 * 8]; /* 1024 B monochrome buffer */
static int s_last_btn = 1;
static int64_t s_last_btn_ms;

static void oled_cmd(uint8_t c)
{
	if (!s_oled_ok) return;
	uint8_t buf[2] = {0x00, c};
	(void)i2c_master_transmit(s_oled_dev, buf, 2, 50);
}

static void oled_flush(void)
{
	if (!s_oled_ok) return;
	static uint8_t line[129];
	line[0] = 0x40;
	for (int p = 0; p < 8; p++) {
		oled_cmd((uint8_t)(0xB0 + p));
		oled_cmd(0x00);
		oled_cmd(0x10);
		memcpy(line + 1, &s_fb[p * 128], 128);
		(void)i2c_master_transmit(s_oled_dev, line, 129, 80);
	}
}

static void oled_clear(void) { memset(s_fb, 0, sizeof(s_fb)); }

static void oled_px(int x, int y, bool on)
{
	if (x < 0 || x >= 128 || y < 0 || y >= 64) return;
	if (on) s_fb[(y >> 3) * 128 + x] |= (uint8_t)(1U << (y & 7));
	else    s_fb[(y >> 3) * 128 + x] &= (uint8_t)~(1U << (y & 7));
}

static void oled_text(int x, int y, const char *s)
{
	while (*s && x <= 122) {
		unsigned ch = (unsigned char)*s++;
		if (ch < 0x20 || ch > 0x7E) ch = '?';
		const uint8_t *g = k_font5x7[ch - 0x20];
		for (int c = 0; c < 5; c++) {
			uint8_t col = g[c];
			for (int r = 0; r < 7; r++) oled_px(x + c, y + r, (col >> r) & 1);
		}
		x += 6;
	}
}

static void oled_hline(int x, int y, int w)
{
	for (int i = 0; i < w; i++) oled_px(x + i, y, true);
}

static void oled_bar(int x, int y, int w, int h, int pct)
{
	if (pct < 0) pct = 0;
	if (pct > 100) pct = 100;
	for (int i = 0; i < w; i++) { oled_px(x + i, y, true); oled_px(x + i, y + h - 1, true); }
	for (int j = 0; j < h; j++) { oled_px(x, y + j, true); oled_px(x + w - 1, y + j, true); }
	int fw = (w - 2) * pct / 100;
	for (int j = 1; j < h - 1; j++)
		for (int i = 1; i <= fw; i++) oled_px(x + i, y + j, true);
}

void rs_hw_init(void)
{
	gpio_config_t led = {.pin_bit_mask = 1ULL << XIAO_LED_PIN, .mode = GPIO_MODE_OUTPUT};
	gpio_config(&led);
	gpio_set_level(XIAO_LED_PIN, 1); /* off (active low) */

	gpio_config_t btn = {.pin_bit_mask = 1ULL << XIAO_BOOT_PIN, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
	gpio_config(&btn);

	i2c_master_bus_config_t bcfg = {
		.i2c_port = I2C_NUM_0,
		.sda_io_num = XIAO_OLED_SDA,
		.scl_io_num = XIAO_OLED_SCL,
		.clk_source = I2C_CLK_SRC_DEFAULT,
		.glitch_ignore_cnt = 7,
		.flags.enable_internal_pullup = true,
	};
	if (i2c_new_master_bus(&bcfg, &s_i2c_bus) == ESP_OK) {
		if (i2c_master_probe(s_i2c_bus, XIAO_OLED_ADDR, 80) == ESP_OK) {
			i2c_device_config_t dcfg = {
				.dev_addr_length = I2C_ADDR_BIT_LEN_7,
				.device_address = XIAO_OLED_ADDR,
				.scl_speed_hz = 400000,
			};
			if (i2c_master_bus_add_device(s_i2c_bus, &dcfg, &s_oled_dev) == ESP_OK) {
				s_oled_ok = true;
				static const uint8_t init_seq[] = {
					0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40, 0x8D, 0x14,
					0x20, 0x02, 0xA1, 0xC8, 0xDA, 0x12, 0x81, 0xCF, 0xD9, 0xF1,
					0xDB, 0x40, 0xA4, 0xA6, 0xAF
				};
				for (size_t i = 0; i < sizeof(init_seq); i++) oled_cmd(init_seq[i]);
				oled_clear();
				oled_flush();
			}
		}
	}
}

bool rs_hw_has_display(void) { return s_oled_ok; }
bool rs_hw_boot_held(void)   { return gpio_get_level(XIAO_BOOT_PIN) == 0; }
void rs_hw_led(bool on)      { gpio_set_level(XIAO_LED_PIN, on ? 0 : 1); }

int rs_hw_poll_key(void)
{
	int cur = gpio_get_level(XIAO_BOOT_PIN);
	int64_t now = esp_timer_get_time() / 1000;
	int out = RS_KEY_NONE;
	if (cur == 0 && s_last_btn == 1 && (now - s_last_btn_ms) > 250) {
		s_last_btn_ms = now;
		out = RS_KEY_SELECT;
	}
	s_last_btn = cur;
	return out;
}

void rs_ui_splash(const char *subtitle)
{
	if (!s_oled_ok) return;
	oled_clear();
	oled_text(10, 4, "RAYSCOUT LTE SDR");
	oled_hline(0, 14, 128);
	oled_text(6, 22, "NoModem RX-Only");
	oled_text(6, 34, "No SIM / No Modem");
	if (subtitle) oled_text(4, 50, subtitle);
	oled_flush();
}

void rs_ui_status(const char *title, const char *line1, const char *line2, const char *line3)
{
	if (!s_oled_ok) return;
	oled_clear();
	if (title) oled_text(0, 0, title);
	oled_hline(0, 10, 128);
	if (line1) oled_text(0, 16, line1);
	if (line2) oled_text(0, 30, line2);
	if (line3) oled_text(0, 44, line3);
	oled_flush();
}

void rs_ui_setup_portal(const char *ssid, const char *wpa2_pass, const char *status_line)
{
	if (!s_oled_ok) return;
	char b1[28], b2[28];
	snprintf(b1, sizeof(b1), "AP: %.17s", ssid ? ssid : "");
	snprintf(b2, sizeof(b2), "PW: %.17s", wpa2_pass ? wpa2_pass : "");
	oled_clear();
	oled_text(0, 0, "RAYSCOUT LTE SETUP");
	oled_hline(0, 10, 128);
	oled_text(0, 15, b1);
	oled_text(0, 27, b2);
	oled_text(0, 39, "URL: 192.168.4.1");
	if (status_line) oled_text(0, 52, status_line);
	oled_flush();
}

void rs_ui_scan_view(int32_t cur_khz, int pct, bool scanning, const struct cell *cells, int ncells,
		     int sel_idx, int32_t xtal_ppb, bool xtal_stored, const char *hub_status)
{
	if (!s_oled_ok) return;
	char line[32];
	oled_clear();
	snprintf(line, sizeof(line), "LTE SDR %s %d", scanning ? "SCAN" : "IDLE", ncells);
	oled_text(0, 0, line);
	oled_hline(0, 9, 128);
	if (scanning && cur_khz > 0) {
		snprintf(line, sizeof(line), "%ld.%ldMHz %d%%", (long)(cur_khz / 1000), (long)(cur_khz % 1000 / 100), pct);
		oled_text(0, 12, line);
		oled_bar(0, 22, 128, 7, pct);
	} else {
		snprintf(line, sizeof(line), "%s %s", rs_preset_name(g_rs_cfg.preset), hub_status ? hub_status : "");
		oled_text(0, 12, line);
		snprintf(line, sizeof(line), "XTAL:%ldppb %s", (long)xtal_ppb, xtal_stored ? "OK" : "?");
		oled_text(0, 22, line);
	}
	if (ncells > 0) {
		if (sel_idx < 0 || sel_idx >= ncells) sel_idx = 0;
		const struct cell *c = &cells[sel_idx];
		int anom = rs_raw_cell_anomaly(c);
		const char *car = (c->sib1 && c->si.nplmn > 0) ? rs_carrier_name((uint16_t)c->si.plmn[0].mcc, (uint16_t)c->si.plmn[0].mnc) : "MIB";
		snprintf(line, sizeof(line), "B%d %ld.%ld P%d %s", band_of_raw(c), (long)(c->khz / 1000), (long)(c->khz % 1000 / 100), c->pci, anom == RS_ANOM_ROGUE ? "ROGUE!" : car);
		oled_text(0, 34, line);
		if (c->sib1) {
			snprintf(line, sizeof(line), "TAC:%u CID:%u", c->si.tac, c->si.cell_id);
			oled_text(0, 44, line);
		} else {
			snprintf(line, sizeof(line), "SIG:%.0fdB SNR:%.1f", c->signal_db, c->snr_db);
			oled_text(0, 44, line);
		}
		snprintf(line, sizeof(line), "%d/%d SNR:%.1fdB", sel_idx + 1, ncells, c->snr_db);
		oled_text(0, 55, line);
	} else {
		oled_text(0, 38, scanning ? "Listening for LTE..." : "No mid-band cells");
		oled_text(0, 52, "Hold BOOT=WiFi Setup");
	}
	oled_flush();
}

void rs_ui_lock_view(int32_t khz, bool found, int pci, float signal_db, float snr_db, float cfo_hz, bool image)
{
	if (!s_oled_ok) return;
	char line[32];
	oled_clear();
	snprintf(line, sizeof(line), "LOCK %ld.%ld MHz", (long)(khz / 1000), (long)(khz % 1000 / 100));
	oled_text(0, 0, line);
	oled_hline(0, 10, 128);
	if (!found) {
		oled_text(0, 24, "Searching cell...");
	} else if (image) {
		oled_text(0, 24, "RF Image (skip)");
	} else {
		snprintf(line, sizeof(line), "PCI:%d SIG:%.1fdB", pci, signal_db);
		oled_text(0, 16, line);
		snprintf(line, sizeof(line), "SNR:%.1fdB %+.0fHz", snr_db, cfo_hz);
		oled_text(0, 28, line);
		int pct = (int)((snr_db + 2.0f) * 4.5f);
		oled_bar(0, 42, 128, 10, pct);
	}
	oled_text(0, 55, "BOOT=Stop Lock");
	oled_flush();
}

#else
/* ============================================================================
 *  LilyGO T-Deck / T-Deck Plus: ST7789 320x240 Color Cyber-HUD + Trackball + KB
 * ============================================================================ */
#define TD_PWR_PIN   10
#define TD_SPI_SCK   40
#define TD_SPI_MOSI  41
#define TD_SPI_MISO  38
#define TD_TFT_CS    12
#define TD_TFT_DC    11
#define TD_TFT_BL    42
#define TD_SD_CS     39
#define TD_LORA_CS   9
#define TD_I2C_SDA   18
#define TD_I2C_SCL   8
#define TD_KB_ADDR   0x55
#define TD_TB_UP     3
#define TD_TB_DN     15
#define TD_TB_LT     1
#define TD_TB_RT     2
#define TD_TB_CLK    0

/* RGB565 big-endian (byte-swapped for SPI ST7789) RayScout Brand Palette */
static inline uint16_t bswap16(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
#define RGB565(r,g,b) bswap16((uint16_t)((((r)&0xF8)<<8)|(((g)&0xFC)<<3)|((b)>>3)))

#define COL_BG      RGB565(7, 11, 18)
#define COL_BAR     RGB565(12, 20, 32)
#define COL_CARD    RGB565(17, 25, 38)
#define COL_CARD_HI RGB565(24, 42, 66)
#define COL_BORDER  RGB565(35, 54, 77)
#define COL_CYAN    RGB565(56, 189, 248)
#define COL_GREEN   RGB565(34, 197, 94)
#define COL_AMBER   RGB565(245, 158, 11)
#define COL_RED     RGB565(239, 68, 68)
#define COL_TEXT    RGB565(241, 245, 249)
#define COL_MUTED   RGB565(130, 148, 170)

static spi_device_handle_t s_spi;
static i2c_master_bus_handle_t s_i2c_bus;
static i2c_master_dev_handle_t s_kb_dev;
static bool s_kb_ok;
static uint16_t s_strip[320 * 4]; /* 2.5 KB strip buffer -> maximizes internal heap for LTE FFTs! */
static uint8_t s_prev_up = 1, s_prev_dn = 1, s_prev_lt = 1, s_prev_rt = 1, s_prev_clk = 1;
static int64_t s_last_tb_ms;

static void tft_cmd(uint8_t cmd, const uint8_t *data, size_t len)
{
	spi_transaction_t t;
	memset(&t, 0, sizeof(t));
	t.length = 8;
	t.tx_buffer = &cmd;
	gpio_set_level(TD_TFT_DC, 0);
	spi_device_polling_transmit(s_spi, &t);
	if (data && len > 0) {
		memset(&t, 0, sizeof(t));
		t.length = len * 8;
		t.tx_buffer = data;
		gpio_set_level(TD_TFT_DC, 1);
		spi_device_polling_transmit(s_spi, &t);
	}
}

static void tft_win(int x0, int y0, int x1, int y1)
{
	uint8_t ca[4] = {(uint8_t)(x0 >> 8), (uint8_t)x0, (uint8_t)(x1 >> 8), (uint8_t)x1};
	uint8_t ra[4] = {(uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)(y1 >> 8), (uint8_t)y1};
	tft_cmd(0x2A, ca, 4);
	tft_cmd(0x2B, ra, 4);
	tft_cmd(0x2C, NULL, 0);
	gpio_set_level(TD_TFT_DC, 1);
}

static void tft_push(const uint16_t *px, size_t count)
{
	spi_transaction_t t;
	memset(&t, 0, sizeof(t));
	t.length = count * 16;
	t.tx_buffer = px;
	spi_device_polling_transmit(s_spi, &t);
}

static void tft_fill(int x, int y, int w, int h, uint16_t col)
{
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > 320) w = 320 - x;
	if (y + h > 240) h = 240 - y;
	if (w <= 0 || h <= 0) return;

	tft_win(x, y, x + w - 1, y + h - 1);
	size_t max_px = sizeof(s_strip) / sizeof(s_strip[0]);
	size_t chunk = (size_t)w * (size_t)h;
	if (chunk > max_px) chunk = max_px;
	for (size_t i = 0; i < chunk; i++) s_strip[i] = col;

	size_t rem = (size_t)w * (size_t)h;
	while (rem > 0) {
		size_t n = rem > chunk ? chunk : rem;
		tft_push(s_strip, n);
		rem -= n;
	}
}

static void tft_rect(int x, int y, int w, int h, uint16_t col)
{
	tft_fill(x, y, w, 1, col);
	tft_fill(x, y + h - 1, w, 1, col);
	tft_fill(x, y, 1, h, col);
	tft_fill(x + w - 1, y, 1, h, col);
}

static void tft_text(int x, int y, const char *s, uint16_t fg, uint16_t bg, int scale)
{
	if (scale < 1) scale = 1;
	if (scale > 2) scale = 2;
	int cw = 6 * scale, ch = 8 * scale;
	while (*s && x + cw <= 320) {
		unsigned c = (unsigned char)*s++;
		if (c < 0x20 || c > 0x7E) c = '?';
		const uint8_t *g = k_font5x7[c - 0x20];
		for (int py = 0; py < ch; py++) {
			int gy = py / scale;
			for (int px = 0; px < cw; px++) {
				int gx = px / scale;
				bool on = (gx < 5 && gy < 7) ? (((g[gx] >> gy) & 1) != 0) : false;
				s_strip[py * cw + px] = on ? fg : bg;
			}
		}
		tft_win(x, y, x + cw - 1, y + ch - 1);
		tft_push(s_strip, (size_t)cw * (size_t)ch);
		x += cw;
	}
}

void rs_hw_init(void)
{
	/* Power on T-Deck peripherals first! */
	gpio_config_t pwr = {.pin_bit_mask = (1ULL << TD_PWR_PIN) | (1ULL << TD_TFT_BL) | (1ULL << TD_TFT_DC) |
					     (1ULL << TD_SD_CS) | (1ULL << TD_LORA_CS),
			     .mode = GPIO_MODE_OUTPUT};
	gpio_config(&pwr);
	gpio_set_level(TD_PWR_PIN, 1);
	gpio_set_level(TD_SD_CS, 1);
	gpio_set_level(TD_LORA_CS, 1);
	gpio_set_level(TD_TFT_BL, 1);
	vTaskDelay(pdMS_TO_TICKS(80));

	/* Trackball + center click inputs */
	gpio_config_t tb = {.pin_bit_mask = (1ULL << TD_TB_UP) | (1ULL << TD_TB_DN) | (1ULL << TD_TB_LT) |
					    (1ULL << TD_TB_RT) | (1ULL << TD_TB_CLK),
			    .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
	gpio_config(&tb);
	s_prev_up  = (uint8_t)gpio_get_level(TD_TB_UP);
	s_prev_dn  = (uint8_t)gpio_get_level(TD_TB_DN);
	s_prev_lt  = (uint8_t)gpio_get_level(TD_TB_LT);
	s_prev_rt  = (uint8_t)gpio_get_level(TD_TB_RT);
	s_prev_clk = (uint8_t)gpio_get_level(TD_TB_CLK);

	/* ST7789 SPI2 display */
	spi_bus_config_t bcfg = {
		.mosi_io_num = TD_SPI_MOSI, .miso_io_num = TD_SPI_MISO, .sclk_io_num = TD_SPI_SCK,
		.quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = sizeof(s_strip)
	};
	spi_bus_initialize(SPI2_HOST, &bcfg, SPI_DMA_CH_AUTO);
	spi_device_interface_config_t dcfg = {
		.clock_speed_hz = 40 * 1000 * 1000, .mode = 0, .spics_io_num = TD_TFT_CS, .queue_size = 4
	};
	spi_bus_add_device(SPI2_HOST, &dcfg, &s_spi);

	tft_cmd(0x01, NULL, 0); /* SWRESET */
	vTaskDelay(pdMS_TO_TICKS(120));
	tft_cmd(0x11, NULL, 0); /* SLPOUT */
	vTaskDelay(pdMS_TO_TICKS(120));
	uint8_t colmod = 0x55; tft_cmd(0x3A, &colmod, 1); /* 16-bit RGB565 */
	uint8_t madctl = 0x60; tft_cmd(0x36, &madctl, 1); /* Landscape 320x240 */
	tft_cmd(0x21, NULL, 0); /* INVON (required for T-Deck IPS panel) */
	tft_cmd(0x29, NULL, 0); /* DISPON */
	tft_fill(0, 0, 320, 240, COL_BG);

	/* I2C QWERTY keyboard @ 0x55 */
	i2c_master_bus_config_t icfg = {
		.i2c_port = I2C_NUM_0, .sda_io_num = TD_I2C_SDA, .scl_io_num = TD_I2C_SCL,
		.clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = true
	};
	if (i2c_new_master_bus(&icfg, &s_i2c_bus) == ESP_OK) {
		i2c_device_config_t kcfg = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = TD_KB_ADDR, .scl_speed_hz = 100000};
		if (i2c_master_bus_add_device(s_i2c_bus, &kcfg, &s_kb_dev) == ESP_OK) s_kb_ok = true;
	}
}

bool rs_hw_has_display(void) { return true; }
bool rs_hw_boot_held(void)   { return gpio_get_level(TD_TB_CLK) == 0; }
void rs_hw_led(bool on)      { (void)on; }

int rs_hw_poll_key(void)
{
	/* Check LilyGO I2C keyboard first */
	if (s_kb_ok) {
		uint8_t ch = 0;
		if (i2c_master_receive(s_kb_dev, &ch, 1, 15) == ESP_OK && ch != 0 && ch != 0xFF) {
			if (ch == 's' || ch == 'S') return RS_KEY_SCAN;
			if (ch == 'l' || ch == 'L') return RS_KEY_LOCK;
			if (ch == 'b' || ch == 'B') return RS_KEY_BAND;
			if (ch == 'm' || ch == 'M') return RS_KEY_MODE;
			if (ch == 'u' || ch == 'U') return RS_KEY_UPLOAD;
			if (ch == 'c' || ch == 'C') return RS_KEY_SETUP;
			if (ch == 'r' || ch == 'R') return RS_KEY_RAYSCOUT;
			if (ch == '\r' || ch == '\n') return RS_KEY_SELECT;
			if (ch == 0x1B || ch == 0x08 || ch == 0x7F || ch == 'q' || ch == 'Q') return RS_KEY_BACK;
			if (ch == 'j' || ch == 'J') return RS_KEY_DOWN;
			if (ch == 'k' || ch == 'K') return RS_KEY_UP;
		}
	}
	int64_t now = esp_timer_get_time() / 1000;
	uint8_t u = (uint8_t)gpio_get_level(TD_TB_UP);
	uint8_t d = (uint8_t)gpio_get_level(TD_TB_DN);
	uint8_t l = (uint8_t)gpio_get_level(TD_TB_LT);
	uint8_t r = (uint8_t)gpio_get_level(TD_TB_RT);
	uint8_t c = (uint8_t)gpio_get_level(TD_TB_CLK);
	int out = RS_KEY_NONE;
	if ((now - s_last_tb_ms) > 150) {
		if (u != s_prev_up)        { out = RS_KEY_UP;     s_last_tb_ms = now; }
		else if (d != s_prev_dn)   { out = RS_KEY_DOWN;   s_last_tb_ms = now; }
		else if (l != s_prev_lt)   { out = RS_KEY_BACK;   s_last_tb_ms = now; }
		else if (r != s_prev_rt)   { out = RS_KEY_BAND;   s_last_tb_ms = now; }
		else if (c == 0 && s_prev_clk == 1) { out = RS_KEY_SELECT; s_last_tb_ms = now; }
	}
	s_prev_up = u; s_prev_dn = d; s_prev_lt = l; s_prev_rt = r; s_prev_clk = c;
	return out;
}

void rs_ui_splash(const char *subtitle)
{
	tft_fill(0, 0, 320, 240, COL_BG);
	tft_fill(16, 28, 288, 184, COL_CARD);
	tft_rect(16, 28, 288, 184, COL_CYAN);
	tft_text(36, 52, "RAYSCOUT LTE SDR", COL_CYAN, COL_CARD, 2);
	tft_text(42, 86, "Passive 4G Cell Scanner", COL_GREEN, COL_CARD, 1);
	tft_text(42, 106, "Powered by NoModem (RX-Only)", COL_MUTED, COL_CARD, 1);
	tft_text(42, 126, "No SIM Card  |  No Modem Chip", COL_TEXT, COL_CARD, 1);
	tft_text(42, 146, "1840 - 2690 MHz Mid-Band LTE", COL_AMBER, COL_CARD, 1);
	if (subtitle) tft_text(42, 178, subtitle, COL_CYAN, COL_CARD, 1);
}

void rs_ui_status(const char *title, const char *line1, const char *line2, const char *line3)
{
	tft_fill(0, 0, 320, 240, COL_BG);
	tft_fill(0, 0, 320, 26, COL_BAR);
	tft_fill(0, 26, 320, 1, COL_BORDER);
	if (title) tft_text(10, 6, title, COL_CYAN, COL_BAR, 2);
	tft_fill(14, 46, 292, 148, COL_CARD);
	tft_rect(14, 46, 292, 148, COL_BORDER);
	if (line1) tft_text(24, 66, line1, COL_TEXT, COL_CARD, 1);
	if (line2) tft_text(24, 98, line2, COL_GREEN, COL_CARD, 1);
	if (line3) tft_text(24, 130, line3, COL_AMBER, COL_CARD, 1);
}

void rs_ui_setup_portal(const char *ssid, const char *wpa2_pass, const char *status_line)
{
	char line[64];
	tft_fill(0, 0, 320, 240, COL_BG);
	tft_fill(0, 0, 320, 26, COL_BAR);
	tft_text(10, 6, "RAYSCOUT LTE // SETUP", COL_CYAN, COL_BAR, 2);
	tft_fill(14, 38, 292, 152, COL_CARD);
	tft_rect(14, 38, 292, 152, COL_CYAN);
	tft_text(24, 50, "1. Join WPA2 Wi-Fi network:", COL_MUTED, COL_CARD, 1);
	tft_text(24, 66, ssid ? ssid : RS_SETUP_AP_SSID, COL_GREEN, COL_CARD, 2);
	snprintf(line, sizeof(line), "PASS: %.32s", wpa2_pass ? wpa2_pass : "");
	tft_text(24, 92, line, COL_AMBER, COL_CARD, 2);
	tft_text(24, 124, "2. Open browser (configure Orbic/Band):", COL_MUTED, COL_CARD, 1);
	tft_text(24, 140, "http://192.168.4.1", COL_CYAN, COL_CARD, 2);
	if (status_line) tft_text(16, 206, status_line, COL_TEXT, COL_BG, 1);
}

void rs_ui_scan_view(int32_t cur_khz, int pct, bool scanning, const struct cell *cells, int ncells,
		     int sel_idx, int32_t xtal_ppb, bool xtal_stored, const char *hub_status)
{
	char buf[96];
	/* Top header bar */
	tft_fill(0, 0, 320, 24, COL_BAR);
	tft_fill(0, 24, 320, 1, COL_BORDER);
	snprintf(buf, sizeof(buf), "LTE SDR | %.20s", rs_preset_name(g_rs_cfg.preset));
	tft_text(8, 8, buf, COL_CYAN, COL_BAR, 1);
	snprintf(buf, sizeof(buf), "%s %.16s", g_rs_cfg.hub_enabled ? "HUB" : "SOLO", hub_status ? hub_status : "");
	tft_text(218, 8, buf, g_rs_cfg.hub_enabled ? COL_GREEN : COL_AMBER, COL_BAR, 1);

	/* Progress / telemetry strip */
	tft_fill(0, 25, 320, 30, COL_BG);
	if (scanning && cur_khz > 0) {
		snprintf(buf, sizeof(buf), "SWEEP %ld.%ld MHz  (%d%%)  TOWERS: %d",
			 (long)(cur_khz / 1000), (long)(cur_khz % 1000 / 100), pct, ncells);
		tft_text(8, 29, buf, COL_GREEN, COL_BG, 1);
	} else {
		snprintf(buf, sizeof(buf), "IDLE  TOWERS:%d  XTAL:%ldppb(%s)",
			 ncells, (long)xtal_ppb, xtal_stored ? "OK" : "CAL");
		tft_text(8, 29, buf, COL_TEXT, COL_BG, 1);
	}
	tft_fill(8, 42, 304, 8, COL_CARD);
	tft_rect(8, 42, 304, 8, COL_BORDER);
	if (pct > 0) {
		int fw = 302 * (pct > 100 ? 100 : pct) / 100;
		tft_fill(9, 43, fw, 6, scanning ? COL_CYAN : COL_GREEN);
	}

	/* Tower list area (y=56..218 -> 5 cards of 30 px each) */
	tft_fill(0, 55, 320, 165, COL_BG);
	if (ncells <= 0) {
		tft_fill(14, 86, 292, 82, COL_CARD);
		tft_rect(14, 86, 292, 82, COL_BORDER);
		tft_text(32, 106, scanning ? "Sweeping LTE mid-band spectrum..." : "No mid-band LTE cells detected yet.", COL_CYAN, COL_CARD, 1);
		tft_text(32, 128, "Tip: move near window or press [B] Band", COL_MUTED, COL_CARD, 1);
		tft_text(32, 146, "Press [S] to rescan | [C] Wi-Fi Setup", COL_MUTED, COL_CARD, 1);
	} else {
		if (sel_idx < 0) sel_idx = 0;
		if (sel_idx >= ncells) sel_idx = ncells - 1;
		int start = (sel_idx >= 5) ? (sel_idx - 4) : 0;
		for (int row = 0; row < 5 && (start + row) < ncells; row++) {
			int idx = start + row;
			const struct cell *c = &cells[idx];
			int y = 58 + row * 32;
			bool sel = (idx == sel_idx);
			int anom = rs_raw_cell_anomaly(c);
			uint16_t bg = sel ? COL_CARD_HI : COL_CARD;
			uint16_t bd = (anom == RS_ANOM_ROGUE) ? COL_RED : (anom == RS_ANOM_BARRED ? COL_AMBER : (sel ? COL_CYAN : COL_BORDER));
			tft_fill(8, y, 304, 29, bg);
			tft_rect(8, y, 304, 29, bd);

			const char *car = (c->sib1 && c->si.nplmn > 0)
				? rs_carrier_name((uint16_t)c->si.plmn[0].mcc, (uint16_t)c->si.plmn[0].mnc)
				: (c->nprb ? "LTE-MIB" : "LTE-PSS");
			snprintf(buf, sizeof(buf), "B%-2d %ld.%ldMHz PCI:%-3d %-10.10s",
				 band_of_raw(c), (long)(c->khz / 1000), (long)(c->khz % 1000 / 100), c->pci, car);
			tft_text(14, y + 4, buf, anom == RS_ANOM_ROGUE ? COL_RED : COL_TEXT, bg, 1);

			if (anom == RS_ANOM_ROGUE) {
				tft_text(258, y + 4, "ROGUE!", COL_RED, bg, 1);
			} else if (anom == RS_ANOM_BARRED) {
				tft_text(262, y + 4, "BARRED", COL_AMBER, bg, 1);
			} else {
				snprintf(buf, sizeof(buf), "SNR:%4.1f", c->snr_db);
				tft_text(256, y + 4, buf, c->snr_db >= 6.0f ? COL_GREEN : COL_CYAN, bg, 1);
			}

			if (c->sib1 && c->si.nplmn > 0) {
				int mw = (c->si.plmn[0].mnc_digits == 3) ? 3 : 2;
				snprintf(buf, sizeof(buf), "PLMN:%03d-%0*d TAC:%-5u CID:%-9u %+.0fdB",
					 c->si.plmn[0].mcc, mw, c->si.plmn[0].mnc,
					 c->si.tac, c->si.cell_id, c->signal_db);
			} else {
				snprintf(buf, sizeof(buf), "BW:%dPRB Ports:%d Sig:%.1fdB CFO:%+.0fHz",
					 c->nprb, c->ports, c->signal_db, c->cfo_hz);
			}
			tft_text(14, y + 16, buf, COL_MUTED, bg, 1);
		}
	}

	/* Footer shortcut bar */
	tft_fill(0, 220, 320, 20, COL_BAR);
	tft_fill(0, 220, 320, 1, COL_BORDER);
	tft_text(4, 226, "[S]can [L]ock [B]and [M]ode [R]ayOS [C]fg", COL_MUTED, COL_BAR, 1);
}

void rs_ui_lock_view(int32_t khz, bool found, int pci, float signal_db, float snr_db, float cfo_hz, bool image)
{
	char buf[96];
	tft_fill(0, 0, 320, 240, COL_BG);
	tft_fill(0, 0, 320, 26, COL_BAR);
	snprintf(buf, sizeof(buf), "SIGNAL LOCK // %ld.%ld MHz", (long)(khz / 1000), (long)(khz % 1000 / 100));
	tft_text(10, 8, buf, COL_CYAN, COL_BAR, 1);

	tft_fill(14, 38, 292, 162, COL_CARD);
	tft_rect(14, 38, 292, 162, found && !image ? COL_GREEN : COL_AMBER);
	if (!found) {
		tft_text(50, 108, "No LTE cell locked...", COL_AMBER, COL_CARD, 1);
	} else if (image) {
		tft_text(36, 108, "RF image (16/32/48 MHz away)", COL_AMBER, COL_CARD, 1);
	} else {
		snprintf(buf, sizeof(buf), "PCI %-3d", pci);
		tft_text(24, 52, buf, COL_TEXT, COL_CARD, 2);
		snprintf(buf, sizeof(buf), "SNR %5.1f dB", snr_db);
		tft_text(140, 52, buf, snr_db >= 6.0f ? COL_GREEN : COL_CYAN, COL_CARD, 2);

		snprintf(buf, sizeof(buf), "SIG: %.1f dB (rel)   CFO: %+.0f Hz", signal_db, cfo_hz);
		tft_text(24, 90, buf, COL_MUTED, COL_CARD, 1);

		/* Live SNR bar */
		tft_fill(24, 118, 272, 28, COL_BG);
		tft_rect(24, 118, 272, 28, COL_BORDER);
		int pct = (int)((snr_db + 2.0f) * 4.5f);
		if (pct < 0) pct = 0;
		if (pct > 100) pct = 100;
		int fw = 270 * pct / 100;
		uint16_t bar_col = snr_db >= 10.0f ? COL_GREEN : (snr_db >= 4.0f ? COL_CYAN : COL_AMBER);
		if (fw > 0) tft_fill(25, 119, fw, 26, bar_col);
		tft_text(24, 160, "Aim antenna for peak SNR bar!", COL_TEXT, COL_CARD, 1);
	}
	tft_fill(0, 220, 320, 20, COL_BAR);
	tft_text(56, 226, "Press any key or Click to exit", COL_MUTED, COL_BAR, 1);
}
#endif
