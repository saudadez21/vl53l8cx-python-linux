#include <Python.h>

#include <errno.h>
#include <stdint.h>
#include <string.h>

#include "sensor.h"
#include "vl53l8cx_api.h"

int vl53l8cx_parse_i2c_args(PyObject *args, const char *format, PyObject **filename,
                            uint8_t *address)
{
    PyObject *device_arg;
    PyObject *address_arg;
    if (!PyArg_ParseTuple(args, format, &device_arg, &address_arg)) {
        return 0;
    }

    int overflow;
    long value = PyLong_AsLongAndOverflow(address_arg, &overflow);
    if (value == -1 && PyErr_Occurred()) {
        return 0;
    }
    if (overflow || value < 0x08 || value > 0x77) {
        PyErr_SetString(PyExc_ValueError, "I2C address must be between 0x08 and 0x77");
        return 0;
    }

    *address = (uint8_t)value;
    return PyUnicode_FSConverter(device_arg, filename) != 0;
}

PyObject *vl53l8cx_i2c_exception(PyObject *filename, const char *operation, int error,
                                 uint8_t status)
{
    if (error != 0) {
        if (error == EINTR && PyErr_CheckSignals() < 0) {
            return NULL;
        }

        PyObject *detail = PyUnicode_DecodeLocale(strerror(error), "surrogateescape");
        if (detail == NULL) {
            return NULL;
        }
        PyObject *message = PyUnicode_FromFormat("%s: %U", operation, detail);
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
            PyObject_CallFunction(PyExc_OSError, "iNN", error, message, path);
        if (exception != NULL) {
            PyErr_SetRaisedException(exception);
        }
        return NULL;
    }
    return PyErr_Format(PyExc_OSError, "%s failed with ST ULD status %u on %R",
                        operation, (unsigned int)status, filename);
}

static PyObject *probe_i2c(PyObject *module, PyObject *args)
{
    (void)module;
    PyObject *filename;
    uint8_t address;
    if (!vl53l8cx_parse_i2c_args(args, "OO:probe_i2c", &filename, &address)) {
        return NULL;
    }
    const char *path = PyBytes_AS_STRING(filename);

    VL53L8CX_Configuration sensor = {0};
    uint8_t alive = 0;
    uint8_t status = VL53L8CX_STATUS_OK;
    const char *operation = "open I2C adapter";
    int error = vl53l8cx_i2c_open(&sensor.platform, path, address);
    if (error == 0) {
        /* The caller coordinates access to the device during the ULD page switch. */
        operation = "probe VL53L8CX";
        status = vl53l8cx_is_alive(&sensor, &alive);
        error = sensor.platform.io_error;
        int close_error = vl53l8cx_platform_close(&sensor.platform);
        if (error == 0 && close_error != 0) {
            operation = "close I2C adapter";
            error = close_error;
        }
    }

    PyObject *result;
    if (error != 0 || status != VL53L8CX_STATUS_OK) {
        result = vl53l8cx_i2c_exception(filename, operation, error, status);
    } else {
        result = PyBool_FromLong(alive);
    }
    Py_DECREF(filename);
    return result;
}

static PyMethodDef native_methods[] = {
    {"probe_i2c", probe_i2c, METH_VARARGS, "Probe a VL53L8CX on Linux I2C."},
    {NULL, NULL, 0, NULL},
};

static PyModuleDef_Slot native_slots[] = {
    {Py_mod_exec, vl53l8cx_add_i2c_sensor},
    {0, NULL},
};

static struct PyModuleDef native_module = {
    .m_base = PyModuleDef_HEAD_INIT,
    .m_name = "_native",
    .m_doc = "Native driver operations for vl53l8cx.",
    .m_methods = native_methods,
    .m_slots = native_slots,
};

PyMODINIT_FUNC PyInit__native(void)
{
    return PyModuleDef_Init(&native_module);
}
