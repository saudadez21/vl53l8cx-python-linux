#ifndef VL53L8CX_PYTHON_SENSOR_H
#define VL53L8CX_PYTHON_SENSOR_H

#include <Python.h>

#include <stdint.h>

int vl53l8cx_parse_i2c_args(PyObject *args, const char *format, PyObject **filename,
                            uint8_t *address);
PyObject *vl53l8cx_i2c_exception(PyObject *filename, const char *operation, int error,
                                 uint8_t status);
int vl53l8cx_add_i2c_sensor(PyObject *module);

#endif
