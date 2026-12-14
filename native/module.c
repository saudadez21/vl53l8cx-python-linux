#include <Python.h>

#include <errno.h>
#include <string.h>

#include "sensor.h"

typedef struct {
    PyObject *sensor_type;
} module_state;

int vl53l8cx_parse_uint32(PyObject *arg, uint32_t *value)
{
    int overflow;
    long number = PyLong_AsLongAndOverflow(arg, &overflow);
    if (number == -1 && PyErr_Occurred()) {
        return 0;
    }
    /* Let the core use the operation's own argument error for out-of-range integers. */
    *value = overflow || number < 0 || (unsigned long)number > UINT32_MAX
                 ? UINT32_MAX
                 : (uint32_t)number;
    return 1;
}

static int parse_endpoint(PyObject *args, const char *format, PyObject **filename,
                          vl53l8cx_endpoint *endpoint)
{
    PyObject *device_arg;
    PyObject *bus_arg;
    PyObject *option_arg;
    if (!PyArg_ParseTuple(args, format, &device_arg, &bus_arg, &option_arg)) {
        return 0;
    }

    uint32_t option;
    if (!vl53l8cx_parse_uint32(option_arg, &option)) {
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
    vl53l8cx_endpoint endpoint;
    PyObject *filename;
    if (!parse_endpoint(args, "OUO:open", &filename, &endpoint)) {
        return NULL;
    }

    module_state *state = PyModule_GetState(module);
    PyObject *result =
        vl53l8cx_native_open((PyTypeObject *)state->sensor_type, filename, &endpoint);
    Py_DECREF(filename);
    return result;
}

static PyObject *native_probe(PyObject *module, PyObject *args)
{
    (void)module;
    vl53l8cx_endpoint endpoint;
    PyObject *filename;
    if (!parse_endpoint(args, "OUO:probe", &filename, &endpoint)) {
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

static int native_exec(PyObject *module)
{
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
