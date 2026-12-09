#include <Python.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include "sensor.h"
#include "vl53l8cx_api.h"

typedef enum {
    SENSOR_CLOSED = 0,
    SENSOR_IDLE,
    SENSOR_RANGING,
    SENSOR_NEEDS_STOP,
} sensor_state;

typedef struct {
    PyObject_HEAD
    PyMutex mutex;
    PyObject *filename;
    VL53L8CX_Configuration config;
    uint64_t generation;
    sensor_state state;
    uint8_t resolution;
} i2c_sensor;

typedef struct {
    const char *operation;
    int error;
    uint8_t status;
} driver_result;

static bool failed(driver_result result)
{
    return result.error != 0 || result.status != VL53L8CX_STATUS_OK;
}

/* Native operations and state transitions run while holding the sensor mutex. */
static driver_result open_sensor(i2c_sensor *sensor, const char *path, uint8_t address)
{
    driver_result result = {
        .operation = "open I2C adapter",
        .error = vl53l8cx_i2c_open(&sensor->config.platform, path, address),
    };
    if (failed(result)) {
        return result;
    }

    uint8_t alive = 0;
    result.operation = "detect VL53L8CX";
    result.status = vl53l8cx_is_alive(&sensor->config, &alive);
    result.error = sensor->config.platform.io_error;
    if (!failed(result) && !alive) {
        result.error = ENODEV;
    }
    if (!failed(result)) {
        result.operation = "initialize VL53L8CX";
        result.status = vl53l8cx_init(&sensor->config);
        result.error = sensor->config.platform.io_error;
    }
    if (failed(result)) {
        (void)vl53l8cx_platform_close(&sensor->config.platform);
    } else {
        sensor->state = SENSOR_IDLE;
    }
    return result;
}

static driver_result stop_sensor(i2c_sensor *sensor)
{
    driver_result result = {.operation = "stop ranging"};
    if (sensor->state == SENSOR_RANGING || sensor->state == SENSOR_NEEDS_STOP) {
        sensor->config.platform.io_error = 0;
        result.status = vl53l8cx_stop_ranging(&sensor->config);
        result.error = sensor->config.platform.io_error;
        if (result.error == 0 && result.status == VL53L8CX_STATUS_TIMEOUT_ERROR) {
            result.error = ETIMEDOUT;
        }
        sensor->state = failed(result) ? SENSOR_NEEDS_STOP : SENSOR_IDLE;
    }
    return result;
}

static driver_result close_sensor(i2c_sensor *sensor)
{
    driver_result result = stop_sensor(sensor);
    int error = vl53l8cx_platform_close(&sensor->config.platform);
    sensor->state = SENSOR_CLOSED;
    if (!failed(result)) {
        result.operation = "close I2C adapter";
        result.error = error;
    }
    return result;
}

static driver_result start_sensor(i2c_sensor *sensor, uint8_t resolution,
                                  uint8_t frequency_hz)
{
    sensor->config.platform.io_error = 0;
    driver_result result = {.operation = "set ranging resolution"};
    result.status = vl53l8cx_set_resolution(&sensor->config, resolution);
    result.error = sensor->config.platform.io_error;
    if (failed(result)) {
        return result;
    }

    result.operation = "set ranging frequency";
    result.status = vl53l8cx_set_ranging_frequency_hz(&sensor->config, frequency_hz);
    result.error = sensor->config.platform.io_error;
    if (failed(result)) {
        return result;
    }

    result.operation = "start ranging";
    sensor->generation++;
    sensor->state = SENSOR_NEEDS_STOP;
    result.status = vl53l8cx_start_ranging(&sensor->config);
    result.error = sensor->config.platform.io_error;
    if (failed(result)) {
        (void)stop_sensor(sensor);
    } else {
        sensor->resolution = resolution;
        sensor->state = SENSOR_RANGING;
    }
    return result;
}

static PyObject *raise_result(const i2c_sensor *sensor, driver_result result)
{
    return vl53l8cx_i2c_exception(sensor->filename, result.operation, result.error,
                                  result.status);
}

static PyObject *sensor_new(PyTypeObject *type, PyObject *args, PyObject *kwargs)
{
    PyObject *filename;
    uint8_t address;
    if (kwargs != NULL && PyDict_GET_SIZE(kwargs) != 0) {
        PyErr_SetString(PyExc_TypeError, "I2CSensor accepts positional arguments only");
        return NULL;
    }
    if (!vl53l8cx_parse_i2c_args(args, "OO:I2CSensor", &filename, &address)) {
        return NULL;
    }
    if (!PyBytes_CheckExact(filename)) {
        /* A path-like object's bytes subclass can hold references to its owner. */
        PyObject *path_bytes = PyBytes_FromStringAndSize(PyBytes_AS_STRING(filename),
                                                         PyBytes_GET_SIZE(filename));
        Py_DECREF(filename);
        if (path_bytes == NULL) {
            return NULL;
        }
        filename = path_bytes;
    }

    i2c_sensor *sensor = (i2c_sensor *)type->tp_alloc(type, 0);
    if (sensor == NULL) {
        Py_DECREF(filename);
        return NULL;
    }
    sensor->filename = filename;

    driver_result result;
    const char *path = PyBytes_AS_STRING(filename);
    Py_BEGIN_ALLOW_THREADS
    /* The instance is not yet accessible from another thread. */
        result = open_sensor(sensor, path, address);
    Py_END_ALLOW_THREADS
    if (PyErr_CheckSignals() < 0) {
        Py_DECREF(sensor);
        return NULL;
    }
    if (failed(result)) {
        (void)raise_result(sensor, result);
        Py_DECREF(sensor);
        return NULL;
    }
    return (PyObject *)sensor;
}

static void sensor_dealloc(PyObject *self)
{
    i2c_sensor *sensor = (i2c_sensor *)self;
    PyTypeObject *type = Py_TYPE(self);
    /* No thread can be using a sensor after its last reference is dropped. */
    if (Py_IsFinalizing()) {
        (void)close_sensor(sensor);
    } else {
        Py_BEGIN_ALLOW_THREADS
            (void)close_sensor(sensor);
        Py_END_ALLOW_THREADS
    }
    Py_XDECREF(sensor->filename);
    type->tp_free(self);
    Py_DECREF(type);
}

static PyObject *sensor_start(PyObject *self, PyObject *args)
{
    i2c_sensor *sensor = (i2c_sensor *)self;
    PyObject *resolution_arg;
    PyObject *frequency_arg;
    if (!PyArg_ParseTuple(args, "OO:start", &resolution_arg, &frequency_arg)) {
        return NULL;
    }

    int overflow;
    long resolution = PyLong_AsLongAndOverflow(resolution_arg, &overflow);
    if (resolution == -1 && PyErr_Occurred()) {
        return NULL;
    }
    if (overflow || (resolution != VL53L8CX_RESOLUTION_4X4 &&
                     resolution != VL53L8CX_RESOLUTION_8X8)) {
        PyErr_SetString(PyExc_ValueError, "resolution must be 16 or 64 zones");
        return NULL;
    }

    long frequency_hz = PyLong_AsLongAndOverflow(frequency_arg, &overflow);
    if (frequency_hz == -1 && PyErr_Occurred()) {
        return NULL;
    }
    int max_frequency = resolution == VL53L8CX_RESOLUTION_4X4 ? 60 : 15;
    if (overflow || frequency_hz < 1 || frequency_hz > max_frequency) {
        PyErr_Format(PyExc_ValueError, "frequency_hz must be between 1 and %d",
                     max_frequency);
        return NULL;
    }

    sensor_state previous_state;
    uint64_t generation = 0;
    driver_result result = {0};
    Py_BEGIN_ALLOW_THREADS
        PyMutex_Lock(&sensor->mutex);
        previous_state = sensor->state;
        if (previous_state == SENSOR_IDLE) {
            result = start_sensor(sensor, (uint8_t)resolution, (uint8_t)frequency_hz);
            generation = sensor->generation;
        }
        PyMutex_Unlock(&sensor->mutex);
    Py_END_ALLOW_THREADS
    if (PyErr_CheckSignals() < 0) {
        if (previous_state == SENSOR_IDLE && !failed(result)) {
            Py_BEGIN_ALLOW_THREADS
                PyMutex_Lock(&sensor->mutex);
                /* A signal handler or another thread may have started a new session. */
                if (sensor->generation == generation) {
                    (void)stop_sensor(sensor);
                }
                PyMutex_Unlock(&sensor->mutex);
            Py_END_ALLOW_THREADS
        }
        return NULL;
    }
    if (previous_state == SENSOR_CLOSED) {
        PyErr_SetString(PyExc_RuntimeError, "sensor is closed");
        return NULL;
    }
    if (previous_state != SENSOR_IDLE) {
        PyErr_SetString(PyExc_RuntimeError, "stop the current ranging session first");
        return NULL;
    }
    if (failed(result)) {
        return raise_result(sensor, result);
    }
    Py_RETURN_NONE;
}

static PyObject *frame_result(const VL53L8CX_ResultsData *frame, uint8_t resolution)
{
    PyObject *distances = PyTuple_New(resolution);
    PyObject *statuses = PyTuple_New(resolution);
    PyObject *counts = PyTuple_New(resolution);
    if (distances == NULL || statuses == NULL || counts == NULL) {
        goto error;
    }

    for (Py_ssize_t zone = 0; zone < resolution; zone++) {
        PyObject *distance = PyLong_FromLong(frame->distance_mm[zone]);
        PyObject *status = PyLong_FromLong(frame->target_status[zone]);
        PyObject *count = PyLong_FromLong(frame->nb_target_detected[zone]);
        if (distance == NULL || status == NULL || count == NULL) {
            Py_XDECREF(distance);
            Py_XDECREF(status);
            Py_XDECREF(count);
            goto error;
        }
        PyTuple_SET_ITEM(distances, zone, distance);
        PyTuple_SET_ITEM(statuses, zone, status);
        PyTuple_SET_ITEM(counts, zone, count);
    }
    return Py_BuildValue("(NNN)", distances, statuses, counts);

error:
    Py_XDECREF(distances);
    Py_XDECREF(statuses);
    Py_XDECREF(counts);
    return NULL;
}

static PyObject *sensor_read_if_ready(PyObject *self, PyObject *unused)
{
    (void)unused;
    i2c_sensor *sensor = (i2c_sensor *)self;
    VL53L8CX_ResultsData frame = {0};
    uint8_t resolution = 0;
    uint8_t ready = 0;
    driver_result result = {.operation = "check data readiness"};
    sensor_state state;

    Py_BEGIN_ALLOW_THREADS
        PyMutex_Lock(&sensor->mutex);
        state = sensor->state;
        if (state == SENSOR_RANGING) {
            resolution = sensor->resolution;
            sensor->config.platform.io_error = 0;
            result.status = vl53l8cx_check_data_ready(&sensor->config, &ready);
            result.error = sensor->config.platform.io_error;
            if (!failed(result) && ready) {
                result.operation = "read ranging data";
                uint32_t size = sensor->config.data_read_size;
                if (size < 24 || size > sizeof(sensor->config.temp_buffer) ||
                    size % 4) {
                    result.error = EPROTO;
                } else {
                    sensor->config.platform.frame_zones = resolution;
                    result.status = vl53l8cx_get_ranging_data(&sensor->config, &frame);
                    sensor->config.platform.frame_zones = 0;
                    result.error = sensor->config.platform.io_error;
                }
            }
        }
        PyMutex_Unlock(&sensor->mutex);
    Py_END_ALLOW_THREADS

    if (PyErr_CheckSignals() < 0) {
        return NULL;
    }
    if (state == SENSOR_CLOSED) {
        PyErr_SetString(PyExc_RuntimeError, "sensor is closed");
        return NULL;
    }
    if (state != SENSOR_RANGING) {
        PyErr_SetString(PyExc_RuntimeError, "ranging has not started");
        return NULL;
    }
    if (failed(result)) {
        return raise_result(sensor, result);
    }
    if (!ready) {
        Py_RETURN_NONE;
    }
    return frame_result(&frame, resolution);
}

static PyObject *sensor_stop(PyObject *self, PyObject *unused)
{
    (void)unused;
    i2c_sensor *sensor = (i2c_sensor *)self;
    driver_result result;
    bool closed;

    Py_BEGIN_ALLOW_THREADS
        PyMutex_Lock(&sensor->mutex);
        closed = sensor->state == SENSOR_CLOSED;
        result = stop_sensor(sensor);
        PyMutex_Unlock(&sensor->mutex);
    Py_END_ALLOW_THREADS

    if (PyErr_CheckSignals() < 0) {
        return NULL;
    }
    if (closed) {
        PyErr_SetString(PyExc_RuntimeError, "sensor is closed");
        return NULL;
    }
    if (failed(result)) {
        return raise_result(sensor, result);
    }
    Py_RETURN_NONE;
}

static PyObject *sensor_close(PyObject *self, PyObject *unused)
{
    (void)unused;
    i2c_sensor *sensor = (i2c_sensor *)self;
    driver_result result;

    Py_BEGIN_ALLOW_THREADS
        PyMutex_Lock(&sensor->mutex);
        result = close_sensor(sensor);
        PyMutex_Unlock(&sensor->mutex);
    Py_END_ALLOW_THREADS

    if (PyErr_CheckSignals() < 0) {
        return NULL;
    }
    if (failed(result)) {
        return raise_result(sensor, result);
    }
    Py_RETURN_NONE;
}

static PyObject *sensor_get_closed(PyObject *self, void *closure)
{
    (void)closure;
    i2c_sensor *sensor = (i2c_sensor *)self;
    PyMutex_Lock(&sensor->mutex);
    bool closed = sensor->state == SENSOR_CLOSED;
    PyMutex_Unlock(&sensor->mutex);
    return PyBool_FromLong(closed);
}

static PyMethodDef sensor_methods[] = {
    {"start", sensor_start, METH_VARARGS, "Configure and start ranging."},
    {"read_if_ready", sensor_read_if_ready, METH_NOARGS, "Read one ready frame."},
    {"stop", sensor_stop, METH_NOARGS, "Stop ranging."},
    {"close", sensor_close, METH_NOARGS, "Stop ranging and close the adapter."},
    {NULL, NULL, 0, NULL},
};

static PyGetSetDef sensor_getset[] = {
    {"closed", sensor_get_closed, NULL, "Whether the adapter is closed.", NULL},
    {NULL, NULL, NULL, NULL, NULL},
};

static PyType_Slot sensor_slots[] = {
    {Py_tp_new, sensor_new},
    {Py_tp_dealloc, sensor_dealloc},
    {Py_tp_methods, sensor_methods},
    {Py_tp_getset, sensor_getset},
    {Py_tp_doc, "Native VL53L8CX session on a Linux I2C adapter."},
    {0, NULL},
};

static PyType_Spec sensor_spec = {
    .name = "vl53l8cx._native.I2CSensor",
    .basicsize = sizeof(i2c_sensor),
    .flags = Py_TPFLAGS_DEFAULT,
    .slots = sensor_slots,
};

int vl53l8cx_add_i2c_sensor(PyObject *module)
{
    PyObject *type = PyType_FromModuleAndSpec(module, &sensor_spec, NULL);
    if (type == NULL) {
        return -1;
    }
    int result = PyModule_AddObjectRef(module, "I2CSensor", type);
    Py_DECREF(type);
    return result;
}
