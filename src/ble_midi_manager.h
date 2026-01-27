#ifndef BLE_MIDI_MANAGER_H
#define BLE_MIDI_MANAGER_H

#include <Arduino.h>

void setup_ble_midi();
void loop_ble_midi();
void update_note_ui(int note_idx, bool on);

// New functions for sending MIDI
void ble_midi_send_note_on(uint8_t channel, uint8_t note, uint8_t velocity);
void ble_midi_send_note_off(uint8_t channel, uint8_t note, uint8_t velocity);
void ble_midi_send_cc(uint8_t channel, uint8_t controller, uint8_t value);

#endif
