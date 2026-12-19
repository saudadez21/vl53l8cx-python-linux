#include <Python.h>

#include <errno.h>
#include <string.h>

#include "sensor.h"
#include "outputs.h"

typedef struct {
    PyObject *sensor_type;
} module_state;

int vl53l8cx_parse_uint32(PyObject *arg, const char *name, uint32_t *value)
{
    if (PyBool_Check(arg)) {
        PyErr_Format(PyExc_TypeError, "%s must be an integer", name);
        return 0;
    }
    int overflow;
    long long number = PyLong_AsLongLongAndOverflow(arg, &overflow);
    if (number == -1 && PyErr_Occurred()) {
        return 0;
    }
    if (overflow || number < 0 || number > UINT32_MAX) {
        PyErr_Format(PyExc_ValueError, "%s must be an unsigned 32-bit integer", name);
        return 0;
    }
    *value = (uint32_t)number;
    return 1;
}

static int parse_endpoint(PyObject *device_arg, PyObject *bus_arg, PyObject *option_arg,
                          PyObject **filename, vl53l8cx_endpoint *endpoint)
{
    uint32_t option;
    if (!vl53l8cx_parse_uint32(option_arg, "bus option", &option)) {
        return 0;
    }
    if (PyUnicode_CompareWithASCIIString(bus_arg, "i2c") == 0) {
        endpoint->bus = VL53L8CX_BUS_I2C;
        endpoint->link.address7 = option;
    } else if (PyUnicode_CompareWithASCIIString(bus_arg, "spi") == 0) {
        endpoint->bus = VL53L8CX_BUS_SPI;
        endpoint->link.speed_hz = option;
    } else {
        if (!PyErr_Occurred()) {
            PyErr_SetString(PyExc_ValueError, "bus must be 'i2c' or 'spi'");
        }
        return 0;
    }

    if (!PyUnicode_FSConverter(device_arg, filename)) {
        return 0;
    }
    endpoint->device = PyBytes_AS_STRING(*filename);
    return 1;
}

static int parse_pin(PyObject *arg, const char *name, PyObject **chip,
                     vl53l8cx_gpio_line *line)
{
    if (arg == Py_None) {
        return 1;
    }
    if (!PyTuple_Check(arg) || PyTuple_GET_SIZE(arg) != 2) {
        PyErr_Format(PyExc_TypeError, "%s must be a (gpiochip, offset) tuple", name);
        return 0;
    }

    int overflow;
    long long offset =
        PyLong_AsLongLongAndOverflow(PyTuple_GET_ITEM(arg, 1), &overflow);
    if (offset == -1 && PyErr_Occurred()) {
        return 0;
    }
    if (overflow || offset < 0 || offset > UINT32_MAX) {
        PyErr_Format(PyExc_ValueError,
                     "%s GPIO offset must be an unsigned 32-bit integer", name);
        return 0;
    }
    if (!PyUnicode_FSConverter(PyTuple_GET_ITEM(arg, 0), chip)) {
        return 0;
    }

    line->chip = PyBytes_AS_STRING(*chip);
    line->offset = (uint32_t)offset;
    return 1;
}

PyObject *vl53l8cx_raise_result(PyObject *filename, vl53l8cx_result result)
{
    switch (result.code) {
        case VL53L8CX_INVALID_ARGUMENT:
            PyErr_SetString(PyExc_ValueError, result.operation);
            return NULL;
        case VL53L8CX_INVALID_STATE:
            PyErr_SetString(PyExc_RuntimeError, result.operation);
            return NULL;
        case VL53L8CX_READ_TIMEOUT:
            PyErr_SetString(PyExc_TimeoutError,
                            "timed out waiting for a VL53L8CX frame");
            return NULL;
        case VL53L8CX_INTERRUPTED:
            if (!PyErr_Occurred()) {
                PyErr_SetString(PyExc_InterruptedError,
                                "interrupted while waiting for a frame");
            }
            return NULL;
        case VL53L8CX_DEVICE_ERROR:
            break;
        default:
            PyErr_SetString(PyExc_SystemError, "unexpected native VL53L8CX result");
            return NULL;
    }

    if (result.error == 0) {
        return PyErr_Format(PyExc_OSError, "%s failed with ST ULD status %u on %R",
                            result.operation, (unsigned int)result.uld_status,
                            filename);
    }
    PyObject *detail =
        PyUnicode_DecodeLocale(strerror(result.error), "surrogateescape");
    if (detail == NULL) {
        return NULL;
    }
    PyObject *message = PyUnicode_FromFormat("%s: %U", result.operation, detail);
    Py_DECREF(detail);
    if (message == NULL) {
        return NULL;
    }
    PyObject *path = PyUnicode_DecodeFSDefault(PyBytes_AS_STRING(filename));
    if (path == NULL) {
        Py_DECREF(message);
        return NULL;
    }
    PyObject *exception =
        PyObject_CallFunction(PyExc_OSError, "iNN", result.error, message, path);
    if (exception != NULL) {
        PyErr_SetRaisedException(exception);
    }
    return NULL;
}

static PyObject *native_open(PyObject *module, PyObject *args)
{
    PyObject *device_arg;
    PyObject *bus_arg;
    PyObject *option_arg;
    PyObject *slots_arg;
    PyObject *interrupt_arg = Py_None;
    PyObject *sync_arg = Py_None;
    PyObject *lp_arg = Py_None;
    if (!PyArg_ParseTuple(args, "OUOO|OOO:open", &device_arg, &bus_arg, &option_arg,
                          &slots_arg, &interrupt_arg, &sync_arg, &lp_arg)) {
        return NULL;
    }
    uint32_t target_slots;
    if (!vl53l8cx_parse_uint32(slots_arg, "target_slots", &target_slots)) {
        return NULL;
    }

    vl53l8cx_endpoint endpoint;
    PyObject *filename;
    if (!parse_endpoint(device_arg, bus_arg, option_arg, &filename, &endpoint)) {
        return NULL;
    }

    vl53l8cx_pins pins = {0};
    PyObject *interrupt_chip = NULL;
    PyObject *sync_chip = NULL;
    PyObject *lp_chip = NULL;
    PyObject *result = NULL;
    if (parse_pin(interrupt_arg, "INT", &interrupt_chip, &pins.interrupt) &&
        parse_pin(sync_arg, "SYNC", &sync_chip, &pins.sync) &&
        parse_pin(lp_arg, "LP", &lp_chip, &pins.lp)) {
        module_state *state = PyModule_GetState(module);
        const vl53l8cx_pins *options =
            interrupt_chip || sync_chip || lp_chip ? &pins : NULL;
        result = vl53l8cx_native_open((PyTypeObject *)state->sensor_type, filename,
                                      &endpoint, options, target_slots);
    }
    Py_XDECREF(interrupt_chip);
    Py_XDECREF(sync_chip);
    Py_XDECREF(lp_chip);
    Py_DECREF(filename);
    return result;
}

static PyObject *native_probe(PyObject *module, PyObject *args)
{
    (void)module;
    PyObject *device_arg;
    PyObject *bus_arg;
    PyObject *option_arg;
    if (!PyArg_ParseTuple(args, "OUO:probe", &device_arg, &bus_arg, &option_arg)) {
        return NULL;
    }
    vl53l8cx_endpoint endpoint;
    PyObject *filename;
    if (!parse_endpoint(device_arg, bus_arg, option_arg, &filename, &endpoint)) {
        return NULL;
    }

    bool detected;
    vl53l8cx_result status;
    Py_BEGIN_ALLOW_THREADS
        status = vl53l8cx_sensor_probe(&endpoint, &detected);
    Py_END_ALLOW_THREADS

    PyObject *result = NULL;
    if (PyErr_CheckSignals() == 0) {
        result = status.code == VL53L8CX_OK ? PyBool_FromLong(detected)
                                            : vl53l8cx_raise_result(filename, status);
    }
    Py_DECREF(filename);
    return result;
}

#define ADD_OUTPUT(name)                                                               \
    PyModule_AddIntConstant(module, "VL53L8CX_OUTPUT_" #name, 1U << VL53L8CX_OUT_##name)

static int native_exec(PyObject *module)
{
    if (PyModule_AddIntMacro(module, VL53L8CX_RANGING_MODE_AUTONOMOUS) < 0 ||
        PyModule_AddIntMacro(module, VL53L8CX_RANGING_MODE_CONTINUOUS) < 0 ||
        PyModule_AddIntMacro(module, VL53L8CX_TARGET_ORDER_STRONGEST) < 0 ||
        PyModule_AddIntMacro(module, VL53L8CX_TARGET_ORDER_CLOSEST) < 0 ||
        ADD_OUTPUT(AMBIENT_PER_SPAD) < 0 || ADD_OUTPUT(SPADS_ENABLED) < 0 ||
        ADD_OUTPUT(TARGET_COUNT) < 0 || ADD_OUTPUT(SIGNAL_PER_SPAD) < 0 ||
        ADD_OUTPUT(RANGE_SIGMA) < 0 || ADD_OUTPUT(DISTANCE) < 0 ||
        ADD_OUTPUT(REFLECTANCE) < 0 || ADD_OUTPUT(TARGET_STATUS) < 0 ||
        ADD_OUTPUT(MOTION) < 0 ||
        PyModule_AddIntMacro(module, VL53L8CX_OUTPUT_ALL) < 0) {
        return -1;
    }

    module_state *state = PyModule_GetState(module);
    state->sensor_type = vl53l8cx_sensor_type_new(module);
    if (state->sensor_type == NULL) {
        return -1;
    }
    return PyModule_AddObjectRef(module, "Sensor", state->sensor_type);
}

static int native_traverse(PyObject *module, visitproc visit, void *arg)
{
    module_state *state = PyModule_GetState(module);
    Py_VISIT(state->sensor_type);
    return 0;
}

static int native_clear(PyObject *module)
{
    module_state *state = PyModule_GetState(module);
    Py_CLEAR(state->sensor_type);
    return 0;
}

static PyMethodDef native_methods[] = {
    {"open", native_open, METH_VARARGS, "Open a VL53L8CX on a Linux device."},
    {"probe", native_probe, METH_VARARGS, "Probe a VL53L8CX on a Linux device."},
    {NULL, NULL, 0, NULL},
};

static PyModuleDef_Slot native_slots[] = {
    {Py_mod_exec, native_exec},
    {0, NULL},
};

static struct PyModuleDef native_module = {
    .m_base = PyModuleDef_HEAD_INIT,
    .m_name = "_native",
    .m_doc = "Native driver operations for vl53l8cx.",
    .m_size = sizeof(module_state),
    .m_methods = native_methods,
    .m_slots = native_slots,
    .m_traverse = native_traverse,
    .m_clear = native_clear,
};

PyMODINIT_FUNC PyInit__native(void)
{
    return PyModuleDef_Init(&native_module);
}
