#ifndef BLE_MIDI_MANAGER_H
#define BLE_MIDI_MANAGER_H

#include <Arduino.h>

void setup_ble_midi();
void loop_ble_midi();
void update_note_ui(int note_idx, bool on);

#endif
