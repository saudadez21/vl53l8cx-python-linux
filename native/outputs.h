#ifndef VL53L8CX_OUTPUTS_H
#define VL53L8CX_OUTPUTS_H

#include <stddef.h>

#include "vl53l8cx_api.h"

/* Positions in the firmware's DCI output list and enable bitmap. */
enum {
    VL53L8CX_OUT_START,
    VL53L8CX_OUT_METADATA,
    VL53L8CX_OUT_COMMON,
    VL53L8CX_OUT_AMBIENT_PER_SPAD,
    VL53L8CX_OUT_SPADS_ENABLED,
    VL53L8CX_OUT_TARGET_COUNT,
    VL53L8CX_OUT_SIGNAL_PER_SPAD,
    VL53L8CX_OUT_RANGE_SIGMA,
    VL53L8CX_OUT_DISTANCE,
    VL53L8CX_OUT_REFLECTANCE,
    VL53L8CX_OUT_TARGET_STATUS,
    VL53L8CX_OUT_MOTION,
    VL53L8CX_OUTPUT_LIST_SIZE,
};

/* The first three output blocks are mandatory. */
#define VL53L8CX_OUTPUT_ALL                                                            \
    ((1U << VL53L8CX_OUTPUT_LIST_SIZE) - (1U << VL53L8CX_OUT_AMBIENT_PER_SPAD))

enum { VL53L8CX_FRAME_HEADER_SIZE = 16, VL53L8CX_FRAME_TRAILER_SIZE = 8 };

typedef struct {
    uint32_t header;
    uint16_t single_index;
    size_t offset;
    size_t capacity;
    const char *name;
    enum { VL53L8CX_FIXED, VL53L8CX_PER_ZONE, VL53L8CX_PER_TARGET } layout;
} vl53l8cx_output_field;

extern const vl53l8cx_output_field vl53l8cx_fields[VL53L8CX_OUTPUT_LIST_SIZE];

uint8_t vl53l8cx_reset_pipeline(VL53L8CX_Configuration *config);
bool vl53l8cx_valid_xtalk(const uint8_t data[VL53L8CX_XTALK_BUFFER_SIZE]);
uint32_t vl53l8cx_output_enables(uint32_t requested);
uint32_t vl53l8cx_output_list(uint32_t *list, uint32_t enabled, uint8_t zones,
                              uint8_t target_slots);
bool vl53l8cx_decode_outputs(const VL53L8CX_Configuration *config,
                             VL53L8CX_ResultsData *results);

#endif
