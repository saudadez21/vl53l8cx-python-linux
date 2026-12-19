#define _POSIX_C_SOURCE 200809L

#include "core.h"

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include "outputs.h"
#include "vl53l8cx_plugin_motion_indicator.h"
#include "vl53l8cx_plugin_xtalk.h"

typedef enum {
    SENSOR_CLOSED,
    SENSOR_IDLE,
    SENSOR_SLEEPING,
    SENSOR_RANGING,
    SENSOR_NEEDS_STOP,
} sensor_state;

struct vl53l8cx_sensor {
    pthread_mutex_t mutex;
    pthread_rwlock_t interrupt_lock;
    VL53L8CX_Configuration config;
    uint64_t generation;
    sensor_state state;
    vl53l8cx_bus bus;
    int interrupt_fd;
    int lp_fd;
    bool lp_enabled;
};

static vl53l8cx_result error_result(const char *operation, int error)
{
    return (vl53l8cx_result){
        .code = VL53L8CX_DEVICE_ERROR, .operation = operation, .error = error};
}

static vl53l8cx_result uld_result(const VL53L8CX_Configuration *config,
                                  const char *operation, uint8_t status)
{
    int error = config->platform.io_error;
    if (error != 0 || status != VL53L8CX_STATUS_OK) {
        return (vl53l8cx_result){.code = VL53L8CX_DEVICE_ERROR,
                                 .operation = operation,
                                 .error = error,
                                 .uld_status = status};
    }
    return (vl53l8cx_result){0};
}

static vl53l8cx_result invalid_argument(const char *message)
{
    return (vl53l8cx_result){.code = VL53L8CX_INVALID_ARGUMENT, .operation = message};
}

static vl53l8cx_result invalid_state(const char *message)
{
    return (vl53l8cx_result){.code = VL53L8CX_INVALID_STATE, .operation = message};
}

static bool valid_i2c_address(uint32_t address)
{
    return address >= 0x08 && address <= 0x77;
}

/* Open the transport and check identity for both probe and ranging. */
static vl53l8cx_result connect_device(VL53L8CX_Configuration *config,
                                      const vl53l8cx_endpoint *endpoint, bool *detected)
{
    int error;
    const char *operation;
    *detected = false;
    if (endpoint->device == NULL) {
        return invalid_argument("device path is required");
    }
    switch (endpoint->bus) {
        case VL53L8CX_BUS_I2C:
            if (!valid_i2c_address(endpoint->link.address7)) {
                return invalid_argument("I2C address must be between 0x08 and 0x77");
            }
            operation = "open I2C adapter";
            error = vl53l8cx_i2c_open(&config->platform, endpoint->device,
                                      (uint8_t)endpoint->link.address7);
            break;
        case VL53L8CX_BUS_SPI:
            if (endpoint->link.speed_hz == 0 ||
                endpoint->link.speed_hz > VL53L8CX_SPI_MAX_SPEED_HZ) {
                return invalid_argument(
                    "SPI clock speed must be from 1 through 3000000 Hz");
            }
            operation = "open SPI device";
            error = vl53l8cx_spi_open(&config->platform, endpoint->device,
                                      endpoint->link.speed_hz);
            break;
        default:
            return invalid_argument("bus must be I2C or SPI");
    }
    if (error != 0) {
        return error_result(operation, error);
    }

    uint8_t alive = 0;
    uint8_t status = vl53l8cx_is_alive(config, &alive);
    vl53l8cx_result result = uld_result(config, "detect VL53L8CX", status);
    *detected = result.code == VL53L8CX_OK && alive != 0;
    return result;
}

vl53l8cx_result vl53l8cx_sensor_probe(const vl53l8cx_endpoint *endpoint, bool *detected)
{
    VL53L8CX_Configuration config = {0};
    vl53l8cx_result result = connect_device(&config, endpoint, detected);
    int error = vl53l8cx_platform_close(&config.platform);
    return result.code == VL53L8CX_OK && error != 0
               ? error_result("close device", error)
               : result;
}

static vl53l8cx_result request_pins(vl53l8cx_sensor *sensor, const vl53l8cx_pins *pins)
{
    if (pins == NULL) {
        return (vl53l8cx_result){0};
    }
    if (pins->interrupt.chip != NULL) {
        int error = vl53l8cx_gpio_request(&pins->interrupt, false, false,
                                          &sensor->interrupt_fd);
        if (error != 0) {
            return error_result("request INT GPIO", error);
        }
    }
    if (pins->sync.chip != NULL) {
        int error = vl53l8cx_gpio_request(&pins->sync, true, false,
                                          &sensor->config.platform.sync_fd);
        if (error != 0) {
            return error_result("request SYNC GPIO", error);
        }
    }
    if (pins->lp.chip != NULL) {
        int error = vl53l8cx_gpio_request(&pins->lp, true, true, &sensor->lp_fd);
        if (error != 0) {
            return error_result("request LP GPIO", error);
        }
    }
    return (vl53l8cx_result){0};
}

vl53l8cx_result vl53l8cx_sensor_open(const vl53l8cx_endpoint *endpoint,
                                     const vl53l8cx_pins *pins, uint32_t target_slots,
                                     vl53l8cx_sensor **out_sensor)
{
    *out_sensor = NULL;
    if (target_slots < 1 || target_slots > VL53L8CX_NB_TARGET_PER_ZONE) {
        return invalid_argument("target_slots must be between 1 and 4");
    }
    if (pins != NULL && pins->lp.chip != NULL && endpoint->bus != VL53L8CX_BUS_I2C) {
        return invalid_argument("LP GPIO requires I2C");
    }
    vl53l8cx_sensor *sensor = calloc(1, sizeof(*sensor));
    if (sensor == NULL) {
        return error_result("allocate sensor", ENOMEM);
    }
    int error = pthread_mutex_init(&sensor->mutex, NULL);
    if (error != 0) {
        free(sensor);
        return error_result("initialize sensor mutex", error);
    }
    error = pthread_rwlock_init(&sensor->interrupt_lock, NULL);
    if (error != 0) {
        pthread_mutex_destroy(&sensor->mutex);
        free(sensor);
        return error_result("initialize INT GPIO lock", error);
    }

    sensor->bus = endpoint->bus;
    sensor->config.platform.target_slots = (uint8_t)target_slots;
    sensor->interrupt_fd = -1;
    sensor->config.platform.sync_fd = -1;
    sensor->lp_fd = -1;
    sensor->lp_enabled = true;

    bool detected = false;
    vl53l8cx_result result = request_pins(sensor, pins);
    if (result.code == VL53L8CX_OK) {
        result = connect_device(&sensor->config, endpoint, &detected);
    }
    if (result.code == VL53L8CX_OK) {
        if (detected) {
            uint8_t status = vl53l8cx_init(&sensor->config);
            result = uld_result(&sensor->config, "initialize VL53L8CX", status);
        } else {
            result = error_result("detect VL53L8CX", ENODEV);
        }
    }
    if (result.code != VL53L8CX_OK) {
        vl53l8cx_sensor_destroy(sensor);
    } else {
        sensor->state = SENSOR_IDLE;
        *out_sensor = sensor;
    }
    return result;
}

static vl53l8cx_result uld_poll_result(const VL53L8CX_Configuration *config,
                                       const char *operation, uint8_t status)
{
    vl53l8cx_result result = uld_result(config, operation, status);
    if (result.error == 0 && status == VL53L8CX_STATUS_TIMEOUT_ERROR) {
        result.error = ETIMEDOUT;
    }
    return result;
}

/* The caller holds the mutex, or has exclusive ownership during teardown. */
static vl53l8cx_result stop_locked(vl53l8cx_sensor *sensor)
{
    if (sensor->state != SENSOR_RANGING && sensor->state != SENSOR_NEEDS_STOP) {
        return (vl53l8cx_result){0};
    }

    sensor->config.platform.io_error = 0;
    uint8_t status = vl53l8cx_stop_ranging(&sensor->config);
    vl53l8cx_result result = uld_poll_result(&sensor->config, "stop ranging", status);
    sensor->state = result.code == VL53L8CX_OK ? SENSOR_IDLE : SENSOR_NEEDS_STOP;
    return result;
}

static vl53l8cx_result close_pin(int *fd, const char *operation, vl53l8cx_result result)
{
    if (*fd >= 0) {
        int error = close(*fd) == 0 ? 0 : errno;
        *fd = -1;
        if (error != 0 && result.code == VL53L8CX_OK) {
            return error_result(operation, error);
        }
    }
    return result;
}

static vl53l8cx_result close_locked(vl53l8cx_sensor *sensor)
{
    vl53l8cx_result result = stop_locked(sensor);
    int error = vl53l8cx_platform_close(&sensor->config.platform);
    if (result.code == VL53L8CX_OK && error != 0) {
        result = error_result("close device", error);
    }
    pthread_rwlock_wrlock(&sensor->interrupt_lock);
    result = close_pin(&sensor->interrupt_fd, "close INT GPIO", result);
    pthread_rwlock_unlock(&sensor->interrupt_lock);
    result = close_pin(&sensor->config.platform.sync_fd, "close SYNC GPIO", result);
    result = close_pin(&sensor->lp_fd, "close LP GPIO", result);
    sensor->state = SENSOR_CLOSED;
    return result;
}

static vl53l8cx_result validate_ranging_config(const vl53l8cx_ranging_config *settings)
{
    if (settings->grid_size != 4 && settings->grid_size != 8) {
        return invalid_argument("grid_size must be 4 or 8");
    }
    unsigned int max_frequency = settings->grid_size == 4 ? 60 : 15;
    if (settings->frequency_hz == 0 || settings->frequency_hz > max_frequency) {
        return invalid_argument(max_frequency == 60
                                    ? "frequency_hz must be between 1 and 60"
                                    : "frequency_hz must be between 1 and 15");
    }
    if (settings->mode != VL53L8CX_RANGING_MODE_AUTONOMOUS &&
        settings->mode != VL53L8CX_RANGING_MODE_CONTINUOUS) {
        return invalid_argument("invalid ranging mode");
    }
    if (settings->has_integration_time) {
        if (settings->integration_time_ms < 2 || settings->integration_time_ms > 1000) {
            return invalid_argument("integration_time_ms must be between 2 and 1000");
        }
        if (settings->mode == VL53L8CX_RANGING_MODE_CONTINUOUS) {
            return invalid_argument("integration_time_ms requires autonomous mode");
        }
    }
    if (settings->external_sync && settings->mode == VL53L8CX_RANGING_MODE_CONTINUOUS) {
        return invalid_argument("external synchronization requires autonomous mode");
    }
    if (settings->target_order != VL53L8CX_TARGET_ORDER_STRONGEST &&
        settings->target_order != VL53L8CX_TARGET_ORDER_CLOSEST) {
        return invalid_argument("invalid target_order");
    }
    if (settings->has_sharpener && settings->sharpener_percent > 99) {
        return invalid_argument("sharpener_percent must be between 0 and 99");
    }
    if (settings->xtalk_margin_kcps_per_spad > 10000) {
        return invalid_argument(
            "xtalk_margin_kcps_per_spad must be between 0 and 10000");
    }
    if (settings->outputs == 0 || (settings->outputs & ~VL53L8CX_OUTPUT_ALL) != 0) {
        return invalid_argument("outputs must select one or more fields");
    }
    if (settings->has_motion_config) {
        if (!(settings->outputs & (1U << VL53L8CX_OUT_MOTION))) {
            return invalid_argument("motion requires Output.MOTION");
        }
        uint32_t min_mm = settings->motion_min_mm;
        uint32_t max_mm = settings->motion_max_mm;
        if (min_mm < 400 || min_mm >= max_mm || max_mm > 4000) {
            return invalid_argument(
                "motion requires 400 <= min_distance_mm < max_distance_mm <= 4000");
        }
        if (max_mm - min_mm > 1500) {
            return invalid_argument("motion distance window cannot exceed 1500 mm");
        }
    }
    return (vl53l8cx_result){0};
}

static vl53l8cx_result configure_ranging(VL53L8CX_Configuration *config,
                                         uint8_t resolution,
                                         const vl53l8cx_ranging_config *settings)
{
    config->platform.io_error = 0;
    uint8_t status = vl53l8cx_set_resolution(config, resolution);
    vl53l8cx_result result = uld_result(config, "set ranging resolution", status);
    if (result.code != VL53L8CX_OK) {
        return result;
    }

    status = vl53l8cx_set_ranging_mode(config, (uint8_t)settings->mode);
    result = uld_result(config, "set ranging mode", status);
    if (result.code != VL53L8CX_OK) {
        return result;
    }

    status = vl53l8cx_set_ranging_frequency_hz(config, (uint8_t)settings->frequency_hz);
    result = uld_result(config, "set ranging frequency", status);
    if (result.code != VL53L8CX_OK) {
        return result;
    }

    if (settings->mode == VL53L8CX_RANGING_MODE_AUTONOMOUS) {
        /* Restore the ULD 2.0.1 default if no integration time was requested. */
        uint32_t time_ms =
            settings->has_integration_time ? settings->integration_time_ms : 10;
        status = vl53l8cx_set_integration_time_ms(config, time_ms);
        result = uld_result(config, "set integration time", status);
        if (result.code != VL53L8CX_OK) {
            return result;
        }
    }

    status = vl53l8cx_set_target_order(config, (uint8_t)settings->target_order);
    result = uld_result(config, "set target order", status);
    if (result.code != VL53L8CX_OK) {
        return result;
    }

    if (settings->has_sharpener) {
        status = vl53l8cx_set_sharpener_percent(config,
                                                (uint8_t)settings->sharpener_percent);
    } else {
        /* The ULD 2.0.1 default byte cannot be set with an integer percentage. */
        uint8_t raw_sharpener = 3;
        status = vl53l8cx_dci_replace_data(config, config->temp_buffer,
                                           VL53L8CX_DCI_SHARPENER, 16, &raw_sharpener,
                                           sizeof(raw_sharpener), 0xD);
    }
    result = uld_result(config, "set sharpener", status);
    if (result.code != VL53L8CX_OK) {
        return result;
    }

    status = vl53l8cx_set_xtalk_margin(config, settings->xtalk_margin_kcps_per_spad);
    result = uld_result(config, "set xtalk margin", status);
    if (result.code != VL53L8CX_OK) {
        return result;
    }

    status = vl53l8cx_set_VHV_repeat_count(config, settings->vhv_repeat_count);
    result = uld_result(config, "set VHV repeat count", status);
    if (result.code != VL53L8CX_OK) {
        return result;
    }

    if (settings->outputs & (1U << VL53L8CX_OUT_MOTION)) {
        VL53L8CX_Motion_Configuration motion;
        status = vl53l8cx_motion_indicator_init(config, &motion, resolution);
        result = uld_result(config, "initialize motion indicator", status);
        if (result.code != VL53L8CX_OK) {
            return result;
        }
        if (settings->has_motion_config &&
            (settings->motion_min_mm != 400 || settings->motion_max_mm != 1500)) {
            status = vl53l8cx_motion_indicator_set_distance_motion(
                config, &motion, (uint16_t)settings->motion_min_mm,
                (uint16_t)settings->motion_max_mm);
            result = uld_result(config, "set motion distance window", status);
            if (result.code != VL53L8CX_OK) {
                return result;
            }
        }
    }

    if (config->platform.sync_fd >= 0) {
        int error = vl53l8cx_gpio_set(config->platform.sync_fd, false);
        if (error != 0) {
            return error_result("drive SYNC GPIO low", error);
        }
        status = vl53l8cx_set_external_sync_pin_enable(config, settings->external_sync);
        result = uld_result(config, "configure external synchronization", status);
    }
    return result;
}

static vl53l8cx_result start_locked(vl53l8cx_sensor *sensor,
                                    const vl53l8cx_ranging_config *settings)
{
    if (sensor->state == SENSOR_CLOSED) {
        return invalid_state("sensor is closed");
    }
    if (sensor->state == SENSOR_SLEEPING) {
        return invalid_state("wake the sensor before starting ranging");
    }
    if (sensor->state != SENSOR_IDLE) {
        return invalid_state("stop the current ranging session first");
    }
    if (!sensor->lp_enabled) {
        return invalid_state("enable I2C through LP before starting ranging");
    }
    if (settings->external_sync && sensor->config.platform.sync_fd < 0) {
        return invalid_argument("external synchronization requires a SYNC GPIO");
    }

    uint8_t resolution =
        settings->grid_size == 4 ? VL53L8CX_RESOLUTION_4X4 : VL53L8CX_RESOLUTION_8X8;
    vl53l8cx_result result = configure_ranging(&sensor->config, resolution, settings);
    if (result.code != VL53L8CX_OK) {
        return result;
    }

    /* A failed ULD start may have already started the hardware. */
    ++sensor->generation;
    sensor->config.platform.outputs = settings->outputs;
    sensor->config.platform.external_sync = settings->external_sync;
    sensor->state = SENSOR_NEEDS_STOP;
    uint8_t status = vl53l8cx_start_ranging(&sensor->config);
    result = uld_result(&sensor->config, "start ranging", status);
    if (result.code == VL53L8CX_OK &&
        sensor->config.platform.ranging_resolution != resolution) {
        result = error_result("verify ranging resolution", EPROTO);
    }
    if (result.code == VL53L8CX_OK) {
        sensor->state = SENSOR_RANGING;
    } else {
        (void)stop_locked(sensor);
    }
    return result;
}

vl53l8cx_result vl53l8cx_sensor_start(vl53l8cx_sensor *sensor,
                                      const vl53l8cx_ranging_config *settings,
                                      uint64_t *generation)
{
    vl53l8cx_result result = validate_ranging_config(settings);
    if (result.code != VL53L8CX_OK) {
        return result;
    }

    pthread_mutex_lock(&sensor->mutex);
    result = start_locked(sensor, settings);
    if (generation != NULL) {
        *generation = sensor->generation;
    }
    pthread_mutex_unlock(&sensor->mutex);
    return result;
}

vl53l8cx_result vl53l8cx_sensor_trigger(vl53l8cx_sensor *sensor)
{
    pthread_mutex_lock(&sensor->mutex);
    vl53l8cx_result result = {0};
    if (sensor->state == SENSOR_RANGING && sensor->config.platform.external_sync) {
        int error = vl53l8cx_gpio_pulse(sensor->config.platform.sync_fd);
        if (error != 0) {
            result = error_result("pulse SYNC GPIO", error);
        }
    } else {
        result = invalid_state("externally triggered ranging is not active");
    }
    pthread_mutex_unlock(&sensor->mutex);
    return result;
}

static vl53l8cx_result set_sleep_locked(vl53l8cx_sensor *sensor, bool sleeping)
{
    if (sensor->state == SENSOR_CLOSED) {
        return invalid_state("sensor is closed");
    }
    if (sensor->state != SENSOR_IDLE && sensor->state != SENSOR_SLEEPING) {
        return invalid_state("stop ranging before changing power mode");
    }
    if (!sensor->lp_enabled) {
        return invalid_state("enable I2C through LP before changing power mode");
    }

    sensor_state next = sleeping ? SENSOR_SLEEPING : SENSOR_IDLE;
    if (sensor->state == next) {
        return (vl53l8cx_result){0};
    }

    sensor->config.platform.io_error = 0;
    uint8_t mode = sleeping ? VL53L8CX_POWER_MODE_SLEEP : VL53L8CX_POWER_MODE_WAKEUP;
    uint8_t status = vl53l8cx_set_power_mode(&sensor->config, mode);
    vl53l8cx_result result =
        uld_poll_result(&sensor->config, sleeping ? "sleep" : "wake", status);
    if (result.code == VL53L8CX_OK) {
        sensor->state = next;
    } else {
        /* The power register may have changed even if the acknowledgement failed. */
        (void)close_locked(sensor);
    }
    return result;
}

vl53l8cx_result vl53l8cx_sensor_set_sleep(vl53l8cx_sensor *sensor, bool sleeping)
{
    pthread_mutex_lock(&sensor->mutex);
    vl53l8cx_result result = set_sleep_locked(sensor, sleeping);
    pthread_mutex_unlock(&sensor->mutex);
    return result;
}

static vl53l8cx_result prepare_xtalk_locked(vl53l8cx_sensor *sensor)
{
    if (sensor->state != SENSOR_IDLE) {
        return invalid_state("xtalk calibration requires an awake, stopped sensor");
    }
    if (!sensor->lp_enabled) {
        return invalid_state("enable I2C through LP before xtalk calibration");
    }
    sensor->config.platform.io_error = 0;
    return (vl53l8cx_result){0};
}

static vl53l8cx_result finish_xtalk_locked(vl53l8cx_sensor *sensor,
                                           const char *operation, uint8_t status)
{
    vl53l8cx_result result = uld_poll_result(&sensor->config, operation, status);
    if (result.code != VL53L8CX_OK) {
        /* Even a calibration read temporarily reconfigures the sensor for 8x8. */
        (void)close_locked(sensor);
    }
    return result;
}

vl53l8cx_result vl53l8cx_sensor_calibrate_xtalk(vl53l8cx_sensor *sensor,
                                                uint32_t distance_mm,
                                                uint32_t reflectance_percent,
                                                uint32_t samples)
{
    if (distance_mm < 600 || distance_mm > 3000) {
        return invalid_argument("distance_mm must be between 600 and 3000");
    }
    if (reflectance_percent < 1 || reflectance_percent > 99) {
        return invalid_argument("reflectance_percent must be between 1 and 99");
    }
    if (samples < 1 || samples > 16) {
        return invalid_argument("samples must be between 1 and 16");
    }

    pthread_mutex_lock(&sensor->mutex);
    vl53l8cx_result result = prepare_xtalk_locked(sensor);
    if (result.code == VL53L8CX_OK) {
        /* Calibration runs independently of the last session's SYNC setting. */
        sensor->config.platform.external_sync = false;
        uint8_t status =
            vl53l8cx_calibrate_xtalk(&sensor->config, (uint16_t)reflectance_percent,
                                     (uint8_t)samples, (uint16_t)distance_mm);
        result = finish_xtalk_locked(sensor, "calibrate xtalk", status);
    }
    pthread_mutex_unlock(&sensor->mutex);
    return result;
}

vl53l8cx_result
vl53l8cx_sensor_get_xtalk_calibration(vl53l8cx_sensor *sensor,
                                      uint8_t data[VL53L8CX_XTALK_BUFFER_SIZE])
{
    pthread_mutex_lock(&sensor->mutex);
    vl53l8cx_result result = prepare_xtalk_locked(sensor);
    if (result.code == VL53L8CX_OK) {
        uint8_t status = vl53l8cx_get_caldata_xtalk(&sensor->config, data);
        result = finish_xtalk_locked(sensor, "read xtalk calibration", status);
    }
    pthread_mutex_unlock(&sensor->mutex);
    return result;
}

vl53l8cx_result
vl53l8cx_sensor_set_xtalk_calibration(vl53l8cx_sensor *sensor,
                                      const uint8_t data[VL53L8CX_XTALK_BUFFER_SIZE])
{
    if (!vl53l8cx_valid_xtalk(data)) {
        return invalid_argument("invalid xtalk calibration block layout");
    }
    pthread_mutex_lock(&sensor->mutex);
    vl53l8cx_result result = prepare_xtalk_locked(sensor);
    if (result.code == VL53L8CX_OK) {
        /* ST's setter only copies its input into the device configuration. */
        uint8_t status = vl53l8cx_set_caldata_xtalk(&sensor->config, (uint8_t *)data);
        result = finish_xtalk_locked(sensor, "restore xtalk calibration", status);
    }
    pthread_mutex_unlock(&sensor->mutex);
    return result;
}

static vl53l8cx_result set_lp_locked(vl53l8cx_sensor *sensor, bool enabled)
{
    if (sensor->state != SENSOR_IDLE) {
        return invalid_state("LP control requires an awake, stopped sensor");
    }
    if (sensor->lp_fd < 0) {
        return invalid_state("LP GPIO is not configured");
    }
    int error = vl53l8cx_gpio_set(sensor->lp_fd, enabled);
    if (error != 0) {
        return error_result("set LP GPIO", error);
    }
    sensor->lp_enabled = enabled;
    return (vl53l8cx_result){0};
}

vl53l8cx_result vl53l8cx_sensor_set_lp(vl53l8cx_sensor *sensor, bool enabled)
{
    pthread_mutex_lock(&sensor->mutex);
    vl53l8cx_result result = set_lp_locked(sensor, enabled);
    pthread_mutex_unlock(&sensor->mutex);
    return result;
}

static vl53l8cx_result set_i2c_address_locked(vl53l8cx_sensor *sensor, uint8_t address7)
{
    if (sensor->bus != VL53L8CX_BUS_I2C) {
        return invalid_argument("changing a sensor address requires I2C");
    }
    if (sensor->state != SENSOR_IDLE || !sensor->lp_enabled) {
        return invalid_state(
            "changing an address requires an awake, stopped I2C sensor with LP high");
    }
    uint16_t address = (uint16_t)address7 << 1;
    if (address == sensor->config.platform.address) {
        return (vl53l8cx_result){0};
    }

    /* Check kernel client ownership before writing the sensor address register. */
    int error = vl53l8cx_i2c_select_address(sensor->config.platform.fd, address7);
    if (error != 0) {
        return error_result("select new I2C address", error);
    }
    sensor->config.platform.io_error = 0;
    uint8_t status = vl53l8cx_set_i2c_address(&sensor->config, address);
    vl53l8cx_result result = uld_result(&sensor->config, "change I2C address", status);
    if (result.code != VL53L8CX_OK) {
        /* The sensor could already be listening at either address. */
        (void)close_locked(sensor);
    }
    return result;
}

vl53l8cx_result vl53l8cx_sensor_set_i2c_address(vl53l8cx_sensor *sensor,
                                                unsigned int address7)
{
    if (!valid_i2c_address(address7)) {
        return invalid_argument("I2C address must be between 0x08 and 0x77");
    }
    pthread_mutex_lock(&sensor->mutex);
    vl53l8cx_result result = set_i2c_address_locked(sensor, (uint8_t)address7);
    pthread_mutex_unlock(&sensor->mutex);
    return result;
}

static vl53l8cx_result read_locked(vl53l8cx_sensor *sensor, vl53l8cx_frame *frame)
{
    if (sensor->state == SENSOR_CLOSED) {
        return invalid_state("sensor is closed");
    }
    if (sensor->state != SENSOR_RANGING) {
        return invalid_state("ranging has not started");
    }

    uint8_t ready = 0;
    sensor->config.platform.io_error = 0;
    uint8_t status = vl53l8cx_check_data_ready(&sensor->config, &ready);
    vl53l8cx_result result =
        uld_result(&sensor->config, "check data readiness", status);
    if (result.code != VL53L8CX_OK) {
        return result;
    }
    if (!ready) {
        return (vl53l8cx_result){.code = VL53L8CX_NOT_READY};
    }

    status = vl53l8cx_get_ranging_data(&sensor->config, &frame->data);
    result = uld_result(&sensor->config, "read ranging data", status);
    if (result.code != VL53L8CX_OK) {
        if (result.error == 0 && status == VL53L8CX_STATUS_CORRUPTED_FRAME) {
            result.error = EPROTO;
        }
        return result;
    }

    frame->resolution = sensor->config.platform.ranging_resolution;
    frame->target_slots = sensor->config.platform.target_slots;
    frame->outputs = sensor->config.platform.outputs;
    return result;
}

vl53l8cx_result vl53l8cx_sensor_try_read(vl53l8cx_sensor *sensor, vl53l8cx_frame *frame)
{
    pthread_mutex_lock(&sensor->mutex);
    vl53l8cx_result result = read_locked(sensor, frame);
    pthread_mutex_unlock(&sensor->mutex);
    return result;
}

static double monotonic_seconds(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return -1.0;
    }
    return (double)now.tv_sec + (double)now.tv_nsec * 1e-9;
}

static vl53l8cx_result read_with_deadline_locked(vl53l8cx_sensor *sensor,
                                                 double deadline, vl53l8cx_frame *frame)
{
    if (sensor->state == SENSOR_RANGING) {
        double now = monotonic_seconds();
        if (now < 0) {
            return error_result("read monotonic clock", errno);
        }
        if (now >= deadline) {
            return (vl53l8cx_result){.code = VL53L8CX_READ_TIMEOUT};
        }
    }
    return read_locked(sensor, frame);
}

static int wait_for_interrupt(vl53l8cx_sensor *sensor, int timeout_ms)
{
    /* Drop the INT lock before taking the session mutex or checking signals. */
    int error = pthread_rwlock_rdlock(&sensor->interrupt_lock);
    if (error != 0) {
        return error;
    }
    if (sensor->interrupt_fd >= 0) {
        bool edge;
        error = vl53l8cx_gpio_wait(sensor->interrupt_fd, timeout_ms, &edge);
    }
    pthread_rwlock_unlock(&sensor->interrupt_lock);
    return error;
}

static vl53l8cx_result wait_for_frame(vl53l8cx_sensor *sensor, double deadline,
                                      uint64_t generation, bool has_interrupt,
                                      vl53l8cx_cancel_read cancel, void *context,
                                      vl53l8cx_frame *frame)
{
    vl53l8cx_result result = {.code = VL53L8CX_NOT_READY};
    while (result.code == VL53L8CX_NOT_READY) {
        double now = monotonic_seconds();
        if (now < 0) {
            return error_result("read monotonic clock", errno);
        }
        double remaining = deadline - now;
        if (remaining <= 0) {
            return (vl53l8cx_result){.code = VL53L8CX_READ_TIMEOUT};
        }

        /* Both waits run without the session lock. */
        if (has_interrupt) {
            /* Recheck periodically in case an edge was missed. */
            int milliseconds = remaining < 0.05 ? (int)(remaining * 1000) + 1 : 50;
            int error = wait_for_interrupt(sensor, milliseconds);
            if (error != 0 && error != EINTR) {
                return error_result("wait for INT GPIO", error);
            }
        } else {
            long interval_ns = remaining < 0.005 ? (long)(remaining * 1e9) : 5000000L;
            struct timespec interval = {.tv_nsec = interval_ns};
            if (nanosleep(&interval, NULL) != 0 && errno != EINTR) {
                return error_result("wait for ranging data", errno);
            }
        }
        if (cancel != NULL && cancel(context)) {
            return (vl53l8cx_result){.code = VL53L8CX_INTERRUPTED};
        }
        now = monotonic_seconds();
        if (now < 0) {
            return error_result("read monotonic clock", errno);
        }
        if (now >= deadline) {
            return (vl53l8cx_result){.code = VL53L8CX_READ_TIMEOUT};
        }

        pthread_mutex_lock(&sensor->mutex);
        result = generation == sensor->generation
                     ? read_with_deadline_locked(sensor, deadline, frame)
                     : invalid_state("ranging session changed while waiting");
        pthread_mutex_unlock(&sensor->mutex);
    }
    return result;
}

vl53l8cx_result vl53l8cx_sensor_read(vl53l8cx_sensor *sensor, double timeout,
                                     vl53l8cx_cancel_read cancel, void *context,
                                     vl53l8cx_frame *frame)
{
    if (!isfinite(timeout) || timeout < 0) {
        return invalid_argument("timeout must be finite and nonnegative");
    }

    double now = monotonic_seconds();
    if (now < 0) {
        return error_result("read monotonic clock", errno);
    }
    double deadline = now + timeout;
    pthread_mutex_lock(&sensor->mutex);
    uint64_t generation = sensor->generation;
    vl53l8cx_result result = timeout == 0
                                 ? read_locked(sensor, frame)
                                 : read_with_deadline_locked(sensor, deadline, frame);
    bool has_interrupt = sensor->interrupt_fd >= 0;
    pthread_mutex_unlock(&sensor->mutex);

    if (result.code == VL53L8CX_NOT_READY) {
        result = wait_for_frame(sensor, deadline, generation, has_interrupt, cancel,
                                context, frame);
    }
    return result;
}

vl53l8cx_result vl53l8cx_sensor_stop(vl53l8cx_sensor *sensor)
{
    pthread_mutex_lock(&sensor->mutex);
    vl53l8cx_result result = sensor->state == SENSOR_CLOSED
                                 ? invalid_state("sensor is closed")
                                 : stop_locked(sensor);
    pthread_mutex_unlock(&sensor->mutex);
    return result;
}

void vl53l8cx_sensor_stop_if_current(vl53l8cx_sensor *sensor, uint64_t generation)
{
    pthread_mutex_lock(&sensor->mutex);
    if (sensor->generation == generation) {
        (void)stop_locked(sensor);
    }
    pthread_mutex_unlock(&sensor->mutex);
}

vl53l8cx_result vl53l8cx_sensor_close(vl53l8cx_sensor *sensor)
{
    pthread_mutex_lock(&sensor->mutex);
    vl53l8cx_result result = close_locked(sensor);
    pthread_mutex_unlock(&sensor->mutex);
    return result;
}

bool vl53l8cx_sensor_closed(vl53l8cx_sensor *sensor)
{
    pthread_mutex_lock(&sensor->mutex);
    bool closed = sensor->state == SENSOR_CLOSED;
    pthread_mutex_unlock(&sensor->mutex);
    return closed;
}

void vl53l8cx_sensor_destroy(vl53l8cx_sensor *sensor)
{
    (void)close_locked(sensor);
    pthread_rwlock_destroy(&sensor->interrupt_lock);
    pthread_mutex_destroy(&sensor->mutex);
    free(sensor);
}
