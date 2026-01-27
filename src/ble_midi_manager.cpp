#include "ble_midi_manager.h"
#include <BLEMidi.h>
#include "audio_bsp.h"
#include <math.h>

void onNoteOn(uint8_t channel, uint8_t note, uint8_t velocity, uint16_t timestamp) {
    if (velocity > 0) {
        float freq = 440.0 * pow(2.0, (note - 69) / 12.0);
        set_synth_frequency(freq);
        set_synth_gate(true);
        update_note_ui(note % 12, true);
        Serial.printf("BLE Note On: %d (%.2f Hz)\n", note, freq);
    } else {
        set_synth_gate(false);
        update_note_ui(note % 12, false);
        Serial.printf("BLE Note Off (Vel 0): %d\n", note);
    }
}

void onNoteOff(uint8_t channel, uint8_t note, uint8_t velocity, uint16_t timestamp) {
    set_synth_gate(false);
    update_note_ui(note % 12, false);
    Serial.printf("BLE Note Off: %d\n", note);
}

void onConnect() {
    Serial.println("BLE MIDI Connected");
}

void onDisconnect() {
    Serial.println("BLE MIDI Disconnected");
}

void setup_ble_midi() {
    BLEMidiServer.begin("SynthKnob");
    BLEMidiServer.setOnConnectCallback(onConnect);
    BLEMidiServer.setOnDisconnectCallback(onDisconnect);
    BLEMidiServer.setNoteOnCallback(onNoteOn);
    BLEMidiServer.setNoteOffCallback(onNoteOff);
}

void loop_ble_midi() {
    // No periodic task needed for this library
}

void ble_midi_send_note_on(uint8_t channel, uint8_t note, uint8_t velocity) {
    if (BLEMidiServer.isConnected()) {
        BLEMidiServer.noteOn(channel, note, velocity);
    }
}

void ble_midi_send_note_off(uint8_t channel, uint8_t note, uint8_t velocity) {
    if (BLEMidiServer.isConnected()) {
        BLEMidiServer.noteOff(channel, note, velocity);
    }
}

void ble_midi_send_cc(uint8_t channel, uint8_t controller, uint8_t value) {
    if (BLEMidiServer.isConnected()) {
        BLEMidiServer.controlChange(channel, controller, value);
    }
}
