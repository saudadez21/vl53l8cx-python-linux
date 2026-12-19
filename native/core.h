#ifndef VL53L8CX_CORE_H
#define VL53L8CX_CORE_H

#include <stdbool.h>
#include <stdint.h>

#include "gpio.h"
#include "vl53l8cx_api.h"

typedef struct vl53l8cx_sensor vl53l8cx_sensor;

typedef enum {
    VL53L8CX_BUS_I2C = 1,
    VL53L8CX_BUS_SPI,
} vl53l8cx_bus;

typedef struct {
    const char *device;
    vl53l8cx_bus bus;
    union {
        uint32_t address7;
        uint32_t speed_hz;
    } link;
} vl53l8cx_endpoint;

typedef struct {
    vl53l8cx_gpio_line interrupt;
    vl53l8cx_gpio_line sync;
    vl53l8cx_gpio_line lp;
} vl53l8cx_pins;

typedef struct {
    uint32_t grid_size;
    uint32_t frequency_hz;
    uint32_t mode;
    uint32_t integration_time_ms;
    uint32_t target_order;
    uint32_t sharpener_percent;
    uint32_t xtalk_margin_kcps_per_spad;
    uint32_t vhv_repeat_count;
    uint32_t outputs;
    uint32_t motion_min_mm;
    uint32_t motion_max_mm;
    bool external_sync;
    bool has_integration_time;
    bool has_sharpener;
    bool has_motion_config;
} vl53l8cx_ranging_config;

typedef enum {
    VL53L8CX_OK,
    VL53L8CX_NOT_READY,
    VL53L8CX_INVALID_ARGUMENT,
    VL53L8CX_INVALID_STATE,
    VL53L8CX_DEVICE_ERROR,
    VL53L8CX_READ_TIMEOUT,
    VL53L8CX_INTERRUPTED,
} vl53l8cx_result_code;

typedef struct {
    vl53l8cx_result_code code;
    /* Static operation or validation text. Zero values indicate no error. */
    const char *operation;
    int error;
    uint8_t uld_status;
} vl53l8cx_result;

typedef struct {
    uint8_t resolution;
    uint8_t target_slots;
    uint32_t outputs;
    VL53L8CX_ResultsData data;
} vl53l8cx_frame;

/* A blocking reader invokes this callback with no sensor lock held. */
typedef bool (*vl53l8cx_cancel_read)(void *context);

vl53l8cx_result vl53l8cx_sensor_probe(const vl53l8cx_endpoint *endpoint,
                                      bool *detected);
vl53l8cx_result vl53l8cx_sensor_open(const vl53l8cx_endpoint *endpoint,
                                     const vl53l8cx_pins *pins, uint32_t target_slots,
                                     vl53l8cx_sensor **sensor);
vl53l8cx_result vl53l8cx_sensor_start(vl53l8cx_sensor *sensor,
                                      const vl53l8cx_ranging_config *settings,
                                      uint64_t *generation);
vl53l8cx_result vl53l8cx_sensor_trigger(vl53l8cx_sensor *sensor);
vl53l8cx_result vl53l8cx_sensor_set_sleep(vl53l8cx_sensor *sensor, bool sleeping);
vl53l8cx_result vl53l8cx_sensor_calibrate_xtalk(vl53l8cx_sensor *sensor,
                                                uint32_t distance_mm,
                                                uint32_t reflectance_percent,
                                                uint32_t samples);
vl53l8cx_result
vl53l8cx_sensor_get_xtalk_calibration(vl53l8cx_sensor *sensor,
                                      uint8_t data[VL53L8CX_XTALK_BUFFER_SIZE]);
vl53l8cx_result
vl53l8cx_sensor_set_xtalk_calibration(vl53l8cx_sensor *sensor,
                                      const uint8_t data[VL53L8CX_XTALK_BUFFER_SIZE]);
vl53l8cx_result vl53l8cx_sensor_set_lp(vl53l8cx_sensor *sensor, bool enabled);
vl53l8cx_result vl53l8cx_sensor_set_i2c_address(vl53l8cx_sensor *sensor,
                                                unsigned int address7);
vl53l8cx_result vl53l8cx_sensor_try_read(vl53l8cx_sensor *sensor,
                                         vl53l8cx_frame *frame);
/* Timeout is in seconds. Zero makes one attempt, and in-flight I/O can run longer. */
vl53l8cx_result vl53l8cx_sensor_read(vl53l8cx_sensor *sensor, double timeout,
                                     vl53l8cx_cancel_read cancel, void *context,
                                     vl53l8cx_frame *frame);
vl53l8cx_result vl53l8cx_sensor_stop(vl53l8cx_sensor *sensor);
void vl53l8cx_sensor_stop_if_current(vl53l8cx_sensor *sensor, uint64_t generation);
vl53l8cx_result vl53l8cx_sensor_close(vl53l8cx_sensor *sensor);
bool vl53l8cx_sensor_closed(vl53l8cx_sensor *sensor);

/* The caller must ensure the handle is no longer in use before destroying it. */
void vl53l8cx_sensor_destroy(vl53l8cx_sensor *sensor);

#endif
