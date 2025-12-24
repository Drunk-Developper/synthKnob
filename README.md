# SynthKnob Firmware

This project is a custom firmware for the **Waveshare ESP32-S3 Knob** development board. It transforms the device into a standalone synthesizer with a touch interface and rotary control.

## Hardware

- **Board**: Waveshare ESP32-S3 Knob (Based on ESP32-S3-DevKitC-1)
- **Processor**: ESP32-S3 (Xtensa LX7 Dual-core, 240MHz)
- **Memory**: 8MB Flash, 8MB PSRAM (SPIRAM)
- **Display**: 1.28" Circular IPS LCD (240x240) with Touch (CST816)
- **Input**: Rotary Encoder (Knob)
- **Audio**: I2S Audio Output

## Features

- **Synthesizer Engine**:
    - **Oscillator**: Sawtooth / Square wave blending.
    - **Filter**: Resonant Low-Pass Filter (Chamberlin SVF).
    - **LFO**: Modulates filter cutoff (Rate & Depth control).
    - **Envelope**: ADSR (Attack, Decay, Sustain, Release) for amplitude control.
    - **Scales**: Built-in musical scales (Chromatic, Major, Minor, Pentatonic Major, Pentatonic Minor).
- **User Interface**:
    - **Note Ring**: 12-note circular keyboard. Visual feedback indicates active notes in the selected scale.
    - **Parameter Ring**: 13 selectable parameters for sound shaping and configuration.
    - **Knob Control**: Adjusts the currently selected parameter.
    - **Multi-touch**: Supports multiple simultaneous touch points.
- **Connectivity**:
    - **BLE MIDI**: Acts as a Bluetooth MIDI peripheral.

## Parameters

The device features 13 adjustable parameters:

1.  **Cutoff**: Filter frequency.
2.  **Res**: Filter resonance.
3.  **LFO R**: LFO Rate.
4.  **LFO D**: LFO Depth.
5.  **Wave**: Waveform mix (Saw <-> Square).
6.  **Vol**: Master Volume.
7.  **Atk**: Attack Time.
8.  **Dec**: Decay Time.
9.  **Sus**: Sustain Level.
10. **Rel**: Release Time.
11. **Octave**: Transpose the keyboard (1-6).
12. **Scale**: Select musical scale (Chromatic, Major, Minor, etc.).
13. **Root**: Select the root note for the scale.

## Getting Started

### Prerequisites

- **VS Code**
- **PlatformIO** extension for VS Code

### Build and Upload

1.  **Open the project** in VS Code.
2.  **Build** the firmware:
    ```bash
    pio run
    ```
3.  **Upload** to the device:
    ```bash
    pio run --target upload
    ```
4.  **Monitor** serial output (optional):
    ```bash
    pio device monitor
    ```

## Project Structure

- `src/main.cpp`: Application entry point. Handles UI creation, scale logic, and event loops.
- `src/audio_bsp.c/h`: Audio synthesis engine (DSP loop).
- `src/lcd_bsp.c/h`: Display driver and LVGL integration.
- `src/cst816.cpp/h`: Touch screen driver.
- `src/ble_midi_manager.cpp/h`: BLE MIDI implementation.
- `platformio.ini`: Build configuration (OPI PSRAM enabled).

## Key Configuration

- **PSRAM**: Configured for `qio_opi` mode to support the 8MB OPI PSRAM on the Waveshare board.
- **LVGL**: Configured with custom stack size (16KB) to support complex UI operations.
