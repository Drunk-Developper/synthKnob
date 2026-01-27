#ifndef DRUM_SEQUENCER_H
#define DRUM_SEQUENCER_H

#include "lvgl.h"
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    DRUM_SOUND_KICK,
    DRUM_SOUND_SNARE,
    DRUM_SOUND_HH,
    DRUM_SOUND_CLAP,
    DRUM_SOUND_COUNT
} drum_sound_t;

void drum_sequencer_init(void);
void drum_sequencer_create_ui(lv_obj_t *parent);
void drum_sequencer_update_ui(void);
float drum_sequencer_audio_step(void); // Called from audio task
void drum_sequencer_tick(void); // Called periodically for timing

// Control functions
void drum_set_num_points(int num);
void drum_set_offset(int offset);
void drum_set_bpm(int bpm);
void drum_set_sound(drum_sound_t sound);
void drum_set_volume(int volume);
void drum_toggle_play(void);
void drum_sequencer_on_encoder(int delta);

#ifdef __cplusplus
}
#endif

#endif // DRUM_SEQUENCER_H
