#ifndef AUDIO_BSP_H
#define AUDIO_BSP_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void audio_bsp_init(void);
int volume_adjustment(uint8_t vol);

// Synth Control
void set_synth_frequency(float freq);
void set_synth_cutoff(uint16_t val);    // 0-100
void set_synth_resonance(uint16_t val); // 0-100
void set_synth_lfo_rate(uint16_t val);  // 0-100
void set_synth_lfo_depth(uint16_t val); // 0-100
void set_synth_waveform(uint16_t val);  // 0-100 (0=Saw, 100=Square)
void set_synth_volume(uint16_t val);    // 0-100

// ADSR Control
void set_synth_attack(uint16_t val);    // 0-100
void set_synth_decay(uint16_t val);     // 0-100
void set_synth_sustain(uint16_t val);   // 0-100
void set_synth_release(uint16_t val);   // 0-100
void set_synth_gate(bool gate);

#ifdef __cplusplus
}
#endif

#endif
