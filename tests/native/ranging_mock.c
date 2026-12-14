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
static bool interrupt_read;
static bool init_failure;
static bool start_failure;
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

static int frame_read(VL53L8CX_Platform *platform, uint16_t reg, uint8_t *data,
                      uint32_t size)
{
    if (reg != 0 || size == 1) {
        return mock_read(platform, reg, data, size);
    }

    ssize_t received;
    if (size == 4) {
        /* Checking readiness peeks at the next frame without consuming it. */
        off_t offset = lseek(platform->fd, 0, SEEK_CUR);
        if (offset < 0) {
            return errno;
        }
        received = pread(platform->fd, data, size, offset);
    } else {
        received = read(platform->fd, data, size);
    }
    if (received < 0) {
        return errno;
    }
    return (uint32_t)received == size ? 0 : EIO;
}

static const vl53l8cx_transport_ops frame_transport = {
    .read = frame_read,
    .write = mock_write,
};

static int mock_open(VL53L8CX_Platform *platform, const char *device)
{
    static const vl53l8cx_transport_ops mock_transport = {
        .read = mock_read,
        .write = mock_write,
    };

    init_failure = strcmp(device, "init-failure") == 0;
    start_failure = strcmp(device, "failed-start-and-stop") == 0;
    stop_timeout = start_failure || strcmp(device, "stop-timeout") == 0;
    stop_go2_status = 0x84;
    interrupt_start = strcmp(device, "interrupt-start") == 0;
    interrupt_read = strcmp(device, "interrupt-read") == 0;
    notify_fd = -1;
    release_fd = -1;
    const char *path = "/dev/null";
    const char frame_prefix[] = "frame-stream:";
    const vl53l8cx_transport_ops *transport = &mock_transport;
    int unexpected_go2_status;
    if (strncmp(device, frame_prefix, sizeof(frame_prefix) - 1) == 0) {
        path = device + sizeof(frame_prefix) - 1;
        transport = &frame_transport;
    } else if (sscanf(device, "stop-unexpected:%d", &unexpected_go2_status) == 1 &&
               (unexpected_go2_status == 0 || unexpected_go2_status == 1)) {
        stop_go2_status = (uint8_t)unexpected_go2_status;
    } else if (!stop_timeout && !interrupt_start && !interrupt_read && !init_failure &&
               strcmp(device, "not-ready") != 0 &&
               sscanf(device, "blocking-stop:%d:%d", &notify_fd, &release_fd) != 2) {
        return EINVAL;
    }

    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return errno;
    }
    platform->fd = fd;
    platform->transport = transport;
    return 0;
}

int __wrap_vl53l8cx_i2c_open(VL53L8CX_Platform *platform, const char *device,
                             uint8_t address7)
{
    int error = mock_open(platform, device);
    if (error == 0) {
        platform->address = (uint16_t)address7 << 1;
    }
    return error;
}

int __wrap_vl53l8cx_spi_open(VL53L8CX_Platform *platform, const char *device,
                             uint32_t speed_hz)
{
    int error = mock_open(platform, device);
    if (error == 0) {
        platform->spi_speed_hz = speed_hz;
    }
    return error;
}

uint8_t __wrap_vl53l8cx_init(VL53L8CX_Configuration *device)
{
    if (init_failure) {
        device->platform.io_error = EREMOTEIO;
        return VL53L8CX_STATUS_ERROR;
    }
    return VL53L8CX_STATUS_OK;
}

uint8_t __wrap_vl53l8cx_set_resolution(VL53L8CX_Configuration *device,
                                       uint8_t resolution)
{
    device->platform.ranging_resolution = resolution;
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
    if (start_failure) {
        device->platform.io_error = EREMOTEIO;
        return VL53L8CX_STATUS_ERROR;
    }
    if (device->platform.transport == &frame_transport) {
        /* A two-byte fixture prefix supplies the size negotiated at startup. */
        uint8_t size[2];
        if (read(device->platform.fd, size, sizeof(size)) != sizeof(size)) {
            return VL53L8CX_STATUS_ERROR;
        }
        device->data_read_size = ((uint32_t)size[0] << 8) | size[1];
        device->streamcount = UINT8_MAX;
    }
    if (interrupt_start) {
        interrupt_start = false;
        raise(SIGINT);
    }
    return VL53L8CX_STATUS_OK;
}

int __real_nanosleep(const struct timespec *request, struct timespec *remaining);

int __wrap_nanosleep(const struct timespec *request, struct timespec *remaining)
{
    if (interrupt_read && remaining == NULL) {
        interrupt_read = false;
        raise(SIGINT);
        return 0;
    }
    if (stop_timeout) {
        return 0;
    }
    if (notify_fd < 0) {
        return __real_nanosleep(request, remaining);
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
