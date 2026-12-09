#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "vl53l8cx_api.h"

static bool stop_timeout;
static uint8_t stop_go2_status;
static bool interrupt_start;
static int notify_fd = -1;
static int release_fd = -1;

static int mock_read(VL53L8CX_Platform *platform, uint16_t reg, uint8_t *data,
                     uint32_t size)
{
    (void)platform;
    memset(data, 0, size);
    if (size == 1) {
        if (reg == 0x00) {
            data[0] = 0xf0;
        } else if (reg == 0x01) {
            data[0] = 0x0c;
        } else if (reg == 0x06 && !stop_timeout) {
            data[0] = 0x80;
        } else if (reg == 0x07) {
            data[0] = stop_go2_status;
        }
    }
    return 0;
}

static int mock_write(VL53L8CX_Platform *platform, uint16_t reg, const uint8_t *data,
                      uint32_t size)
{
    (void)platform;
    (void)reg;
    (void)data;
    (void)size;
    return 0;
}

int __wrap_vl53l8cx_i2c_open(VL53L8CX_Platform *platform, const char *device,
                             uint8_t address7)
{
    static const vl53l8cx_transport_ops mock_transport = {
        .read = mock_read,
        .write = mock_write,
    };

    stop_timeout = strcmp(device, "stop-timeout") == 0;
    stop_go2_status = 0x84;
    interrupt_start = strcmp(device, "interrupt-start") == 0;
    notify_fd = -1;
    release_fd = -1;
    int unexpected_go2_status;
    if (sscanf(device, "stop-unexpected:%d", &unexpected_go2_status) == 1 &&
        (unexpected_go2_status == 0 || unexpected_go2_status == 1)) {
        stop_go2_status = (uint8_t)unexpected_go2_status;
    } else if (!stop_timeout && !interrupt_start &&
               sscanf(device, "blocking-stop:%d:%d", &notify_fd, &release_fd) != 2) {
        return EINVAL;
    }

    int fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return errno;
    }
    platform->fd = fd;
    platform->address = (uint16_t)address7 << 1;
    platform->transport = &mock_transport;
    return 0;
}

uint8_t __wrap_vl53l8cx_init(VL53L8CX_Configuration *device)
{
    (void)device;
    return VL53L8CX_STATUS_OK;
}

uint8_t __wrap_vl53l8cx_set_resolution(VL53L8CX_Configuration *device,
                                       uint8_t resolution)
{
    (void)device;
    (void)resolution;
    return VL53L8CX_STATUS_OK;
}

uint8_t __wrap_vl53l8cx_set_ranging_frequency_hz(VL53L8CX_Configuration *device,
                                                 uint8_t frequency)
{
    (void)device;
    (void)frequency;
    return VL53L8CX_STATUS_OK;
}

uint8_t __wrap_vl53l8cx_start_ranging(VL53L8CX_Configuration *device)
{
    (void)device;
    if (interrupt_start) {
        interrupt_start = false;
        raise(SIGINT);
    }
    return VL53L8CX_STATUS_OK;
}

int __wrap_nanosleep(const struct timespec *request, struct timespec *remaining)
{
    (void)request;
    (void)remaining;
    if (notify_fd < 0) {
        return 0;
    }

    /* A Python thread must be able to continue while the ULD waits. */
    struct pollfd wakeup = {.fd = release_fd, .events = POLLIN};
    if (write(notify_fd, "S", 1) != 1) {
        return -1;
    }
    char byte;
    bool released = poll(&wakeup, 1, 2000) == 1 && read(release_fd, &byte, 1) == 1;
    return write(notify_fd, released ? "R" : "T", 1) == 1 ? 0 : -1;
}
