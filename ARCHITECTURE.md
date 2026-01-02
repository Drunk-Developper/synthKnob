# System Architecture

This document outlines the software architecture of the SynthKnob firmware. It is designed to guide future developers and agents in understanding the core subsystems, threading model, and memory management strategies.

## High-Level Overview

The system is built on the **Arduino Framework** running on **FreeRTOS** (ESP32-S3). It follows a multi-tasking architecture where the UI, Input, and Audio processing run in separate contexts but share state via thread-safe mechanisms.

```mermaid
graph TD
    subgraph "Hardware"
        Knob[Rotary Encoder]
        LCD[Circular LCD]
        Touch[Touch Panel]
        Audio[I2S DAC/Amp]
    end

    subgraph "FreeRTOS Tasks"
        EncoderTask[User Encoder Task]
        LVGLTask[LVGL Port Task]
        AudioTask[Synth Loop Task]
    end

    subgraph "Shared Resources"
        EventGroup[Knob EventGroup]
        Mutex[LVGL Mutex]
        Params[Synth Parameters]
        DrumState[Drum State]
    end

    Knob -->|Interrupts| EventGroup
    EventGroup -->|WaitBits| EncoderTask
    EncoderTask -->|Update| Params
    EncoderTask -->|Update| DrumState
    EncoderTask -->|Lock & Update| Mutex
    Mutex -->|Protected Access| LCD
    Touch -->|I2C Poll| LVGLTask
    LVGLTask -->|Refresh Timer| LCD
    AudioTask -->|Read| Params
    AudioTask -->|Read| DrumState
    AudioTask -->|Write Samples| Audio
```

## Core Subsystems

### 1. Main Application (`main.cpp`)
- **Responsibility**: Orchestration, initialization, and business logic.
- **Key Task**: `user_encoder_loop_task`.
    - Waits for knob events (Left/Right turns).
    - Checks active screen (Synth vs Drum).
    - **Synth Mode**: Updates synth parameters (Cutoff, Resonance, ADSR, etc.).
    - **Drum Mode**: Updates drum parameters (Shape, Offset, BPM, Layer).
    - Updates the UI to reflect changes.
- **UI Logic**:
    - Manages `lv_tileview` for screen switching.
    - Routes input events to the appropriate subsystem.

### 2. Drum Sequencer (`drum_sequencer.cpp/h`)
- **Responsibility**: Euclidean rhythm generation and drum synthesis.
- **Features**:
    - 4-Layer Polyphony (Kick, Snare, Hi-Hat, Clap).
    - Euclidean pattern generation based on point count (0-64 steps).
    - Visual feedback with lines and LEDs for all layers (dimmed/highlighted).
- **Thread Safety**: Uses a Mutex to protect state shared between the UI task (drawing lines/LEDs) and the Audio task (generating sound).

### 3. Audio Subsystem (`audio_bsp.c`, `audio_bsp.h`)
- **Task**: `synth_loop_task`.
- **Responsibility**: Real-time audio synthesis.
- **Logic**:
    - Runs in a high-priority loop.
    - Mixes output from the **Synth Engine** (Oscillators + Filter + Envelope) and the **Drum Sequencer**.
    - Writes to I2S buffer.
- **Synth Engine Details**:
    - **Oscillator**: Generates Sawtooth/Square waves.
    - **Filter**: State Variable Filter (SVF) for Cutoff/Resonance.
    - **LFO**: Modulates the filter cutoff.
    - **Envelope**: ADSR state machine (Idle -> Attack -> Decay -> Sustain -> Release).
- **Concurrency**:
    - Parameters are updated atomically (mostly uint16_t/float) from the main task.
    - The audio loop reads these parameters every block (256 samples) to update DSP coefficients.

### 4. UI & Display Subsystem (`lcd_bsp.c`, `lcd_bsp.h`)
- **Library**: LVGL 8.3.11.
- **Rendering**: Uses a dedicated task `example_lvgl_port_task` to call `lv_timer_handler()` periodically.
- **Features**:
    - Manages the 12-note ring (Note On/Off events).
    - Manages the 13-parameter ring (Selection logic).
    - Implements music theory logic (`is_note_in_scale`) to filter notes based on the selected Scale and Root.
- **Thread Safety**:
    - A recursive mutex `lvgl_mux` protects LVGL internal state.
    - **Rule**: Any task *other than* the LVGL port task must acquire this lock before calling any `lv_...` function.

### 5. Input Subsystem
- **Knob**:
    - **Mechanism**: GPIO interrupts trigger callbacks.
    - **Communication**: Callbacks set bits in a FreeRTOS `EventGroup` (`knob_even_`).
- **Touch Screen (`cst816.cpp`)**:
    - **Driver**: Custom driver for the CST816 touch controller.
    - **Integration**: Polled by LVGL to detect touch points. Supports multi-touch for playing chords.

### 5. Connectivity (`ble_midi_manager.cpp`)
- **Protocol**: Bluetooth Low Energy (BLE) MIDI.
- **Function**: Broadcasts MIDI Note On/Off messages when keys are pressed.

## Threading Model & Concurrency

### The LVGL Lock
This is the most critical architectural pattern in the project.

- **Definition**:
  ```c
  bool example_lvgl_lock(int timeout_ms);
  void example_lvgl_unlock(void);
  ```
- **Usage**:
  ```cpp
  // Inside a task (e.g., Encoder Task)
  if (example_lvgl_lock(-1)) {
      lv_label_set_text(my_label, "New Text"); // Safe to call LVGL API
      example_lvgl_unlock();
  }
  ```

## Memory Management

### PSRAM (SPIRAM)
The ESP32-S3 has 8MB of PSRAM. This project relies on it heavily.
- **Build Flag**: `-DBOARD_HAS_PSRAM` and `board_build.arduino.memory_type = qio_opi`.
- **Usage**:
    - **LVGL Draw Buffers**: Allocated in PSRAM (MALLOC_CAP_DMA) to support the 240x240 color display.
    - **Audio Buffers**: Large buffers for I2S are placed in PSRAM.
    - **Task Stacks**: Large task stacks (like LVGL's 16KB stack) are allocated in internal RAM, but large data structures should go to PSRAM.

## Future Development Notes

1.  **Polyphony**: The current engine is monophonic. To add polyphony, the `synth_loop_task` would need to manage an array of "Voice" structures, each with its own ADSR and Oscillator state.
2.  **Effects**: Delay or Reverb could be added to the DSP chain in `audio_bsp.c`.
3.  **Preset Saving**: Use NVS (Non-Volatile Storage) to save parameter states between reboots.
