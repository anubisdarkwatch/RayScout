/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef RS_DISPLAY_H_
#define RS_DISPLAY_H_

#include <stdbool.h>
#include <stdint.h>
#include "rs_config.h"

/* Unified input events across XIAO (BOOT button) and T-Deck (Trackball + QWERTY). */
enum rs_key {
	RS_KEY_NONE = 0,
	RS_KEY_UP,
	RS_KEY_DOWN,
	RS_KEY_SELECT,   /* Click / Enter / XIAO short press */
	RS_KEY_SCAN,     /* 's' */
	RS_KEY_LOCK,     /* 'l' */
	RS_KEY_BAND,     /* 'b' */
	RS_KEY_MODE,     /* 'm' */
	RS_KEY_UPLOAD,   /* 'u' */
	RS_KEY_SETUP,    /* 'c' */
	RS_KEY_RAYSCOUT, /* 'r' (return to RayScout OS on Dual-Boot T-Deck) */
	RS_KEY_BACK,     /* Esc / Backspace / Left */
};

void rs_hw_init(void);
bool rs_hw_has_display(void);
bool rs_hw_boot_held(void);
void rs_hw_led(bool on);
int  rs_hw_poll_key(void);

void rs_ui_splash(const char *subtitle);
void rs_ui_status(const char *title, const char *line1, const char *line2, const char *line3);
void rs_ui_setup_portal(const char *ssid, const char *wpa2_pass, const char *status_line);
void rs_ui_scan_view(int32_t cur_khz, int pct, bool scanning, const struct cell *cells, int ncells,
		     int sel_idx, int32_t xtal_ppb, bool xtal_stored, const char *hub_status);
void rs_ui_lock_view(int32_t khz, bool found, int pci, float signal_db, float snr_db, float cfo_hz, bool image);

#endif /* RS_DISPLAY_H_ */
