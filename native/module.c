#include <Python.h>

#include <errno.h>
#include <stdint.h>

#include "vl53l8cx_api.h"

static PyObject *probe_i2c(PyObject *module, PyObject *args)
{
    (void)module;
    PyObject *device_arg;
    PyObject *address_arg;
    if (!PyArg_ParseTuple(args, "OO:probe_i2c", &device_arg, &address_arg)) {
        return NULL;
    }

    int overflow;
    long address = PyLong_AsLongAndOverflow(address_arg, &overflow);
    if (address == -1 && PyErr_Occurred()) {
        return NULL;
    }
    if (overflow || address < 0x08 || address > 0x77) {
        PyErr_SetString(PyExc_ValueError, "I2C address must be between 0x08 and 0x77");
        return NULL;
    }

    PyObject *filename;
    if (!PyUnicode_FSConverter(device_arg, &filename)) {
        return NULL;
    }
    const char *path = PyBytes_AS_STRING(filename);

    VL53L8CX_Configuration sensor = {0};
    uint8_t alive = 0;
    uint8_t status = VL53L8CX_STATUS_OK;
    int error = vl53l8cx_i2c_open(&sensor.platform, path, (uint8_t)address);
    if (error == 0) {
        /* Keep the GIL across the ULD's page-select, read, and restore sequence. */
        status = vl53l8cx_is_alive(&sensor, &alive);
        error = sensor.platform.io_error;
        int close_error = vl53l8cx_platform_close(&sensor.platform);
        if (error == 0) {
            error = close_error;
        }
    }

    PyObject *result;
    if (error != 0) {
        errno = error;
        result = PyErr_SetFromErrnoWithFilename(PyExc_OSError, path);
    } else if (status != VL53L8CX_STATUS_OK) {
        result = PyErr_Format(PyExc_OSError, "ST ULD probe failed with status %u on %R",
                              (unsigned int)status, device_arg);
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
