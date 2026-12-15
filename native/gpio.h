#ifndef VL53L8CX_GPIO_H
#define VL53L8CX_GPIO_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    const char *chip;
    uint32_t offset;
} vl53l8cx_gpio_line;

/* Return zero on success or a positive errno on failure. */
int vl53l8cx_gpio_request(const vl53l8cx_gpio_line *line, bool output,
                          bool initial_high, int *fd);
int vl53l8cx_gpio_set(int fd, bool high);
int vl53l8cx_gpio_pulse(int fd);

/* Consume one falling-edge event, or return success with edge clear on timeout. */
int vl53l8cx_gpio_wait(int fd, int timeout_ms, bool *edge);

#endif
