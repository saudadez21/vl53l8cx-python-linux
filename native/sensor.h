#ifndef VL53L8CX_PYTHON_SENSOR_H
#define VL53L8CX_PYTHON_SENSOR_H

#include <Python.h>

#include "core.h"

int vl53l8cx_parse_uint32(PyObject *arg, const char *name, uint32_t *value);
PyObject *vl53l8cx_raise_result(PyObject *filename, vl53l8cx_result result);
PyObject *vl53l8cx_sensor_type_new(PyObject *module);
PyObject *vl53l8cx_native_open(PyTypeObject *type, PyObject *filename,
                               const vl53l8cx_endpoint *endpoint,
                               const vl53l8cx_pins *pins, uint32_t target_slots);

#endif
