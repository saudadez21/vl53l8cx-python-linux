#define _POSIX_C_SOURCE 200809L

#include "core.h"

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "vl53l8cx_api.h"

_Static_assert(VL53L8CX_MAX_ZONES == VL53L8CX_RESOLUTION_8X8,
               "The frame must hold every zone reported by the ULD");
_Static_assert(VL53L8CX_NB_TARGET_PER_ZONE == 1,
               "The frame contains one result slot per zone");

typedef enum {
    SENSOR_CLOSED,
    SENSOR_IDLE,
    SENSOR_RANGING,
    SENSOR_NEEDS_STOP,
} sensor_state;

struct vl53l8cx_sensor {
    pthread_mutex_t mutex;
    VL53L8CX_Configuration config;
    uint64_t generation;
    sensor_state state;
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
            if (endpoint->link.address7 < 0x08 || endpoint->link.address7 > 0x77) {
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

vl53l8cx_result vl53l8cx_sensor_open(const vl53l8cx_endpoint *endpoint,
                                     vl53l8cx_sensor **out_sensor)
{
    *out_sensor = NULL;
    vl53l8cx_sensor *sensor = calloc(1, sizeof(*sensor));
    if (sensor == NULL) {
        return error_result("allocate sensor", ENOMEM);
    }
    int error = pthread_mutex_init(&sensor->mutex, NULL);
    if (error != 0) {
        free(sensor);
        return error_result("initialize sensor mutex", error);
    }

    bool detected;
    vl53l8cx_result result = connect_device(&sensor->config, endpoint, &detected);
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

/* The caller holds the mutex, or has exclusive ownership during teardown. */
static vl53l8cx_result stop_locked(vl53l8cx_sensor *sensor)
{
    if (sensor->state != SENSOR_RANGING && sensor->state != SENSOR_NEEDS_STOP) {
        return (vl53l8cx_result){0};
    }

    sensor->config.platform.io_error = 0;
    uint8_t status = vl53l8cx_stop_ranging(&sensor->config);
    vl53l8cx_result result = uld_result(&sensor->config, "stop ranging", status);
    if (result.error == 0 && status == VL53L8CX_STATUS_TIMEOUT_ERROR) {
        result.error = ETIMEDOUT;
    }
    sensor->state = result.code == VL53L8CX_OK ? SENSOR_IDLE : SENSOR_NEEDS_STOP;
    return result;
}

static vl53l8cx_result close_locked(vl53l8cx_sensor *sensor)
{
    vl53l8cx_result result = stop_locked(sensor);
    int error = vl53l8cx_platform_close(&sensor->config.platform);
    sensor->state = SENSOR_CLOSED;
    return result.code == VL53L8CX_OK && error != 0
               ? error_result("close device", error)
               : result;
}

static vl53l8cx_result start_locked(vl53l8cx_sensor *sensor, uint8_t resolution,
                                    uint8_t frequency_hz)
{
    if (sensor->state == SENSOR_CLOSED) {
        return invalid_state("sensor is closed");
    }
    if (sensor->state != SENSOR_IDLE) {
        return invalid_state("stop the current ranging session first");
    }

    sensor->config.platform.io_error = 0;
    uint8_t status = vl53l8cx_set_resolution(&sensor->config, resolution);
    vl53l8cx_result result =
        uld_result(&sensor->config, "set ranging resolution", status);
    if (result.code != VL53L8CX_OK) {
        return result;
    }

    status = vl53l8cx_set_ranging_frequency_hz(&sensor->config, frequency_hz);
    result = uld_result(&sensor->config, "set ranging frequency", status);
    if (result.code != VL53L8CX_OK) {
        return result;
    }

    /* A failed ULD start may have already started the hardware. */
    ++sensor->generation;
    sensor->state = SENSOR_NEEDS_STOP;
    status = vl53l8cx_start_ranging(&sensor->config);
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

vl53l8cx_result vl53l8cx_sensor_start(vl53l8cx_sensor *sensor, unsigned int resolution,
                                      unsigned int frequency_hz, uint64_t *generation)
{
    if (resolution != VL53L8CX_RESOLUTION_4X4 &&
        resolution != VL53L8CX_RESOLUTION_8X8) {
        return invalid_argument("resolution must be 16 or 64 zones");
    }
    unsigned int max_frequency = resolution == VL53L8CX_RESOLUTION_4X4 ? 60 : 15;
    if (frequency_hz == 0 || frequency_hz > max_frequency) {
        return invalid_argument(max_frequency == 60
                                    ? "frequency_hz must be between 1 and 60"
                                    : "frequency_hz must be between 1 and 15");
    }

    pthread_mutex_lock(&sensor->mutex);
    vl53l8cx_result result =
        start_locked(sensor, (uint8_t)resolution, (uint8_t)frequency_hz);
    if (generation != NULL) {
        *generation = sensor->generation;
    }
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

    VL53L8CX_ResultsData data = {0};
    status = vl53l8cx_get_ranging_data(&sensor->config, &data);
    result = uld_result(&sensor->config, "read ranging data", status);
    if (result.code != VL53L8CX_OK) {
        if (result.error == 0 && status == VL53L8CX_STATUS_CORRUPTED_FRAME) {
            result.error = EPROTO;
        }
        return result;
    }

    frame->resolution = sensor->config.platform.ranging_resolution;
    size_t zones = frame->resolution;
    memcpy(frame->distance_mm, data.distance_mm, zones * sizeof(data.distance_mm[0]));
    memcpy(frame->target_status, data.target_status,
           zones * sizeof(data.target_status[0]));
    memcpy(frame->target_count, data.nb_target_detected,
           zones * sizeof(data.nb_target_detected[0]));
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
    pthread_mutex_unlock(&sensor->mutex);

    while (result.code == VL53L8CX_NOT_READY) {
        now = monotonic_seconds();
        if (now < 0) {
            return error_result("read monotonic clock", errno);
        }
        double remaining = deadline - now;
        if (remaining <= 0) {
            return (vl53l8cx_result){.code = VL53L8CX_READ_TIMEOUT};
        }

        /* The polling interval is separate from the locked ULD transaction. */
        long interval_ns = remaining < 0.005 ? (long)(remaining * 1e9) : 5000000L;
        struct timespec interval = {.tv_nsec = interval_ns};
        if (nanosleep(&interval, NULL) != 0 && errno != EINTR) {
            return error_result("wait for ranging data", errno);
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
    pthread_mutex_destroy(&sensor->mutex);
    free(sensor);
}
