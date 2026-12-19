#include <Python.h>

#include "sensor.h"
#include "outputs.h"

typedef struct {
    PyObject_HEAD
    vl53l8cx_sensor *sensor;
    PyObject *filename;
} sensor_object;

PyObject *vl53l8cx_native_open(PyTypeObject *type, PyObject *filename,
                               const vl53l8cx_endpoint *endpoint,
                               const vl53l8cx_pins *pins, uint32_t target_slots)
{
    sensor_object *self = (sensor_object *)type->tp_alloc(type, 0);
    if (self == NULL) {
        return NULL;
    }

    /* A bytes subclass returned by __fspath__ can reference its owner. */
    if (PyBytes_CheckExact(filename)) {
        self->filename = Py_NewRef(filename);
    } else {
        self->filename = PyBytes_FromStringAndSize(PyBytes_AS_STRING(filename),
                                                   PyBytes_GET_SIZE(filename));
        if (self->filename == NULL) {
            Py_DECREF(self);
            return NULL;
        }
    }

    vl53l8cx_result result;
    Py_BEGIN_ALLOW_THREADS
        result = vl53l8cx_sensor_open(endpoint, pins, target_slots, &self->sensor);
    Py_END_ALLOW_THREADS
    if (PyErr_CheckSignals() < 0) {
        Py_DECREF(self);
        return NULL;
    }
    if (result.code != VL53L8CX_OK) {
        (void)vl53l8cx_raise_result(self->filename, result);
        Py_DECREF(self);
        return NULL;
    }
    return (PyObject *)self;
}

static void sensor_dealloc(PyObject *object)
{
    sensor_object *self = (sensor_object *)object;
    PyTypeObject *type = Py_TYPE(object);
    if (self->sensor != NULL) {
        if (Py_IsFinalizing()) {
            vl53l8cx_sensor_destroy(self->sensor);
        } else {
            Py_BEGIN_ALLOW_THREADS
                vl53l8cx_sensor_destroy(self->sensor);
            Py_END_ALLOW_THREADS
        }
    }
    Py_XDECREF(self->filename);
    type->tp_free(object);
    Py_DECREF(type);
}

static int config_uint32(PyObject *config, const char *name, uint32_t *value,
                         bool *present)
{
    PyObject *field = PyObject_GetAttrString(config, name);
    if (field == NULL) {
        return 0;
    }
    bool omitted = present != NULL && field == Py_None;
    if (present != NULL) {
        *present = !omitted;
    }
    int ok = omitted || vl53l8cx_parse_uint32(field, name, value);
    Py_DECREF(field);
    return ok;
}

static PyObject *sensor_start(PyObject *object, PyObject *config)
{
    sensor_object *self = (sensor_object *)object;
    vl53l8cx_ranging_config settings = {0};
    if (!config_uint32(config, "grid_size", &settings.grid_size, NULL) ||
        !config_uint32(config, "frequency_hz", &settings.frequency_hz, NULL) ||
        !config_uint32(config, "mode", &settings.mode, NULL) ||
        !config_uint32(config, "integration_time_ms", &settings.integration_time_ms,
                       &settings.has_integration_time) ||
        !config_uint32(config, "target_order", &settings.target_order, NULL) ||
        !config_uint32(config, "xtalk_margin_kcps_per_spad",
                       &settings.xtalk_margin_kcps_per_spad, NULL) ||
        !config_uint32(config, "vhv_repeat_count", &settings.vhv_repeat_count, NULL) ||
        !config_uint32(config, "outputs", &settings.outputs, NULL) ||
        !config_uint32(config, "sharpener_percent", &settings.sharpener_percent,
                       &settings.has_sharpener)) {
        return NULL;
    }

    PyObject *sync = PyObject_GetAttrString(config, "external_sync");
    if (sync == NULL) {
        return NULL;
    }
    if (!PyBool_Check(sync)) {
        Py_DECREF(sync);
        PyErr_SetString(PyExc_TypeError, "external_sync must be a bool");
        return NULL;
    }
    settings.external_sync = sync == Py_True;
    Py_DECREF(sync);

    PyObject *motion = PyObject_GetAttrString(config, "motion");
    if (motion == NULL) {
        return NULL;
    }
    settings.has_motion_config = motion != Py_None;
    if (settings.has_motion_config &&
        (!config_uint32(motion, "min_distance_mm", &settings.motion_min_mm, NULL) ||
         !config_uint32(motion, "max_distance_mm", &settings.motion_max_mm, NULL))) {
        Py_DECREF(motion);
        return NULL;
    }
    Py_DECREF(motion);

    uint64_t generation;
    vl53l8cx_result result;
    Py_BEGIN_ALLOW_THREADS
        result = vl53l8cx_sensor_start(self->sensor, &settings, &generation);
    Py_END_ALLOW_THREADS
    if (PyErr_CheckSignals() < 0) {
        if (result.code == VL53L8CX_OK) {
            Py_BEGIN_ALLOW_THREADS
                vl53l8cx_sensor_stop_if_current(self->sensor, generation);
            Py_END_ALLOW_THREADS
        }
        return NULL;
    }
    if (result.code != VL53L8CX_OK) {
        return vl53l8cx_raise_result(self->filename, result);
    }
    Py_RETURN_NONE;
}

static PyObject *field_value(const vl53l8cx_frame *frame, unsigned int index, size_t i)
{
    const vl53l8cx_output_field *field = &vl53l8cx_fields[index];
    const void *values = (const uint8_t *)&frame->data + field->offset;
    switch (field->header & 0xfU) {
        case 1:
            return PyLong_FromLong(((const uint8_t *)values)[i]);
        case 2:
            return PyLong_FromLong(index == VL53L8CX_OUT_DISTANCE
                                       ? frame->data.distance_mm[i]
                                       : ((const uint16_t *)values)[i]);
        case 4:
            return PyLong_FromUnsignedLong(((const uint32_t *)values)[i]);
        default:
            return PyErr_Format(PyExc_SystemError, "invalid field %s", field->name);
    }
}

static PyObject *zone_value(const vl53l8cx_frame *frame, unsigned int index,
                            size_t zone)
{
    if (vl53l8cx_fields[index].layout == VL53L8CX_PER_ZONE) {
        return field_value(frame, index, zone);
    }

    PyObject *targets = PyTuple_New(frame->target_slots);
    if (targets == NULL) {
        return NULL;
    }
    size_t first = zone * frame->target_slots;
    for (size_t slot = 0; slot < frame->target_slots; slot++) {
        PyObject *value = field_value(frame, index, first + slot);
        if (value == NULL) {
            Py_DECREF(targets);
            return NULL;
        }
        PyTuple_SET_ITEM(targets, slot, value);
    }
    return targets;
}

static PyObject *motion_result(const VL53L8CX_ResultsData *data)
{
    uint8_t count = data->motion_indicator.nb_of_aggregates;
    PyObject *aggregates = PyTuple_New(count);
    if (aggregates == NULL) {
        return NULL;
    }
    for (uint8_t i = 0; i < count; ++i) {
        PyObject *value = PyLong_FromUnsignedLong(data->motion_indicator.motion[i]);
        if (value == NULL) {
            Py_DECREF(aggregates);
            return NULL;
        }
        PyTuple_SET_ITEM(aggregates, i, value);
    }
    return Py_BuildValue(
        "{s:N,s:I,s:I,s:i,s:i}", "aggregates", aggregates, "global_indicator_1",
        data->motion_indicator.global_indicator_1, "global_indicator_2",
        data->motion_indicator.global_indicator_2, "status",
        data->motion_indicator.status, "detected_aggregates",
        data->motion_indicator.nb_of_detected_aggregates);
}

static PyObject *field_values(const vl53l8cx_frame *frame, unsigned int index)
{
    if (index == VL53L8CX_OUT_MOTION) {
        return motion_result(&frame->data);
    }
    PyObject *zones = PyTuple_New(frame->resolution);
    if (zones == NULL) {
        return NULL;
    }
    for (size_t zone = 0; zone < frame->resolution; zone++) {
        PyObject *value = zone_value(frame, index, zone);
        if (value == NULL) {
            Py_DECREF(zones);
            return NULL;
        }
        PyTuple_SET_ITEM(zones, zone, value);
    }
    return zones;
}

static PyObject *frame_result(const vl53l8cx_frame *frame)
{
    int grid_size = frame->resolution == VL53L8CX_RESOLUTION_4X4 ? 4 : 8;
    PyObject *result =
        Py_BuildValue("{s:i,s:i,s:i}", "grid_size", grid_size, "target_slots",
                      (int)frame->target_slots, "silicon_temperature_c",
                      (int)frame->data.silicon_temp_degc);
    if (result == NULL) {
        return NULL;
    }
    for (unsigned int i = 0; i < VL53L8CX_OUTPUT_LIST_SIZE; ++i) {
        if (frame->outputs & (1U << i)) {
            PyObject *values = field_values(frame, i);
            if (values == NULL ||
                PyDict_SetItemString(result, vl53l8cx_fields[i].name, values) < 0) {
                Py_XDECREF(values);
                Py_DECREF(result);
                return NULL;
            }
            Py_DECREF(values);
        }
    }
    return result;
}

static bool check_python_signals(void *context)
{
    PyThreadState **thread = context;
    PyEval_RestoreThread(*thread);
    bool interrupted = PyErr_CheckSignals() < 0;
    *thread = PyEval_SaveThread();
    return interrupted;
}

static PyObject *sensor_read(PyObject *object, PyObject *timeout_arg)
{
    sensor_object *self = (sensor_object *)object;
    double timeout = PyFloat_AsDouble(timeout_arg);
    if (timeout == -1.0 && PyErr_Occurred()) {
        return NULL;
    }

    vl53l8cx_frame frame;
    PyThreadState *thread = PyEval_SaveThread();
    vl53l8cx_result result = vl53l8cx_sensor_read(
        self->sensor, timeout, check_python_signals, &thread, &frame);
    PyEval_RestoreThread(thread);
    if (PyErr_Occurred() || PyErr_CheckSignals() < 0) {
        return NULL;
    }
    if (result.code != VL53L8CX_OK) {
        return vl53l8cx_raise_result(self->filename, result);
    }
    return frame_result(&frame);
}

static PyObject *sensor_try_read(PyObject *object, PyObject *unused)
{
    (void)unused;
    sensor_object *self = (sensor_object *)object;
    vl53l8cx_frame frame;
    vl53l8cx_result result;
    Py_BEGIN_ALLOW_THREADS
        result = vl53l8cx_sensor_try_read(self->sensor, &frame);
    Py_END_ALLOW_THREADS
    if (PyErr_CheckSignals() < 0) {
        return NULL;
    }
    if (result.code == VL53L8CX_NOT_READY) {
        Py_RETURN_NONE;
    }
    if (result.code != VL53L8CX_OK) {
        return vl53l8cx_raise_result(self->filename, result);
    }
    return frame_result(&frame);
}

static PyObject *command_result(sensor_object *self, vl53l8cx_result result)
{
    if (PyErr_CheckSignals() < 0) {
        return NULL;
    }
    if (result.code != VL53L8CX_OK) {
        return vl53l8cx_raise_result(self->filename, result);
    }
    Py_RETURN_NONE;
}

static PyObject *sensor_trigger(PyObject *object, PyObject *unused)
{
    (void)unused;
    sensor_object *self = (sensor_object *)object;
    vl53l8cx_result result;
    Py_BEGIN_ALLOW_THREADS
        result = vl53l8cx_sensor_trigger(self->sensor);
    Py_END_ALLOW_THREADS
    return command_result(self, result);
}

static PyObject *sensor_set_sleep(PyObject *object, bool sleeping)
{
    sensor_object *self = (sensor_object *)object;
    vl53l8cx_result result;
    Py_BEGIN_ALLOW_THREADS
        result = vl53l8cx_sensor_set_sleep(self->sensor, sleeping);
    Py_END_ALLOW_THREADS
    return command_result(self, result);
}

static PyObject *sensor_sleep(PyObject *object, PyObject *unused)
{
    (void)unused;
    return sensor_set_sleep(object, true);
}

static PyObject *sensor_wake(PyObject *object, PyObject *unused)
{
    (void)unused;
    return sensor_set_sleep(object, false);
}

static PyObject *sensor_calibrate_xtalk(PyObject *object, PyObject *args)
{
    sensor_object *self = (sensor_object *)object;
    PyObject *distance, *reflectance, *count;
    uint32_t distance_mm, reflectance_percent, samples;
    if (!PyArg_ParseTuple(args, "OOO:calibrate_xtalk", &distance, &reflectance,
                          &count) ||
        !vl53l8cx_parse_uint32(distance, "distance_mm", &distance_mm) ||
        !vl53l8cx_parse_uint32(reflectance, "reflectance_percent",
                               &reflectance_percent) ||
        !vl53l8cx_parse_uint32(count, "samples", &samples)) {
        return NULL;
    }

    vl53l8cx_result result;
    Py_BEGIN_ALLOW_THREADS
        result = vl53l8cx_sensor_calibrate_xtalk(self->sensor, distance_mm,
                                                 reflectance_percent, samples);
    Py_END_ALLOW_THREADS
    return command_result(self, result);
}

static PyObject *sensor_get_xtalk_calibration(PyObject *object, PyObject *unused)
{
    (void)unused;
    sensor_object *self = (sensor_object *)object;
    uint8_t data[VL53L8CX_XTALK_BUFFER_SIZE];
    vl53l8cx_result result;
    Py_BEGIN_ALLOW_THREADS
        result = vl53l8cx_sensor_get_xtalk_calibration(self->sensor, data);
    Py_END_ALLOW_THREADS
    if (PyErr_CheckSignals() < 0) {
        return NULL;
    }
    if (result.code != VL53L8CX_OK) {
        return vl53l8cx_raise_result(self->filename, result);
    }
    return PyBytes_FromStringAndSize((const char *)data, sizeof(data));
}

static PyObject *sensor_set_xtalk_calibration(PyObject *object, PyObject *value)
{
    sensor_object *self = (sensor_object *)object;
    if (!PyBytes_Check(value)) {
        return PyErr_Format(PyExc_TypeError, "xtalk calibration data must be bytes");
    }
    if (PyBytes_GET_SIZE(value) != VL53L8CX_XTALK_BUFFER_SIZE) {
        return PyErr_Format(PyExc_ValueError, "xtalk calibration requires %u bytes",
                            (unsigned int)VL53L8CX_XTALK_BUFFER_SIZE);
    }

    const uint8_t *data = (const uint8_t *)PyBytes_AS_STRING(value);
    vl53l8cx_result result;
    Py_BEGIN_ALLOW_THREADS
        result = vl53l8cx_sensor_set_xtalk_calibration(self->sensor, data);
    Py_END_ALLOW_THREADS
    return command_result(self, result);
}

static PyObject *sensor_set_lp(PyObject *object, PyObject *enabled_arg)
{
    sensor_object *self = (sensor_object *)object;
    if (!PyBool_Check(enabled_arg)) {
        PyErr_SetString(PyExc_TypeError, "enabled must be a bool");
        return NULL;
    }

    bool enabled = enabled_arg == Py_True;
    vl53l8cx_result result;
    Py_BEGIN_ALLOW_THREADS
        result = vl53l8cx_sensor_set_lp(self->sensor, enabled);
    Py_END_ALLOW_THREADS
    return command_result(self, result);
}

static PyObject *sensor_set_i2c_address(PyObject *object, PyObject *address_arg)
{
    sensor_object *self = (sensor_object *)object;
    uint32_t address;
    if (!vl53l8cx_parse_uint32(address_arg, "address", &address)) {
        return NULL;
    }

    vl53l8cx_result result;
    Py_BEGIN_ALLOW_THREADS
        result = vl53l8cx_sensor_set_i2c_address(self->sensor, address);
    Py_END_ALLOW_THREADS
    return command_result(self, result);
}

static PyObject *sensor_stop(PyObject *object, PyObject *unused)
{
    (void)unused;
    sensor_object *self = (sensor_object *)object;
    vl53l8cx_result result;
    Py_BEGIN_ALLOW_THREADS
        result = vl53l8cx_sensor_stop(self->sensor);
    Py_END_ALLOW_THREADS
    return command_result(self, result);
}

static PyObject *sensor_close(PyObject *object, PyObject *unused)
{
    (void)unused;
    sensor_object *self = (sensor_object *)object;
    vl53l8cx_result result;
    Py_BEGIN_ALLOW_THREADS
        result = vl53l8cx_sensor_close(self->sensor);
    Py_END_ALLOW_THREADS
    return command_result(self, result);
}

static PyObject *sensor_get_closed(PyObject *object, void *closure)
{
    (void)closure;
    sensor_object *self = (sensor_object *)object;
    bool closed;
    Py_BEGIN_ALLOW_THREADS
        closed = vl53l8cx_sensor_closed(self->sensor);
    Py_END_ALLOW_THREADS
    if (PyErr_CheckSignals() < 0) {
        return NULL;
    }
    return PyBool_FromLong(closed);
}

static PyMethodDef sensor_methods[] = {
    {"start", sensor_start, METH_O, "Configure and start ranging."},
    {"trigger", sensor_trigger, METH_NOARGS, "Pulse the configured SYNC line."},
    {"sleep", sensor_sleep, METH_NOARGS, "Enter sleep with firmware retained."},
    {"wake", sensor_wake, METH_NOARGS, "Wake the sensor without starting ranging."},
    {"calibrate_xtalk", sensor_calibrate_xtalk, METH_VARARGS,
     "Calibrate crosstalk against a known target."},
    {"get_xtalk_calibration", sensor_get_xtalk_calibration, METH_NOARGS,
     "Read the sensor's crosstalk calibration."},
    {"set_xtalk_calibration", sensor_set_xtalk_calibration, METH_O,
     "Restore a saved crosstalk calibration."},
    {"set_lp", sensor_set_lp, METH_O, "Set the state of the configured LP line."},
    {"set_i2c_address", sensor_set_i2c_address, METH_O,
     "Change the sensor's 7-bit I2C address."},
    {"read", sensor_read, METH_O,
     "Wait up to the given number of seconds for a frame."},
    {"try_read", sensor_try_read, METH_NOARGS, "Read one ready frame, or return None."},
    {"stop", sensor_stop, METH_NOARGS, "Stop ranging."},
    {"close", sensor_close, METH_NOARGS, "Stop ranging and close the device."},
    {NULL, NULL, 0, NULL},
};

static PyGetSetDef sensor_getset[] = {
    {"closed", sensor_get_closed, NULL, "Whether the device is closed.", NULL},
    {NULL, NULL, NULL, NULL, NULL},
};

static PyType_Slot sensor_slots[] = {
    {Py_tp_dealloc, sensor_dealloc},
    {Py_tp_methods, sensor_methods},
    {Py_tp_getset, sensor_getset},
    {Py_tp_doc, "Native VL53L8CX session on a Linux I2C or SPI device."},
    {0, NULL},
};

static PyType_Spec sensor_spec = {
    .name = "vl53l8cx._native.Sensor",
    .basicsize = sizeof(sensor_object),
    .flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_DISALLOW_INSTANTIATION,
    .slots = sensor_slots,
};

PyObject *vl53l8cx_sensor_type_new(PyObject *module)
{
    return PyType_FromModuleAndSpec(module, &sensor_spec, NULL);
}
