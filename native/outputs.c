#include "outputs.h"

#include <string.h>

#include "vl53l8cx_plugin_xtalk.h"

/* With four-slot buffers, the ULD header supplies the multi-target block IDs.
 * single_index is the corresponding one-slot ID, or zero for shared IDs. */
#define FIELD(header, single_index, member, name, layout)                              \
    {header,                                                                           \
     single_index,                                                                     \
     offsetof(VL53L8CX_ResultsData, member),                                           \
     sizeof(((VL53L8CX_ResultsData *)0)->member),                                      \
     name,                                                                             \
     layout}

const vl53l8cx_output_field vl53l8cx_fields[VL53L8CX_OUTPUT_LIST_SIZE] = {
    [VL53L8CX_OUT_START] = {.header = VL53L8CX_START_BH},
    [VL53L8CX_OUT_METADATA] = {.header = VL53L8CX_METADATA_BH},
    [VL53L8CX_OUT_COMMON] = {.header = VL53L8CX_COMMONDATA_BH},
    [VL53L8CX_OUT_AMBIENT_PER_SPAD] =
        FIELD(VL53L8CX_AMBIENT_RATE_BH, 0, ambient_per_spad, "ambient_per_spad_kcps",
              VL53L8CX_PER_ZONE),
    [VL53L8CX_OUT_SPADS_ENABLED] = FIELD(VL53L8CX_SPAD_COUNT_BH, 0, nb_spads_enabled,
                                         "spads_enabled", VL53L8CX_PER_ZONE),
    [VL53L8CX_OUT_TARGET_COUNT] =
        FIELD(VL53L8CX_NB_TARGET_DETECTED_BH, 0xDB84, nb_target_detected,
              "target_count", VL53L8CX_PER_ZONE),
    [VL53L8CX_OUT_SIGNAL_PER_SPAD] =
        FIELD(VL53L8CX_SIGNAL_RATE_BH, 0xDBC4, signal_per_spad, "signal_per_spad_kcps",
              VL53L8CX_PER_TARGET),
    [VL53L8CX_OUT_RANGE_SIGMA] =
        FIELD(VL53L8CX_RANGE_SIGMA_MM_BH, 0xDEC4, range_sigma_mm, "range_sigma_mm",
              VL53L8CX_PER_TARGET),
    [VL53L8CX_OUT_DISTANCE] = FIELD(VL53L8CX_DISTANCE_BH, 0xDF44, distance_mm,
                                    "distance_mm", VL53L8CX_PER_TARGET),
    [VL53L8CX_OUT_REFLECTANCE] = FIELD(VL53L8CX_REFLECTANCE_BH, 0xE044, reflectance,
                                       "reflectance_percent", VL53L8CX_PER_TARGET),
    [VL53L8CX_OUT_TARGET_STATUS] =
        FIELD(VL53L8CX_TARGET_STATUS_BH, 0xE084, target_status, "target_status",
              VL53L8CX_PER_TARGET),
    /* With the bundled firmware, 0xD858 reports motion for every slot count.
     * The ULD's multi-target ID (0xCC50) returns unrelated data. */
    [VL53L8CX_OUT_MOTION] =
        FIELD(0xD85808C0U, 0, motion_indicator, "motion", VL53L8CX_FIXED),
};

uint8_t vl53l8cx_reset_pipeline(VL53L8CX_Configuration *config)
{
    uint8_t slots = config->platform.target_slots;
    uint8_t pipe[] = {slots, 0, 1, 0};
    uint8_t status =
        vl53l8cx_dci_write_data(config, pipe, VL53L8CX_DCI_PIPE_CONTROL, sizeof(pipe));
    if (status != VL53L8CX_STATUS_OK) {
        return status;
    }
    /* ST processes two targets internally even with a single output slot. */
    uint8_t targets = slots == 1 ? 2 : slots;
    status = vl53l8cx_dci_replace_data(
        config, config->temp_buffer, VL53L8CX_DCI_FW_NB_TARGET, 16, &targets, 1, 0x0C);
    if (status != VL53L8CX_STATUS_OK) {
        return status;
    }
    /* Calibration can follow continuous ranging, which clears this flag. */
    uint32_t single_range = 1;
    return vl53l8cx_dci_write_data(config, (uint8_t *)&single_range,
                                   VL53L8CX_DCI_SINGLE_RANGE, sizeof(single_range));
}

uint32_t vl53l8cx_output_enables(uint32_t requested)
{
    /* The ULD uses the count to assign status 255 to empty zones. */
    if (requested & (1U << VL53L8CX_OUT_TARGET_STATUS)) {
        requested |= 1U << VL53L8CX_OUT_TARGET_COUNT;
    }
    return requested | 0x07U; /* Start, metadata and common data. */
}

static uint32_t block_header(const vl53l8cx_output_field *field, uint8_t zones,
                             uint8_t target_slots)
{
    uint32_t header = field->header;
    if (target_slots == 1 && field->single_index != 0) {
        header = ((uint32_t)field->single_index << 16) | (header & 0xffffU);
    }
    /* Leave the ULD's default element count in disabled blocks. */
    if (field->layout != VL53L8CX_FIXED && zones != 0) {
        uint32_t count =
            field->layout == VL53L8CX_PER_TARGET ? zones * target_slots : zones;
        header = (header & 0xffff000fU) | (count << 4);
    }
    return header;
}

static uint32_t payload_size(uint32_t header)
{
    uint32_t count = (header >> 4) & 0xfffU;
    uint32_t type = header & 0xfU;
    return type > 1 && type < 13 ? count * type : count;
}

bool vl53l8cx_valid_xtalk(const uint8_t data[VL53L8CX_XTALK_BUFFER_SIZE])
{
    /* A saved calibration is a sequence of firmware writes. Check the block
     * headers against ST's read command, excluding its prefix and footer. */
    static const uint8_t footer[] = {0, 0, 0, 0x0f, 0, 1, 3, 4};
    const size_t end = VL53L8CX_XTALK_BUFFER_SIZE - sizeof(footer);
    size_t offset = 0;
    for (size_t i = 4; i < sizeof(VL53L8CX_GET_XTALK_CMD) - 8; i += 4) {
        const uint8_t *header = VL53L8CX_GET_XTALK_CMD + i;
        if (offset + 4 > end || memcmp(data + offset, header, 4) != 0) {
            return false;
        }
        offset += 4 + payload_size(((uint32_t)header[2] << 8) | header[3]);
    }
    return offset == end && memcmp(data + end, footer, sizeof(footer)) == 0;
}

uint32_t vl53l8cx_output_list(uint32_t *list, uint32_t enabled, uint8_t zones,
                              uint8_t target_slots)
{
    uint32_t size = VL53L8CX_FRAME_HEADER_SIZE + VL53L8CX_FRAME_TRAILER_SIZE;
    for (unsigned int i = 0; i < VL53L8CX_OUTPUT_LIST_SIZE; ++i) {
        const vl53l8cx_output_field *field = &vl53l8cx_fields[i];
        bool selected = (enabled & (1U << i)) != 0;
        list[i] = block_header(field, selected ? zones : 0, target_slots);
        if (selected) {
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
            uint32_t expected =
                block_header(field, zones, config->platform.target_slots);
            if ((header >> 16) != (expected >> 16)) {
                continue;
            }
            uint32_t bit = 1U << i;
            if (!(remaining & bit)) {
                return false;
            }
            remaining &= ~bit;
            if (field->capacity != 0) {
                if (header != expected || size > field->capacity) {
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
    if (remaining != 0) {
        return false;
    }
    if (config->platform.outputs & (1U << VL53L8CX_OUT_MOTION)) {
        size_t count = results->motion_indicator.nb_of_aggregates;
        uint32_t *values = results->motion_indicator.motion;
        /* The plugin configures a 4x4 group map on both grids. */
        if (count != 16 ||
            results->motion_indicator.nb_of_detected_aggregates > count) {
            return false;
        }
        /* ST scales the per-group values only, leaving both global indicators raw. */
        for (size_t i = 0; i < count; ++i) {
            values[i] /= 65535U;
        }
    }
    return true;
}
