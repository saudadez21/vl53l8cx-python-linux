#include "outputs.h"

#include <string.h>

/* The ULD block header encodes the index, element count and element width. */
#define FIELD(header, member, name, per_target)                                        \
    {header, offsetof(VL53L8CX_ResultsData, member),                                   \
     sizeof(((VL53L8CX_ResultsData *)0)->member), name, per_target}

const vl53l8cx_output_field vl53l8cx_fields[VL53L8CX_OUTPUT_LIST_SIZE] = {
    [VL53L8CX_OUT_START] = {.header = VL53L8CX_START_BH},
    [VL53L8CX_OUT_METADATA] = {.header = VL53L8CX_METADATA_BH},
    [VL53L8CX_OUT_COMMON] = {.header = VL53L8CX_COMMONDATA_BH},
    [VL53L8CX_OUT_AMBIENT_PER_SPAD] = FIELD(VL53L8CX_AMBIENT_RATE_BH, ambient_per_spad,
                                            "ambient_per_spad_kcps", false),
    [VL53L8CX_OUT_SPADS_ENABLED] =
        FIELD(VL53L8CX_SPAD_COUNT_BH, nb_spads_enabled, "spads_enabled", false),
    [VL53L8CX_OUT_TARGET_COUNT] = FIELD(VL53L8CX_NB_TARGET_DETECTED_BH,
                                        nb_target_detected, "target_count", false),
    [VL53L8CX_OUT_SIGNAL_PER_SPAD] =
        FIELD(VL53L8CX_SIGNAL_RATE_BH, signal_per_spad, "signal_per_spad_kcps", true),
    [VL53L8CX_OUT_RANGE_SIGMA] =
        FIELD(VL53L8CX_RANGE_SIGMA_MM_BH, range_sigma_mm, "range_sigma_mm", true),
    [VL53L8CX_OUT_DISTANCE] =
        FIELD(VL53L8CX_DISTANCE_BH, distance_mm, "distance_mm", true),
    [VL53L8CX_OUT_REFLECTANCE] =
        FIELD(VL53L8CX_REFLECTANCE_BH, reflectance, "reflectance_percent", true),
    [VL53L8CX_OUT_TARGET_STATUS] =
        FIELD(VL53L8CX_TARGET_STATUS_BH, target_status, "target_status", true),
    [VL53L8CX_OUT_MOTION] = {.header = VL53L8CX_MOTION_DETECT_BH},
};

uint32_t vl53l8cx_output_enables(uint32_t requested)
{
    /* The ULD uses the count to assign status 255 to empty zones. */
    if (requested & (1U << VL53L8CX_OUT_TARGET_STATUS)) {
        requested |= 1U << VL53L8CX_OUT_TARGET_COUNT;
    }
    return requested | 0x07U; /* Start, metadata and common data. */
}

static uint32_t block_header(const vl53l8cx_output_field *field, uint8_t zones)
{
    if (field->capacity == 0) {
        return field->header;
    }
    uint32_t count = field->per_target ? zones * VL53L8CX_NB_TARGET_PER_ZONE : zones;
    return (field->header & 0xffff000fU) | (count << 4);
}

static uint32_t payload_size(uint32_t header)
{
    uint32_t count = (header >> 4) & 0xfffU;
    uint32_t type = header & 0xfU;
    return type > 1 && type < 13 ? count * type : count;
}

uint32_t vl53l8cx_output_list(uint32_t *list, uint32_t enabled, uint8_t zones)
{
    uint32_t size = VL53L8CX_FRAME_HEADER_SIZE + VL53L8CX_FRAME_TRAILER_SIZE;
    for (unsigned int i = 0; i < VL53L8CX_OUTPUT_LIST_SIZE; ++i) {
        const vl53l8cx_output_field *field = &vl53l8cx_fields[i];
        list[i] = field->header;
        if (enabled & (1U << i)) {
            list[i] = block_header(field, zones);
            size += sizeof(list[i]) + payload_size(list[i]);
        }
    }
    return size;
}

bool vl53l8cx_decode_outputs(const VL53L8CX_Configuration *config,
                             VL53L8CX_ResultsData *results)
{
    const uint8_t zones = config->platform.ranging_resolution;
    uint32_t remaining = vl53l8cx_output_enables(config->platform.outputs);
    /* The ULD has checked the frame size, word alignment and zone count. */
    const uint8_t *cursor = config->temp_buffer + VL53L8CX_FRAME_HEADER_SIZE;
    const uint8_t *end =
        config->temp_buffer + config->data_read_size - VL53L8CX_FRAME_TRAILER_SIZE;
    while (cursor < end) {
        uint32_t header;
        memcpy(&header, cursor, sizeof(header));
        cursor += sizeof(header);
        uint32_t size = payload_size(header);
        if (size % sizeof(header) != 0 || size > (size_t)(end - cursor)) {
            return false;
        }
        for (unsigned int i = 0; i < VL53L8CX_OUTPUT_LIST_SIZE; ++i) {
            const vl53l8cx_output_field *field = &vl53l8cx_fields[i];
            if ((header >> 16) != (field->header >> 16)) {
                continue;
            }
            uint32_t bit = 1U << i;
            if (!(remaining & bit)) {
                return false;
            }
            remaining &= ~bit;
            if (field->capacity != 0) {
                if (header != block_header(field, zones) || size > field->capacity) {
                    return false;
                }
                memcpy((uint8_t *)results + field->offset, cursor, size);
            } else if (size != payload_size(field->header)) {
                return false;
            } else if (i == VL53L8CX_OUT_METADATA) {
                results->silicon_temp_degc = (int8_t)cursor[8];
            }
            break;
        }
        cursor += size;
    }
    return remaining == 0;
}
