/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef RS_WIFI_PORTAL_H_
#define RS_WIFI_PORTAL_H_

#include "rs_config.h"

/* Runs ONLY in Boot Phase 1 BEFORE esp_sdr_init() is ever called!
 * Launches WPA2-protected RayScout-LTE-Setup AP + HTTP config form, saves to NVS, and returns. */
void rs_run_wpa2_setup_portal(void);

/* Runs ONLY in Boot Phase 1 BEFORE esp_sdr_init() is ever called!
 * Connects to Orbic Wi-Fi, POSTs scanned LTE cells to /api/v1/ingest, and returns HTTP status (200=ok, <0=err). */
int rs_upload_cells_to_hub(const rs_cell_wire_t *cells, int ncells);

#endif /* RS_WIFI_PORTAL_H_ */
