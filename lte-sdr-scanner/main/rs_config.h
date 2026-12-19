/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef RS_CONFIG_H_
#define RS_CONFIG_H_

#include <stdbool.h>
#include <stdint.h>
#include "scan.h"

#define RS_SETUP_AP_SSID         "RayScout-LTE-Setup"
#define RS_DEFAULT_SETUP_AP_PASS "rayscout"
#define RS_DEFAULT_HUB_URL       "http://192.168.1.1:8090/api/v1/ingest"

enum rs_band_preset {
	RS_PRESET_US  = 0, /* US mid-band: B2/B25 (1930-1995), B4/B66 (2110-2180), B30 (2350-2360) */
	RS_PRESET_EU  = 1, /* EU/Global: B3 (1840-1880), B1 (2110-2170), B7 (2620-2690) */
	RS_PRESET_ALL = 2, /* Full ESP32-S3 FDD range (1840-2690 MHz) */
};

enum rs_boot_phase {
	RS_PHASE_SCAN   = 0,
	RS_PHASE_UPLOAD = 1,
	RS_PHASE_SETUP  = 2,
};

enum rs_anomaly_level {
	RS_ANOM_NONE   = 0,
	RS_ANOM_BARRED = 1, /* WARN: SIB1 cellBarred=true */
	RS_ANOM_ROGUE  = 2, /* HIGH: Test/Lab PLMN (MCC 001 or 999) */
};

typedef struct {
	char ssid[33];
	char pass[65];
	char ap_pass[65];
	char hub_url[128];
	char node_id[33];
	uint8_t preset;    /* enum rs_band_preset */
	bool hub_enabled;  /* true = upload to Orbic Hub after each sweep */
} rs_config_t;

/* Compact cell record (~40 bytes) stored in RTC_NOINIT_ATTR across soft reboot (1.3 KB total for 32 cells). */
typedef struct {
	int32_t khz;
	int16_t pci;
	uint8_t band;
	uint8_t nprb;
	uint8_t ports;
	uint8_t flags;     /* bit0=sib1, bit1=barred, bit2=tdd */
	int16_t sig_x10;   /* signal_db * 10 */
	int16_t snr_x10;   /* snr_db * 10 */
	int32_t cfo_hz;
	uint16_t mcc;
	uint16_t mnc;
	uint8_t mnc_digits;
	uint8_t _pad;
	uint16_t tac;
	uint32_t cell_id;
} rs_cell_wire_t;

typedef struct {
	uint32_t magic;
	uint32_t phase;
	uint32_t sweep_count;
	int32_t last_upload_code; /* 0=none, 200=ok, <0=err */
	uint32_t ncells;
	rs_cell_wire_t cells[SCAN_CELLS_MAX];
	uint32_t crc;
} rs_rtc_state_t;

extern rs_config_t g_rs_cfg;

void rs_config_load(void);
void rs_config_save(void);
bool rs_config_has_wifi(void);
bool rs_config_has_saved_pass(void);

bool rs_rtc_load(rs_rtc_state_t *out);
void rs_rtc_save(const rs_rtc_state_t *st);
void rs_rtc_clear(void);
void rs_cell_to_wire(const struct cell *in, rs_cell_wire_t *out);

const char *rs_preset_name(uint8_t preset);
int rs_preset_ranges(uint8_t preset, int32_t out_ranges[5][2]);
const char *rs_carrier_name(uint16_t mcc, uint16_t mnc);
int rs_cell_anomaly(const rs_cell_wire_t *c);
int rs_raw_cell_anomaly(const struct cell *c);

#endif /* RS_CONFIG_H_ */
