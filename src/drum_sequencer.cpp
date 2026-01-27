#include "drum_sequencer.h"
#include <math.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "ble_midi_manager.h"

// --- Constants ---
#define SAMPLE_RATE 44100
#define MAX_STEPS 64
#define UI_RADIUS 140
#define UI_CENTER_X 180
#define UI_CENTER_Y 180
#define NUM_LAYERS 4
#define NUM_PARAMS 8

// --- State ---
typedef struct {
    int num_points; // 0 to 64
    int offset;
    drum_sound_t sound;
    uint32_t color;
    uint8_t volume; // 0 to 127
    
    // Audio State
    float phase;
    float env;
    float noise_state;
} drum_layer_t;

static drum_layer_t layers[NUM_LAYERS] = {
    {0, 0, DRUM_SOUND_KICK, 0xFF0000, 100, 0.0f, 0.0f, 0.0f}, // Kick (Red)
    {0, 4, DRUM_SOUND_SNARE, 0x0000FF, 100, 0.0f, 0.0f, 0.0f}, // Snare (Blue)
    {0, 8, DRUM_SOUND_HH, 0xFFFF00, 100, 0.0f, 0.0f, 0.0f},    // HH (Yellow)
    {0, 12, DRUM_SOUND_CLAP, 0x00FF00, 100, 0.0f, 0.0f, 0.0f}  // Clap (Green)
};

static int selected_layer_idx = 0; // 0..3
static int current_bpm = 90;
static int sequence_length = 16;
static bool is_playing = false;
static int current_step = 0;
static int selected_param_idx = 0; // 0: Layer, 1: Shape, 2: Offset, 3: Sound, 4: Color, 5: BPM, 6: Steps, 7: Volume
static int reset_mode_param_idx = -1; // -1: None, 0-6: Parameter index in reset mode
static uint32_t press_start_time = 0;

// Audio State
static uint32_t samples_per_step = 0;
static uint32_t sample_counter = 0;

// UI Objects
static lv_obj_t *bg_obj;
static lv_obj_t *step_leds[MAX_STEPS];
static lv_obj_t *play_btn;
static lv_obj_t *play_label;
static lv_obj_t *param_btns[NUM_PARAMS];
static lv_obj_t *lines[NUM_LAYERS][MAX_STEPS]; // Lines for all layers
static lv_point_t line_points[NUM_LAYERS][MAX_STEPS][2]; 
static lv_point_t last_line_points[NUM_LAYERS][2];

// Mutex for thread safety between UI and Audio
static SemaphoreHandle_t mutex = NULL;

// MIDI CC Map
const uint8_t drum_cc_map[NUM_PARAMS] = {
    20, // Layer
    21, // Points
    22, // Offset
    23, // Sound
    24, // Color
    25, // BPM
    26, // Steps
    27  // Volume
};

// MIDI Note Map (Kick, Snare, HH, Clap)
const uint8_t drum_note_map[4] = {36, 38, 42, 39};

// --- Helper Functions ---

static bool is_step_active(int layer_idx, int step) {
    if (step >= sequence_length) return false;
    
    int len = sequence_length;
    int pos = (step - layers[layer_idx].offset + len) % len;
    int k = layers[layer_idx].num_points;

    if (k <= 0) return false;
    if (k >= len) return true;

    // Euclidean rhythm-like distribution:
    // Active if pos is in { floor(i * len / k) | i in 0..k-1 }
    // We can check this by iterating i from 0 to k-1.
    // Since k is small (max 64), this loop is fast enough.
    
    for (int i = 0; i < k; i++) {
        int active_pos = (i * len) / k;
        if (pos == active_pos) return true;
    }
    return false;
}

static void update_samples_per_step() {
    if (current_bpm < 1) current_bpm = 1;
    // 16th notes: 4 steps per beat
    // Steps per second = (BPM * 4) / 60
    // Samples per step = SAMPLE_RATE / Steps per second
    samples_per_step = (uint32_t)((60.0f * SAMPLE_RATE) / (current_bpm * 4.0f));
}

// --- Audio Generation ---

// Simple Noise Generator
static float noise() {
    return ((float)rand() / (float)RAND_MAX) * 2.0f - 1.0f;
}

static void trigger_sound(int layer_idx) {
    layers[layer_idx].phase = 0.0f;
    layers[layer_idx].env = 1.0f;
    // Send MIDI Note On (Channel 9 = MIDI Ch 10)
    ble_midi_send_note_on(9, drum_note_map[layer_idx], 127);
    ble_midi_send_note_off(9, drum_note_map[layer_idx], 0);
}

void handle_drum_note_on(uint8_t note, uint8_t velocity) {
    if (velocity > 0) {
        for(int i=0; i<NUM_LAYERS; i++) {
            if (drum_note_map[i] == note) {
                if (xSemaphoreTake(mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
                    // Trigger sound without sending MIDI back (to avoid loop)
                    // But trigger_sound sends MIDI. 
                    // We need to split it or just set env directly.
                    layers[i].phase = 0.0f;
                    layers[i].env = 1.0f;
                    xSemaphoreGive(mutex);
                }
                break;
            }
        }
    }
}

void handle_drum_cc(uint8_t cc, uint8_t value) {
    int param_idx = -1;
    for(int i=0; i<NUM_PARAMS; i++) {
        if (drum_cc_map[i] == cc) {
            param_idx = i;
            break;
        }
    }

    if (param_idx != -1) {
        if (xSemaphoreTake(mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
            // Map 0-127 to param range
            switch(param_idx) {
                case 0: // Layer 0-3
                    selected_layer_idx = (value * (NUM_LAYERS - 1) / 127);
                    break;
                case 1: // Points 0-64
                    layers[selected_layer_idx].num_points = (value * MAX_STEPS / 127);
                    break;
                case 2: // Offset 0-63
                    layers[selected_layer_idx].offset = (value * (sequence_length - 1) / 127);
                    break;
                case 3: // Sound 0-3
                    layers[selected_layer_idx].sound = (drum_sound_t)(value * (DRUM_SOUND_COUNT - 1) / 127);
                    break;
                case 4: // Color (Hue)
                    {
                        int h = (value * 360 / 127);
                        lv_color_t c = lv_color_hsv_to_rgb(h, 100, 100);
                        layers[selected_layer_idx].color = lv_color_to32(c);
                    }
                    break;
                case 5: // BPM 30-300
                    current_bpm = 30 + (value * 270 / 127);
                    update_samples_per_step();
                    break;
                case 6: // Steps 2-64
                    sequence_length = 2 + (value * 62 / 127);
                    break;
                case 7: // Volume 0-127
                    layers[selected_layer_idx].volume = value;
                    break;
            }
            xSemaphoreGive(mutex);
            drum_sequencer_update_ui();
        }
    }
}

float drum_sequencer_audio_step(void) {
    if (!mutex) return 0.0f;
    
    float output = 0.0f;

    if (is_playing) {
        sample_counter++;
        if (sample_counter >= samples_per_step) {
            sample_counter = 0;
            current_step = (current_step + 1) % sequence_length;
            
            // Check triggers for all layers
            for(int i=0; i<NUM_LAYERS; i++) {
                if (is_step_active(i, current_step)) {
                    trigger_sound(i);
                }
            }
        }
    }

    // Synthesis for each layer
    for(int i=0; i<NUM_LAYERS; i++) {
        float layer_out = 0.0f;
        if (layers[i].env > 0.001f) {
            switch (layers[i].sound) {
                case DRUM_SOUND_KICK:
                    // Frequency sweep 150Hz -> 50Hz
                    {
                        float freq = 50.0f + (100.0f * layers[i].env * layers[i].env);
                        float phase_inc = freq / SAMPLE_RATE;
                        layers[i].phase += phase_inc;
                        if (layers[i].phase > 1.0f) layers[i].phase -= 1.0f;
                        layer_out = sinf(layers[i].phase * 6.28318f) * layers[i].env;
                        layers[i].env *= 0.9995f; // Decay
                    }
                    break;
                case DRUM_SOUND_SNARE:
                    // Tone + Noise
                    {
                        float freq = 200.0f;
                        float phase_inc = freq / SAMPLE_RATE;
                        layers[i].phase += phase_inc;
                        if (layers[i].phase > 1.0f) layers[i].phase -= 1.0f;
                        float tone = sinf(layers[i].phase * 6.28318f);
                        float n = noise();
                        layer_out = (tone * 0.5f + n * 0.5f) * layers[i].env;
                        layers[i].env *= 0.999f; // Decay
                    }
                    break;
                case DRUM_SOUND_HH:
                    // High pass noise
                    {
                        float n = noise();
                        layer_out = n * layers[i].env * 0.5f;
                        layers[i].env *= 0.995f; // Fast Decay
                    }
                    break;
                case DRUM_SOUND_CLAP:
                    // Noise with re-trigger envelope (simplified)
                    {
                        float n = noise();
                        layer_out = n * layers[i].env * 0.6f;
                        layers[i].env *= 0.998f; 
                    }
                    break;
                default:
                    break;
            }
        } else {
            layers[i].env = 0.0f;
        }
        
        // Apply Volume
        layer_out *= (layers[i].volume / 127.0f);
        
        output += layer_out;
    }

    // Soft clipper/Limiter
    if (output > 1.0f) output = 1.0f;
    if (output < -1.0f) output = -1.0f;

    return output;
}

// --- UI Functions ---

static void update_leds() {
    for (int i = 0; i < MAX_STEPS; i++) {
        if (i >= sequence_length) {
            lv_obj_add_flag(step_leds[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_clear_flag(step_leds[i], LV_OBJ_FLAG_HIDDEN);

        // Update position based on sequence_length
        float angle = (i * 360.0f / sequence_length) - 90.0f;
        float rad = angle * 3.14159f / 180.0f;
        int x = UI_CENTER_X + (int)(cos(rad) * UI_RADIUS) - 10;
        int y = UI_CENTER_Y + (int)(sin(rad) * UI_RADIUS) - 10;
        lv_obj_set_pos(step_leds[i], x, y);

        bool active_in_selected = is_step_active(selected_layer_idx, i);
        bool active_in_any = false;
        uint32_t color = layers[selected_layer_idx].color;

        if (!active_in_selected) {
            for(int l=0; l<NUM_LAYERS; l++) {
                if (is_step_active(l, i)) {
                    active_in_any = true;
                    if (!active_in_selected) { 
                        color = layers[l].color; 
                        break; 
                    }
                }
            }
        }

        if (active_in_selected) {
            lv_obj_set_style_bg_color(step_leds[i], lv_color_hex(color), 0);
            lv_obj_set_style_bg_opa(step_leds[i], LV_OPA_COVER, 0);
            lv_obj_set_size(step_leds[i], 20, 20);
            lv_obj_set_style_radius(step_leds[i], 10, 0);
        } else if (active_in_any) {
            lv_obj_set_style_bg_color(step_leds[i], lv_color_hex(color), 0);
            lv_obj_set_style_bg_opa(step_leds[i], LV_OPA_50, 0); // Dim
            lv_obj_set_size(step_leds[i], 12, 12); // Medium
            lv_obj_set_style_radius(step_leds[i], 6, 0);
        } else {
            lv_obj_set_style_bg_color(step_leds[i], lv_color_hex(0x444444), 0); // Inactive Grey
            lv_obj_set_style_bg_opa(step_leds[i], LV_OPA_COVER, 0);
            lv_obj_set_size(step_leds[i], 6, 6); // Small dot
            lv_obj_set_style_radius(step_leds[i], 3, 0);
        }
        
        // Highlight current step
        if (is_playing && i == current_step) {
             lv_obj_set_style_border_color(step_leds[i], lv_color_hex(0xFFFFFF), 0);
             lv_obj_set_style_border_width(step_leds[i], 2, 0);
        } else {
             lv_obj_set_style_border_width(step_leds[i], 0, 0);
        }
    }
}

static void update_lines() {
    // Hide all lines first
    for(int l=0; l<NUM_LAYERS; l++) {
        for(int i=0; i<MAX_STEPS; i++) {
            if (lines[l][i]) {
                lv_obj_add_flag(lines[l][i], LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    for(int l=0; l<NUM_LAYERS; l++) {
        int first_active = -1;
        int prev_active = -1;
        int line_idx = 0;
        
        // Determine style based on selection
        lv_opa_t opa = (l == selected_layer_idx) ? LV_OPA_COVER : LV_OPA_40;
        int width = (l == selected_layer_idx) ? 2 : 1;
        
        // Update line color and style
        for(int i=0; i<MAX_STEPS; i++) {
            if (lines[l][i]) {
                lv_obj_set_style_line_color(lines[l][i], lv_color_hex(layers[l].color), 0);
                lv_obj_set_style_line_opa(lines[l][i], opa, 0);
                lv_obj_set_style_line_width(lines[l][i], width, 0);
            }
        }

        for (int i = 0; i < sequence_length; i++) {
            if (is_step_active(l, i)) {
                if (first_active == -1) first_active = i;
                
                if (prev_active != -1) {
                    // Draw line from prev_active to i
                    lv_point_t p1, p2;
                    
                    float angle1 = (prev_active * 360.0f / sequence_length) - 90.0f;
                    float rad1 = angle1 * 3.14159f / 180.0f;
                    p1.x = UI_CENTER_X + (int)(cos(rad1) * UI_RADIUS);
                    p1.y = UI_CENTER_Y + (int)(sin(rad1) * UI_RADIUS);

                    float angle2 = (i * 360.0f / sequence_length) - 90.0f;
                    float rad2 = angle2 * 3.14159f / 180.0f;
                    p2.x = UI_CENTER_X + (int)(cos(rad2) * UI_RADIUS);
                    p2.y = UI_CENTER_Y + (int)(sin(rad2) * UI_RADIUS);

                    line_points[l][line_idx][0] = p1;
                    line_points[l][line_idx][1] = p2;

                    if (lines[l][line_idx] && line_idx < MAX_STEPS) {
                        lv_line_set_points(lines[l][line_idx], line_points[l][line_idx], 2);
                        lv_obj_clear_flag(lines[l][line_idx], LV_OBJ_FLAG_HIDDEN);
                        line_idx++;
                    }
                }
                prev_active = i;
            }
        }

        // Close the loop
        if (first_active != -1 && prev_active != -1 && first_active != prev_active) {
            lv_point_t p1, p2;
            
            float angle1 = (prev_active * 360.0f / sequence_length) - 90.0f;
            float rad1 = angle1 * 3.14159f / 180.0f;
            p1.x = UI_CENTER_X + (int)(cos(rad1) * UI_RADIUS);
            p1.y = UI_CENTER_Y + (int)(sin(rad1) * UI_RADIUS);

            float angle2 = (first_active * 360.0f / sequence_length) - 90.0f;
            float rad2 = angle2 * 3.14159f / 180.0f;
            p2.x = UI_CENTER_X + (int)(cos(rad2) * UI_RADIUS);
            p2.y = UI_CENTER_Y + (int)(sin(rad2) * UI_RADIUS);

            last_line_points[l][0] = p1;
            last_line_points[l][1] = p2;

            if (lines[l][line_idx] && line_idx < MAX_STEPS) {
                lv_line_set_points(lines[l][line_idx], last_line_points[l], 2);
                lv_obj_clear_flag(lines[l][line_idx], LV_OBJ_FLAG_HIDDEN);
            }
        }
    }
}

static void update_param_buttons() {
    const char* sound_names[] = {"Kick", "Snare", "HH", "Clap"};
    
    // Update Labels
    // 0: Layer
    if (reset_mode_param_idx == 0) lv_label_set_text(lv_obj_get_child(param_btns[0], 0), "RESET");
    else lv_label_set_text_fmt(lv_obj_get_child(param_btns[0], 0), "L%d", selected_layer_idx + 1);
    
    // 1: Shape (Num Points)
    if (reset_mode_param_idx == 1) lv_label_set_text(lv_obj_get_child(param_btns[1], 0), "RESET");
    else lv_label_set_text_fmt(lv_obj_get_child(param_btns[1], 0), "Pts:%d", layers[selected_layer_idx].num_points);
    
    // 2: Offset
    if (reset_mode_param_idx == 2) lv_label_set_text(lv_obj_get_child(param_btns[2], 0), "RESET");
    else lv_label_set_text_fmt(lv_obj_get_child(param_btns[2], 0), "Off:%d", layers[selected_layer_idx].offset);
    
    // 3: Sound
    if (reset_mode_param_idx == 3) lv_label_set_text(lv_obj_get_child(param_btns[3], 0), "RESET");
    else lv_label_set_text_fmt(lv_obj_get_child(param_btns[3], 0), "%s", sound_names[layers[selected_layer_idx].sound]);
    
    // 4: Color
    if (reset_mode_param_idx == 4) {
        lv_label_set_text(lv_obj_get_child(param_btns[4], 0), "RESET");
    } else {
        lv_label_set_text_fmt(lv_obj_get_child(param_btns[4], 0), "Color");
    }
    
    // 5: BPM
    if (reset_mode_param_idx == 5) lv_label_set_text(lv_obj_get_child(param_btns[5], 0), "RESET");
    else lv_label_set_text_fmt(lv_obj_get_child(param_btns[5], 0), "BPM:%d", current_bpm);
    
    // 6: Steps
    if (reset_mode_param_idx == 6) lv_label_set_text(lv_obj_get_child(param_btns[6], 0), "RESET");
    else lv_label_set_text_fmt(lv_obj_get_child(param_btns[6], 0), "Stp:%d", sequence_length);

    // 7: Volume
    if (reset_mode_param_idx == 7) lv_label_set_text(lv_obj_get_child(param_btns[7], 0), "RESET");
    else lv_label_set_text_fmt(lv_obj_get_child(param_btns[7], 0), "Vol:%d", layers[selected_layer_idx].volume);

    // Update Selection State
    for(int i=0; i<NUM_PARAMS; i++) {
        if (i == selected_param_idx) {
            lv_obj_add_state(param_btns[i], LV_STATE_CHECKED);
        } else {
            lv_obj_clear_state(param_btns[i], LV_STATE_CHECKED);
        }
        
        if (i == reset_mode_param_idx) {
             lv_obj_set_style_bg_color(param_btns[i], lv_color_hex(0xFF0000), 0);
        } else if (i == 4) {
             lv_obj_set_style_bg_color(param_btns[i], lv_color_hex(layers[selected_layer_idx].color), 0);
        } else {
             lv_obj_set_style_bg_color(param_btns[i], lv_color_hex(0x2A9D8F), 0);
             lv_obj_set_style_bg_color(param_btns[i], lv_color_hex(0xE76F51), LV_STATE_CHECKED);
        }
    }
}

void drum_sequencer_update_ui(void) {
    if (xSemaphoreTake(mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        update_leds();
        update_lines();
        update_param_buttons();
        
        if (is_playing) {
            lv_label_set_text(play_label, "STOP");
        } else {
            lv_label_set_text(play_label, "PLAY");
        }
        
        xSemaphoreGive(mutex);
    }
}

static void play_btn_event_handler(lv_event_t * e) {
    lv_event_code_t code = lv_event_get_code(e);
    
    if (code == LV_EVENT_PRESSED) {
        press_start_time = lv_tick_get();
    }
    else if (code == LV_EVENT_PRESSING) {
        if (lv_tick_elaps(press_start_time) > 1500) {
             lv_label_set_text(play_label, "RESET ALL");
        }
    }
    else if(code == LV_EVENT_CLICKED) {
        if (lv_tick_elaps(press_start_time) > 1500) {
             // Perform Full Reset
             if (xSemaphoreTake(mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
                 is_playing = false;
                 current_step = 0;
                 current_bpm = 90;
                 sequence_length = 16;
                 selected_layer_idx = 0;
                 selected_param_idx = 0;
                 
                 uint32_t colors[] = {0xFF0000, 0x0000FF, 0xFFFF00, 0x00FF00};
                 for(int i=0; i<NUM_LAYERS; i++) {
                     layers[i].num_points = 0;
                     layers[i].offset = i * 4;
                     layers[i].sound = (drum_sound_t)i;
                     layers[i].color = colors[i];
                     layers[i].volume = 100;
                 }
                 update_samples_per_step();
                 xSemaphoreGive(mutex);
             }
             drum_sequencer_update_ui();
             return;
        }

        if (reset_mode_param_idx != -1) {
            reset_mode_param_idx = -1;
            drum_sequencer_update_ui();
            return;
        }
        drum_toggle_play();
        drum_sequencer_update_ui();
    }
    else if (code == LV_EVENT_RELEASED) {
        if (lv_tick_elaps(press_start_time) > 1500) {
             drum_sequencer_update_ui();
        }
    }
}

// Event handlers for parameter changes could be added here or controlled externally
// For now, we assume external control via knobs or swipe gestures, 
// but let's add some touch areas or buttons if needed. 
// The user requirement says "And one control: play/stop". 
// The parameters (shape, offset, bpm, sound) might be controlled by the knob?
// Or we can add buttons on screen.
// "We start with four parameters... And one control: play/stop"
// Let's add simple buttons for parameters for now to make it usable without the physical knob.

static void bg_click_handler(lv_event_t * e) {
    if (reset_mode_param_idx != -1) {
        reset_mode_param_idx = -1;
        drum_sequencer_update_ui();
    }
}

static void param_event_handler(lv_event_t * e) {
    intptr_t id = (intptr_t)lv_event_get_user_data(e);
    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_PRESSED) {
        press_start_time = lv_tick_get();
    }
    else if (code == LV_EVENT_PRESSING) {
        if (lv_tick_elaps(press_start_time) > 1500) {
            if (reset_mode_param_idx != (int)id) {
                reset_mode_param_idx = (int)id;
                drum_sequencer_update_ui();
            }
        }
    }
    else if (code == LV_EVENT_CLICKED) {
        if (lv_tick_elaps(press_start_time) > 1500) {
            return; // Ignore the click from the long press
        }

        if (reset_mode_param_idx == (int)id) {
            // Perform Reset
            if (xSemaphoreTake(mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
                switch(id) {
                    case 0: // Layer
                        selected_layer_idx = 0;
                        break;
                    case 1: // Points
                        layers[selected_layer_idx].num_points = 0;
                        break;
                    case 2: // Offset
                        layers[selected_layer_idx].offset = selected_layer_idx * 4;
                        break;
                    case 3: // Sound
                        layers[selected_layer_idx].sound = (drum_sound_t)(selected_layer_idx % DRUM_SOUND_COUNT);
                        break;
                    case 4: // Color
                        {
                            uint32_t colors[] = {0xFF0000, 0x0000FF, 0xFFFF00, 0x00FF00};
                            if(selected_layer_idx < 4) layers[selected_layer_idx].color = colors[selected_layer_idx];
                        }
                        break;
                    case 5: // BPM
                        current_bpm = 90;
                        update_samples_per_step();
                        break;
                    case 6: // Steps
                        sequence_length = 16;
                        break;
                    case 7: // Volume
                        layers[selected_layer_idx].volume = 100;
                        break;
                }
                xSemaphoreGive(mutex);
            }
            reset_mode_param_idx = -1; // Exit reset mode
        } else {
            // Normal click
            if (reset_mode_param_idx != -1) {
                // Clicked another button while in reset mode -> Cancel reset mode
                reset_mode_param_idx = -1;
            }
            // Select this parameter
            if (xSemaphoreTake(mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
                selected_param_idx = (int)id;
                xSemaphoreGive(mutex);
            }
        }
        drum_sequencer_update_ui();
    }
}

static void ui_timer_cb(lv_timer_t * timer) {
    drum_sequencer_update_ui();
}

void drum_sequencer_create_ui(lv_obj_t *parent) {
    mutex = xSemaphoreCreateMutex();
    update_samples_per_step();

    lv_timer_create(ui_timer_cb, 50, NULL);

    // Create Background Object for catching clicks
    bg_obj = lv_obj_create(parent);
    lv_obj_set_size(bg_obj, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(bg_obj, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(bg_obj, 0, 0);
    lv_obj_add_event_cb(bg_obj, bg_click_handler, LV_EVENT_CLICKED, NULL);
    lv_obj_move_background(bg_obj);

    // Create Lines (Behind LEDs)
    for(int l=0; l<NUM_LAYERS; l++) {
        for(int i=0; i<MAX_STEPS; i++) {
            lines[l][i] = lv_line_create(parent);
            if (lines[l][i]) {
                lv_obj_set_style_line_width(lines[l][i], 2, 0);
                lv_obj_set_style_line_rounded(lines[l][i], true, 0);
            }
        }
    }

    // Create Circle of LEDs
    for (int i = 0; i < MAX_STEPS; i++) {
        step_leds[i] = lv_obj_create(parent);
        lv_obj_clear_flag(step_leds[i], LV_OBJ_FLAG_CLICKABLE);
        // Size and pos set in update_leds
        
        float angle = (i * 360.0f / MAX_STEPS) - 90.0f; // Start at top
        float rad = angle * 3.14159f / 180.0f;
        
        int x = UI_CENTER_X + (int)(cos(rad) * UI_RADIUS) - 10; // -10 for center offset
        int y = UI_CENTER_Y + (int)(sin(rad) * UI_RADIUS) - 10;
        
        lv_obj_set_pos(step_leds[i], x, y);
    }

    // Play Button (Center)
    play_btn = lv_btn_create(parent);
    lv_obj_set_size(play_btn, 80, 80);
    lv_obj_set_style_radius(play_btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_center(play_btn);
    lv_obj_add_event_cb(play_btn, play_btn_event_handler, LV_EVENT_ALL, NULL);

    play_label = lv_label_create(play_btn);
    lv_label_set_text(play_label, "PLAY");
    lv_obj_center(play_label);

    // Parameter Buttons (Ring around center)
    int radius_params = 65;
    for(int i=0; i<NUM_PARAMS; i++) {
        param_btns[i] = lv_btn_create(parent);
        lv_obj_set_size(param_btns[i], 44, 44);
        lv_obj_set_style_radius(param_btns[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(param_btns[i], lv_color_hex(0x2A9D8F), 0);
        lv_obj_set_style_bg_color(param_btns[i], lv_color_hex(0xE76F51), LV_STATE_CHECKED);
        lv_obj_add_flag(param_btns[i], LV_OBJ_FLAG_CHECKABLE);
        
        // Place in heptagon: Top, Top-Right, Right, Bottom-Right, Bottom-Left, Left, Top-Left
        // 0: Layer (Top) (-90 deg)
        float angle_deg = -90.0f + (i * (360.0f / NUM_PARAMS));
        
        float rad = angle_deg * 3.14159f / 180.0f;
        int x = UI_CENTER_X + (int)(cos(rad) * radius_params) - 22; // -22 for center offset
        int y = UI_CENTER_Y + (int)(sin(rad) * radius_params) - 22;
        
        lv_obj_set_pos(param_btns[i], x, y);
        lv_obj_add_event_cb(param_btns[i], param_event_handler, LV_EVENT_ALL, (void*)(intptr_t)i);
        
        lv_obj_t * lbl = lv_label_create(param_btns[i]);
        lv_label_set_text(lbl, "?");
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_10, 0);
        lv_obj_center(lbl);
    }

    drum_sequencer_update_ui();
}

void drum_sequencer_init(void) {
    // Initialize layers with random colors
    for(int i=0; i<NUM_LAYERS; i++) {
        // Random Hue 0-360
        int h = rand() % 360;
        lv_color_t c = lv_color_hsv_to_rgb(h, 100, 100);
        layers[i].color = lv_color_to32(c);
    }
}

void drum_set_num_points(int num) {
    if (xSemaphoreTake(mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        layers[selected_layer_idx].num_points = num;
        xSemaphoreGive(mutex);
    }
}

void drum_set_offset(int offset) {
    if (xSemaphoreTake(mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        layers[selected_layer_idx].offset = offset;
        xSemaphoreGive(mutex);
    }
}

void drum_set_bpm(int bpm) {
    if (xSemaphoreTake(mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        current_bpm = bpm;
        update_samples_per_step();
        xSemaphoreGive(mutex);
    }
}

void drum_set_sound(drum_sound_t sound) {
    if (xSemaphoreTake(mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        layers[selected_layer_idx].sound = sound;
        xSemaphoreGive(mutex);
    }
}

void drum_set_volume(int volume) {
    if (xSemaphoreTake(mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        if (volume < 0) volume = 0;
        if (volume > 127) volume = 127;
        layers[selected_layer_idx].volume = volume;
        xSemaphoreGive(mutex);
    }
}

void drum_toggle_play(void) {
    if (xSemaphoreTake(mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        is_playing = !is_playing;
        if (is_playing) {
            current_step = 0;
            sample_counter = 0;
        }
        xSemaphoreGive(mutex);
    }
}

void drum_sequencer_on_encoder(int delta) {
    if (xSemaphoreTake(mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        if (selected_param_idx == 0) { // Layer
            selected_layer_idx += delta;
            if (selected_layer_idx < 0) selected_layer_idx = NUM_LAYERS - 1;
            if (selected_layer_idx >= NUM_LAYERS) selected_layer_idx = 0;
        } else if (selected_param_idx == 1) { // Shape (Num Points)
            int new_points = layers[selected_layer_idx].num_points + delta;
            if (new_points < 0) new_points = 0;
            if (new_points > MAX_STEPS) new_points = MAX_STEPS;
            layers[selected_layer_idx].num_points = new_points;
        } else if (selected_param_idx == 2) { // Offset
            layers[selected_layer_idx].offset += delta;
            if (layers[selected_layer_idx].offset < 0) layers[selected_layer_idx].offset = sequence_length - 1;
            if (layers[selected_layer_idx].offset >= sequence_length) layers[selected_layer_idx].offset = 0;
        } else if (selected_param_idx == 3) { // Sound
            int new_sound = (int)layers[selected_layer_idx].sound + delta;
            if (new_sound < 0) new_sound = DRUM_SOUND_COUNT - 1;
            if (new_sound >= DRUM_SOUND_COUNT) new_sound = 0;
            layers[selected_layer_idx].sound = (drum_sound_t)new_sound;
        } else if (selected_param_idx == 4) { // Color
            lv_color_t c = lv_color_hex(layers[selected_layer_idx].color);
            lv_color_hsv_t hsv = lv_color_to_hsv(c);
            int h = hsv.h + (delta * 10); // 10 deg steps
            while (h < 0) h += 360;
            while (h >= 360) h -= 360;
            c = lv_color_hsv_to_rgb(h, hsv.s, hsv.v);
            layers[selected_layer_idx].color = lv_color_to32(c);
        } else if (selected_param_idx == 5) { // BPM
            current_bpm += delta;
            if (current_bpm < 30) current_bpm = 30;
            if (current_bpm > 300) current_bpm = 300;
            update_samples_per_step();
        } else if (selected_param_idx == 6) { // Steps
            sequence_length += delta;
            if (sequence_length < 2) sequence_length = 2;
            if (sequence_length > MAX_STEPS) sequence_length = MAX_STEPS;
            // Reset current step if out of bounds
            if (current_step >= sequence_length) current_step = 0;
        } else if (selected_param_idx == 7) { // Volume
            int vol = layers[selected_layer_idx].volume + delta * 5; // Scaling up/down faster
            if (vol < 0) vol = 0;
            if (vol > 127) vol = 127;
            layers[selected_layer_idx].volume = vol;
        }
        
        // Send MIDI CC
        int midi_val = 0;
        switch(selected_param_idx) {
            case 0: midi_val = selected_layer_idx * 127 / (NUM_LAYERS - 1); break;
            case 1: midi_val = layers[selected_layer_idx].num_points * 127 / MAX_STEPS; break;
            case 2: midi_val = layers[selected_layer_idx].offset * 127 / (sequence_length - 1); break;
            case 3: midi_val = (int)layers[selected_layer_idx].sound * 127 / (DRUM_SOUND_COUNT - 1); break;
            case 4: 
                {
                    lv_color_t c = lv_color_hex(layers[selected_layer_idx].color);
                    lv_color_hsv_t hsv = lv_color_to_hsv(c);
                    midi_val = hsv.h * 127 / 360;
                }
                break;
            case 5: midi_val = (current_bpm - 30) * 127 / 270; break;
            case 6: midi_val = (sequence_length - 2) * 127 / 62; break;
            case 7: midi_val = layers[selected_layer_idx].volume; break;
        }
        ble_midi_send_cc(9, drum_cc_map[selected_param_idx], midi_val);
        
        xSemaphoreGive(mutex);
        drum_sequencer_update_ui();
    }
}
