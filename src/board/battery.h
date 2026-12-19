#pragma once

// Battery voltage on BAT_ADC_PIN (1:2 divider). The board has no charge-status or USB-sense pin,
// so voltage is the only signal. With no cell fitted the reading is the charger output (~4.2-4.3 V).
// The development unit has a 3000 mAh LiPo fitted (2026-12-18).

namespace battery {

void begin();
void loop();      // samples once a second, lightly smoothed
float voltage();  // volts
// Rough state of charge from a resting 1-cell LiPo curve (0-100). Reads high while USB is charging.
int percent();
// While loaded (radio on, job running) the percentage holds the last quiet reading, so a sagging cell
// under load does not make it jump; voltage() always follows the cell.
void set_loaded(bool loaded);
float quiet_voltage();

}  // namespace battery
