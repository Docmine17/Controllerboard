#pragma once

#include "cb-mapping.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CB_STICK_HYSTERESIS 0.05
#define CB_TRIGGER_HYSTERESIS 0.05

/**
 * Raw normalized snapshot from a single physical gamepad.
 * Only the 15 physical digital buttons (face, center, L1/R1, L3/R3, D-pad)
 * are read from buttons[]; triggers[] and stick_x/y[] drive L2/R2 and stick
 * directions/mouse velocity exclusively.
 */
typedef struct {
  bool buttons[CB_INPUT_COUNT];
  double triggers[2]; /* 0 = Left (L2), 1 = Right (R2), range [0.0, 1.0] */
  double stick_x[2];  /* 0 = Left, 1 = Right, range [-1.0, 1.0] */
  double stick_y[2];  /* 0 = Left, 1 = Right, range [-1.0, 1.0] (-Y = up) */
} CbRawGamepadState;

/**
 * Processed logical input state ready for both UI highlights and portal output.
 */
typedef struct {
  bool active[CB_INPUT_COUNT];
  double mouse_vx;    /* Combined pointer velocity X in px/s */
  double mouse_vy;    /* Combined pointer velocity Y in px/s */
  double stick_x[2];  /* Post-deadzone rescaled X in [-1.0, 1.0] */
  double stick_y[2];  /* Post-deadzone rescaled Y in [-1.0, 1.0] */
  double triggers[2]; /* Clamped trigger values in [0.0, 1.0] */
} CbProcessedInputState;

typedef struct {
  CbInputId input;
  bool pressed;
} CbInputEvent;

double cb_axis_s16_to_double(int16_t raw);
double cb_trigger_s16_to_double(int16_t raw);

/**
 * Process raw gamepad inputs against the active mapping configuration.
 * Safe for in-place updates (prev == out) and when prev == NULL.
 */
void cb_input_processor_process(const CbMappingConfig *mapping,
                                const CbRawGamepadState *raw,
                                const CbProcessedInputState *prev,
                                CbProcessedInputState *out);

/**
 * Emit press/release edge transitions between prev and curr.
 * Either prev or curr may be NULL (treated as all-inactive).
 * Returns the number of events written (up to max_events).
 */
size_t cb_input_processor_diff(const CbProcessedInputState *prev,
                               const CbProcessedInputState *curr,
                               CbInputEvent *events,
                               size_t max_events);
