#include <stdio.h>
#include <math.h>
#include "audio_bsp.h"
#include "freertos/FreeRTOS.h"
#include "driver/i2s_std.h"
#include "user_config.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "driver/i2s_pdm.h"
#include "drum_sequencer.h"

static const char *TAG = "user_audio";

// Synth State
static float synth_freq = 55.0f; // Default A1
static float phase = 0.0f;
static float lfo_phase = 0.0f;

// Parameters (0-100 range)
static uint16_t p_cutoff = 50;
static uint16_t p_resonance = 50;
static uint16_t p_lfo_rate = 10;
static uint16_t p_lfo_depth = 0;
static uint16_t p_waveform = 0; // 0=Saw, 100=Square
static uint16_t p_volume = 50;

// ADSR Parameters (0-100)
static uint16_t p_attack = 10;
static uint16_t p_decay = 20;
static uint16_t p_sustain = 70;
static uint16_t p_release = 30;

// ADSR State
typedef enum {
    ENV_IDLE,
    ENV_ATTACK,
    ENV_DECAY,
    ENV_SUSTAIN,
    ENV_RELEASE
} env_state_t;

static env_state_t env_state = ENV_IDLE;
static float env_level = 0.0f;
static bool gate_active = false;

static i2s_chan_handle_t tx_chan;

#define I2S_SAMPLE_RATE      44100
#define I2S_BIT_WIDTH        I2S_DATA_BIT_WIDTH_16BIT
#define I2S_CHANNEL_FORMAT   I2S_SLOT_MODE_MONO

#define EXAMPLE_STD_BCLK_PIN       EXAMPLE_I2S_STD_BCLK_PIN
#define EXAMPLE_STD_WS_PIN         EXAMPLE_I2S_STD_WS_PIN
#define EXAMPLE_STD_DOUT_PIN       EXAMPLE_I2S_STD_DOUT_PIN

static void i2s_example_init_std_simplex(void)
{
  i2s_chan_config_t tx_chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
  ESP_ERROR_CHECK(i2s_new_channel(&tx_chan_cfg, &tx_chan, NULL));

  i2s_std_config_t tx_std_cfg = {
      .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(I2S_SAMPLE_RATE),
      .slot_cfg = I2S_STD_MSB_SLOT_DEFAULT_CONFIG(I2S_BIT_WIDTH, I2S_CHANNEL_FORMAT),
      .gpio_cfg = {
          .mclk = I2S_GPIO_UNUSED,
          .bclk = EXAMPLE_STD_BCLK_PIN,
          .ws   = EXAMPLE_STD_WS_PIN,
          .dout = EXAMPLE_STD_DOUT_PIN,
          .din  = I2S_GPIO_UNUSED,
          .invert_flags = {
              .mclk_inv = false,
              .bclk_inv = false,
              .ws_inv   = false,
          },
      },
  };
  ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx_chan, &tx_std_cfg));
  ESP_ERROR_CHECK(i2s_channel_enable(tx_chan));
}

int volume_adjustment(uint8_t vol)
{
    // Legacy support
    p_volume = vol;
    return ESP_OK;
}

void set_synth_frequency(float freq) {
    synth_freq = freq;
}

void set_synth_cutoff(uint16_t val) { p_cutoff = val > 100 ? 100 : val; }
void set_synth_resonance(uint16_t val) { p_resonance = val > 100 ? 100 : val; }
void set_synth_lfo_rate(uint16_t val) { p_lfo_rate = val > 100 ? 100 : val; }
void set_synth_lfo_depth(uint16_t val) { p_lfo_depth = val > 100 ? 100 : val; }
void set_synth_waveform(uint16_t val) { p_waveform = val > 100 ? 100 : val; }
void set_synth_volume(uint16_t val) { p_volume = val > 100 ? 100 : val; }

void set_synth_attack(uint16_t val) { p_attack = val > 100 ? 100 : val; }
void set_synth_decay(uint16_t val) { p_decay = val > 100 ? 100 : val; }
void set_synth_sustain(uint16_t val) { p_sustain = val > 100 ? 100 : val; }
void set_synth_release(uint16_t val) { p_release = val > 100 ? 100 : val; }

void set_synth_gate(bool gate) {
    gate_active = gate;
    if (gate) {
        env_state = ENV_ATTACK;
    } else {
        env_state = ENV_RELEASE;
    }
}

static void synth_loop_task(void *arg)
{
  size_t w_bytes = 0;
  const int chunk_size = 256;
  int16_t *samples = (int16_t *)heap_caps_malloc(chunk_size * sizeof(int16_t), MALLOC_CAP_SPIRAM);
  if (!samples) samples = (int16_t *)malloc(chunk_size * sizeof(int16_t));
  
  static float low = 0, band = 0;

  for(;;)
  {
    float phase_inc = synth_freq / I2S_SAMPLE_RATE;
    
    // LFO Calculation
    // Rate: 0.1Hz to 20Hz
    float lfo_freq = 0.1f + (p_lfo_rate * 0.2f);
    float lfo_inc = lfo_freq / I2S_SAMPLE_RATE;
    
    // Waveform Mix (0.0 = Saw, 1.0 = Square)
    float wave_mix = p_waveform / 100.0f;

    // Resonance (Q)
    // 0-100 -> q from 0.5 (low res) to 0.05 (high res)
    // q = 1/Q. Lower q = Higher Resonance.
    float q = 0.5f - (p_resonance * 0.0045f); 
    if (q < 0.01f) q = 0.01f;

    // Base Cutoff
    float base_cutoff = 100.0f + (p_cutoff * 80.0f); // 100Hz - 8100Hz

    // ADSR Coefficients
    // Attack: 5ms to 2000ms
    float attack_time = 0.005f + (p_attack * 0.02f);
    float attack_inc = 1.0f / (attack_time * I2S_SAMPLE_RATE);
    
    // Decay: 5ms to 2000ms
    float decay_time = 0.005f + (p_decay * 0.02f);
    float decay_dec = 1.0f / (decay_time * I2S_SAMPLE_RATE);
    
    // Sustain Level
    float sustain_level = p_sustain / 100.0f;
    
    // Release: 5ms to 5000ms
    float release_time = 0.005f + (p_release * 0.05f);
    float release_dec = 1.0f / (release_time * I2S_SAMPLE_RATE);

    for (int i = 0; i < chunk_size; i++) {
        // Envelope Generator
        switch (env_state) {
            case ENV_IDLE:
                env_level = 0.0f;
                break;
            case ENV_ATTACK:
                env_level += attack_inc;
                if (env_level >= 1.0f) {
                    env_level = 1.0f;
                    env_state = ENV_DECAY;
                }
                break;
            case ENV_DECAY:
                env_level -= decay_dec;
                if (env_level <= sustain_level) {
                    env_level = sustain_level;
                    env_state = ENV_SUSTAIN;
                }
                break;
            case ENV_SUSTAIN:
                env_level = sustain_level;
                break;
            case ENV_RELEASE:
                env_level -= release_dec;
                if (env_level <= 0.0f) {
                    env_level = 0.0f;
                    env_state = ENV_IDLE;
                }
                break;
        }

        // LFO
        lfo_phase += lfo_inc;
        if (lfo_phase >= 1.0f) lfo_phase -= 1.0f;
        float lfo_val = sinf(lfo_phase * 6.28318f); // -1 to 1

        // Modulate Cutoff
        float mod_cutoff = base_cutoff + (lfo_val * p_lfo_depth * 40.0f);
        if (mod_cutoff < 50.0f) mod_cutoff = 50.0f;
        if (mod_cutoff > 12000.0f) mod_cutoff = 12000.0f;

        // Filter Coefficients
        float f = 2.0f * sinf(3.14159f * mod_cutoff / I2S_SAMPLE_RATE);
        
        // Oscillator
        phase += phase_inc;
        if (phase >= 1.0f) phase -= 1.0f;
        
        // Sawtooth
        float saw = (phase * 2.0f) - 1.0f;
        // Square
        float square = (phase > 0.5f) ? 1.0f : -1.0f;
        
        // Mix
        float sample = (saw * (1.0f - wave_mix)) + (square * wave_mix);

        // Filter Step
        low += f * band;
        float high = sample - low - q * band;
        band += f * high;
        
        // Output (Low Pass)
        float out = low;
        
        // Hard Clip / Distortion
        if (out > 1.0f) out = 1.0f;
        if (out < -1.0f) out = -1.0f;

        // Volume & Envelope
        out *= (p_volume / 100.0f) * env_level;

        // Mix Drum
        float drum_out = drum_sequencer_audio_step();
        out += drum_out;

        // Hard Clip again just in case
        if (out > 1.0f) out = 1.0f;
        if (out < -1.0f) out = -1.0f;

        samples[i] = (int16_t)(out * 10000.0f); // Scale to 16-bit
    }

    i2s_channel_write(tx_chan, samples, chunk_size * sizeof(int16_t), &w_bytes, 1000);
  }
  free(samples);
  vTaskDelete(NULL);
}

static void audio_gpio_init(void)
{
  gpio_config_t gpio_conf = {};
  gpio_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
  gpio_conf.pull_up_en = GPIO_PULLUP_ENABLE;
  gpio_conf.intr_type = GPIO_INTR_DISABLE;
  gpio_conf.pin_bit_mask = ((uint64_t)0x01<<GPIO_NUM_0);
  gpio_conf.mode = GPIO_MODE_OUTPUT; 
  ESP_ERROR_CHECK_WITHOUT_ABORT(gpio_config(&gpio_conf));
  gpio_set_level(GPIO_NUM_0,1);
}

void audio_bsp_init(void)
{
  audio_gpio_init();
  i2s_example_init_std_simplex();
  // i2s_example_init_pdm_rx(); // Disabled Microphone
  xTaskCreate(synth_loop_task, "synth_loop_task", 4096, NULL, 6, NULL);
}
