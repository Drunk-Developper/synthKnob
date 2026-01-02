#include <Arduino.h>
#include <math.h>
#include "lcd_bsp.h"
#include "cst816.h"
#include "lcd_bl_pwm_bsp.h"
#include "lcd_config.h"

// Audio and Knob includes
#include "freertos/FreeRTOS.h"
#include "bidi_switch_knob.h"
#include "esp_log.h"
#include "esp_err.h"
#include "user_config.h"
#include "audio_bsp.h"
#include "ble_midi_manager.h"
#include "drum_sequencer.h"

// Knob globals
EventGroupHandle_t knob_even_ = NULL;
static knob_handle_t s_knob = 0;
lv_obj_t *volume_label = NULL;

// UI Globals
lv_obj_t *tv;
lv_obj_t *tile_synth;
lv_obj_t *tile_drum;
lv_obj_t *note_btns[12];
lv_obj_t *param_btns[13];
int current_note_idx = -1;
int current_param_idx = 0;

// Parameter State
int param_values[13] = {50, 50, 10, 0, 0, 50, 10, 20, 70, 30, 3, 0, 0}; // Added Scale (0) and Root (0)
const char* param_names[13] = {"Cutoff", "Res", "LFO R", "LFO D", "Wave", "Vol", "Atk", "Dec", "Sus", "Rel", "Octave", "Scale", "Root"};

// Scale Definitions
const int SCALE_CHROMATIC = 0;
const int SCALE_MAJOR = 1;
const int SCALE_MINOR = 2;
const int SCALE_PENTA_MAJ = 3;
const int SCALE_PENTA_MIN = 4;
const int NUM_SCALES = 5;
const char* scale_names[] = {"Chrom", "Major", "Minor", "P.Maj", "P.Min"};

// Note Frequencies (C3 to B3)
const float note_freqs[12] = {
    130.81f, 138.59f, 146.83f, 155.56f, 164.81f, 174.61f,
    185.00f, 196.00f, 207.65f, 220.00f, 233.08f, 246.94f
};
const char* note_names[12] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};

// Helper to check if note is in scale
bool is_note_in_scale(int note_idx, int root_idx, int scale_type) {
    if (scale_type == SCALE_CHROMATIC) return true;
    
    int interval = (note_idx - root_idx + 12) % 12;
    
    if (scale_type == SCALE_MAJOR) {
        return (interval == 0 || interval == 2 || interval == 4 || interval == 5 || interval == 7 || interval == 9 || interval == 11);
    }
    if (scale_type == SCALE_MINOR) {
        return (interval == 0 || interval == 2 || interval == 3 || interval == 5 || interval == 7 || interval == 8 || interval == 10);
    }
    if (scale_type == SCALE_PENTA_MAJ) {
        return (interval == 0 || interval == 2 || interval == 4 || interval == 7 || interval == 9);
    }
    if (scale_type == SCALE_PENTA_MIN) {
        return (interval == 0 || interval == 3 || interval == 5 || interval == 7 || interval == 10);
    }
    return true;
}

// Function to update button styles
void update_note_visibility() {
    int scale = param_values[11];
    int root = param_values[12];
    
    if (example_lvgl_lock(-1)) {
        for(int i=0; i<12; i++) {
            if (is_note_in_scale(i, root, scale)) {
                lv_obj_set_style_bg_opa(note_btns[i], LV_OPA_COVER, 0);
                lv_obj_add_flag(note_btns[i], LV_OBJ_FLAG_CLICKABLE);
            } else {
                lv_obj_set_style_bg_opa(note_btns[i], LV_OPA_30, 0); // Dim it
                lv_obj_clear_flag(note_btns[i], LV_OBJ_FLAG_CLICKABLE); // Disable click
            }
        }
        example_lvgl_unlock();
    }
}

static void update_center_label() {
    if (volume_label) {
        char buf[32];
        if (current_param_idx == 11) { // Scale
             snprintf(buf, sizeof(buf), "%s", scale_names[param_values[11]]);
             lv_obj_set_style_text_font(volume_label, &lv_font_montserrat_20, 0);
        } else if (current_param_idx == 12) { // Root
             snprintf(buf, sizeof(buf), "%s", note_names[param_values[12]]);
             lv_obj_set_style_text_font(volume_label, &lv_font_montserrat_20, 0);
        } else {
             snprintf(buf, sizeof(buf), "%d", param_values[current_param_idx]);
             lv_obj_set_style_text_font(volume_label, &lv_font_montserrat_48, 0);
        }
        lv_label_set_text(volume_label, buf);
    }
}

static void note_btn_event_handler(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    intptr_t note_idx = (intptr_t)lv_event_get_user_data(e);

    if(code == LV_EVENT_PRESSED) {
        if (note_idx >= 0 && note_idx < 12) {
            // Update Highlight
            if (current_note_idx >= 0 && current_note_idx < 12) {
                lv_obj_clear_state(note_btns[current_note_idx], LV_STATE_CHECKED);
            }
            current_note_idx = note_idx;
            lv_obj_add_state(note_btns[current_note_idx], LV_STATE_CHECKED);

            // Set Frequency and Gate On
            float freq = note_freqs[note_idx] * pow(2, param_values[10] - 3);
            set_synth_frequency(freq);
            set_synth_gate(true);
            Serial.printf("Note On: %s (%.2f Hz)\n", note_names[note_idx], freq);
        }
    }
    else if(code == LV_EVENT_RELEASED) {
        // Gate Off
        set_synth_gate(false);
        Serial.println("Note Off");
    }
}

static void param_btn_event_handler(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if(code == LV_EVENT_CLICKED) {
        intptr_t param_idx = (intptr_t)lv_event_get_user_data(e);
        if (param_idx >= 0 && param_idx < 13) {
            // Update Highlight
            if (current_param_idx >= 0 && current_param_idx < 13) {
                lv_obj_clear_state(param_btns[current_param_idx], LV_STATE_CHECKED);
            }
            current_param_idx = param_idx;
            lv_obj_add_state(param_btns[current_param_idx], LV_STATE_CHECKED);

            // Update Label
            update_center_label();
            Serial.printf("Param Selected: %s\n", param_names[param_idx]);
        }
    }
}

static void _knob_left_cb(void *arg, void *data)
{
  uint8_t eventBits_ = 0;
  SET_BIT(eventBits_,0);
  xEventGroupSetBits(knob_even_,eventBits_);
}

static void _knob_right_cb(void *arg, void *data)
{
  uint8_t eventBits_ = 0;
  SET_BIT(eventBits_,1);
  xEventGroupSetBits(knob_even_,eventBits_);
}

static void user_encoder_loop_task(void *arg)
{
  for(;;)
  {
    EventBits_t even = xEventGroupWaitBits(knob_even_,BIT_EVEN_ALL,pdTRUE,pdFALSE,pdMS_TO_TICKS(5000));
    bool changed = false;
    int change_amount = 0;

    if(READ_BIT(even,0)) change_amount = -1; // Left
    if(READ_BIT(even,1)) change_amount = 1;  // Right

    if (change_amount != 0) {
        bool is_drum_active = false;
        if (example_lvgl_lock(-1)) {
            lv_obj_t * active_tile = lv_tileview_get_tile_act(tv);
            if (active_tile == tile_drum) {
                is_drum_active = true;
            }
            example_lvgl_unlock();
        }

        if (is_drum_active) {
             drum_sequencer_on_encoder(change_amount);
        } else {
            // Update Value
            param_values[current_param_idx] += change_amount;
            
            if (current_param_idx == 10) { // Octave
                 if (param_values[current_param_idx] < 1) param_values[current_param_idx] = 1;
                 if (param_values[current_param_idx] > 6) param_values[current_param_idx] = 6;
            } else if (current_param_idx == 11) { // Scale
                 if (param_values[current_param_idx] < 0) param_values[current_param_idx] = 0;
                 if (param_values[current_param_idx] >= NUM_SCALES) param_values[current_param_idx] = NUM_SCALES - 1;
                 update_note_visibility();
            } else if (current_param_idx == 12) { // Root
                 if (param_values[current_param_idx] < 0) param_values[current_param_idx] = 0;
                 if (param_values[current_param_idx] > 11) param_values[current_param_idx] = 11;
                 update_note_visibility();
            } else {
                 if (param_values[current_param_idx] < 0) param_values[current_param_idx] = 0;
                 if (param_values[current_param_idx] > 100) param_values[current_param_idx] = 100;
            }

            // Apply to Synth
            switch(current_param_idx) {
                case 0: set_synth_cutoff(param_values[0]); break;
                case 1: set_synth_resonance(param_values[1]); break;
                case 2: set_synth_lfo_rate(param_values[2]); break;
                case 3: set_synth_lfo_depth(param_values[3]); break;
                case 4: set_synth_waveform(param_values[4]); break;
                case 5: set_synth_volume(param_values[5]); break;
                case 6: set_synth_attack(param_values[6]); break;
                case 7: set_synth_decay(param_values[7]); break;
                case 8: set_synth_sustain(param_values[8]); break;
                case 9: set_synth_release(param_values[9]); break;
                case 10: 
                    if (current_note_idx >= 0) {
                         float freq = note_freqs[current_note_idx] * pow(2, param_values[10] - 3);
                         set_synth_frequency(freq);
                    }
                    break;
            }
            changed = true;
            Serial.printf("%s: %d\n", param_names[current_param_idx], param_values[current_param_idx]);
        }
    }

    if (changed && volume_label && example_lvgl_lock(-1)) {
        update_center_label();
        example_lvgl_unlock();
    }
  }
}

void update_note_ui(int note_idx, bool on) {
    if (example_lvgl_lock(-1)) {
        if (note_idx >= 0 && note_idx < 12) {
            if (on) {
                if (current_note_idx >= 0 && current_note_idx < 12 && current_note_idx != note_idx) {
                     lv_obj_clear_state(note_btns[current_note_idx], LV_STATE_CHECKED);
                }
                current_note_idx = note_idx;
                lv_obj_add_state(note_btns[note_idx], LV_STATE_CHECKED);
            } else {
                if (current_note_idx == note_idx) {
                    lv_obj_clear_state(note_btns[note_idx], LV_STATE_CHECKED);
                    current_note_idx = -1;
                }
            }
        }
        example_lvgl_unlock();
    }
}

void setup()
{
  Serial.begin(115200);
  setup_ble_midi();
  
  // LVGL Init
  Touch_Init();
  lcd_lvgl_Init();
  lcd_bl_pwm_bsp_init(LCD_PWM_MODE_255);

  // Create UI
  if (example_lvgl_lock(-1)) {
    lv_obj_clean(lv_scr_act());
    
    // Create Tileview
    tv = lv_tileview_create(lv_scr_act());
    lv_obj_set_style_bg_color(tv, lv_color_hex(0x000000), 0);

    // Tile 1: Synth
    tile_synth = lv_tileview_add_tile(tv, 0, 0, LV_DIR_RIGHT);
    lv_obj_set_style_bg_color(tile_synth, lv_color_hex(0x264653), 0);

    // Tile 2: Drum
    tile_drum = lv_tileview_add_tile(tv, 1, 0, LV_DIR_LEFT);
    lv_obj_set_style_bg_color(tile_drum, lv_color_hex(0x1D3557), 0);

    // --- Build Synth UI on tile_synth ---
    // Center Label
    volume_label = lv_label_create(tile_synth);
    lv_obj_set_style_text_align(volume_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(volume_label, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(volume_label, lv_color_hex(0xE76F51), 0);
    lv_obj_center(volume_label);
    update_center_label();

    int center_x = 0;
    int center_y = 0;

    // 1. Outer Ring: Notes (Radius 150)
    int radius_notes = 150;
    for(int i=0; i<12; i++) {
        lv_obj_t * btn = lv_btn_create(tile_synth);
        lv_obj_set_size(btn, 50, 50);
        lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(0xF4A261), 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(0xE9C46A), LV_STATE_CHECKED);
        lv_obj_add_flag(btn, LV_OBJ_FLAG_CHECKABLE); // Allow checked state
        
        float angle = (i * 30.0f - 90.0f) * (3.14159f / 180.0f);
        int x = center_x + (int)(radius_notes * cos(angle));
        int y = center_y + (int)(radius_notes * sin(angle));
        
        lv_obj_align(btn, LV_ALIGN_CENTER, x, y);
        
        lv_obj_t * label = lv_label_create(btn);
        lv_label_set_text(label, note_names[i]);
        lv_obj_set_style_text_font(label, &lv_font_montserrat_20, 0);
        lv_obj_center(label);
        
        lv_obj_add_event_cb(btn, note_btn_event_handler, LV_EVENT_ALL, (void*)(intptr_t)i);
        note_btns[i] = btn;
    }

    // 2. Inner Ring: Params (Radius 92)
    int radius_params = 92;
    for(int i=0; i<13; i++) {
        lv_obj_t * btn = lv_btn_create(tile_synth);
        lv_obj_set_size(btn, 44, 44);
        lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(0x2A9D8F), 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(0xE76F51), LV_STATE_CHECKED);
        lv_obj_add_flag(btn, LV_OBJ_FLAG_CHECKABLE);
        
        float angle = (i * (360.0f/13.0f) - 90.0f) * (3.14159f / 180.0f);
        int x = center_x + (int)(radius_params * cos(angle));
        int y = center_y + (int)(radius_params * sin(angle));
        
        lv_obj_align(btn, LV_ALIGN_CENTER, x, y);
        
        lv_obj_t * label = lv_label_create(btn);
        lv_label_set_text(label, param_names[i]);
        lv_obj_set_style_text_font(label, &lv_font_montserrat_10, 0); // Smaller font
        lv_obj_set_style_text_color(label, lv_color_white(), 0);
        lv_obj_center(label);
        
        lv_obj_add_event_cb(btn, param_btn_event_handler, LV_EVENT_CLICKED, (void*)(intptr_t)i);
        param_btns[i] = btn;
    }

    // Select first param by default
    lv_obj_add_state(param_btns[0], LV_STATE_CHECKED);

    // --- Build Drum UI on tile_drum ---
    drum_sequencer_init();
    drum_sequencer_create_ui(tile_drum);

    example_lvgl_unlock();
    
    // Initial visibility update
    update_note_visibility();
  }

  // Audio and Knob Init
  knob_even_ = xEventGroupCreate();
  knob_config_t cfg = 
  {
    .gpio_encoder_a = EXAMPLE_ENCODER_ECA_PIN,
    .gpio_encoder_b = EXAMPLE_ENCODER_ECB_PIN,
  };
  s_knob = iot_knob_create(&cfg);
  if(NULL == s_knob)
  {
    Serial.println("knob create failed");
  }
  ESP_ERROR_CHECK(iot_knob_register_cb(s_knob, KNOB_LEFT, _knob_left_cb, NULL));
  ESP_ERROR_CHECK(iot_knob_register_cb(s_knob, KNOB_RIGHT, _knob_right_cb, NULL));
  audio_bsp_init();
  Serial.println("audio start");
  xTaskCreate(user_encoder_loop_task, "user_encoder_loop_task", 4096, NULL, 2, NULL);
}

void loop()
{
  loop_ble_midi();
  delay(1000);
}
