#define _POSIX_C_SOURCE 200809L

#include "platform.h"

#include <errno.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "gpio.h"
#include "vl53l8cx_api.h"

static uint8_t uld_status(VL53L8CX_Platform *platform, int error)
{
    if (error == 0) {
        return VL53L8CX_STATUS_OK;
    }
    if (platform->io_error == 0) {
        platform->io_error = error;
    }
    return VL53L8CX_STATUS_ERROR;
}

int vl53l8cx_platform_close(VL53L8CX_Platform *platform)
{
    if (platform->transport == NULL) {
        return 0;
    }

    int fd = platform->fd;
    platform->fd = -1;
    platform->transport = NULL;
    /* Linux releases the descriptor even if close reports EINTR. */
    return close(fd) == 0 ? 0 : errno;
}

uint8_t VL53L8CX_RdByte(VL53L8CX_Platform *platform, uint16_t reg, uint8_t *value)
{
    *value = 0;
    return VL53L8CX_RdMulti(platform, reg, value, 1);
}

uint8_t VL53L8CX_WrByte(VL53L8CX_Platform *platform, uint16_t reg, uint8_t value)
{
    return VL53L8CX_WrMulti(platform, reg, &value, 1);
}

uint8_t VL53L8CX_RdMulti(VL53L8CX_Platform *platform, uint16_t reg, uint8_t *data,
                         uint32_t size)
{
    int error = platform->transport == NULL
                    ? EBADF
                    : platform->transport->read(platform, reg, data, size);
    if (error != 0 && size != 0) {
        /* Some ULD routines still process the read buffer on failure. */
        memset(data, 0, size);
    }
    return uld_status(platform, error);
}

uint8_t VL53L8CX_WrMulti(VL53L8CX_Platform *platform, uint16_t reg, uint8_t *data,
                         uint32_t size)
{
    int error = platform->transport == NULL
                    ? EBADF
                    : platform->transport->write(platform, reg, data, size);
    return uld_status(platform, error);
}

uint8_t VL53L8CX_WaitMs(VL53L8CX_Platform *platform, uint32_t milliseconds)
{
    struct timespec remaining = {
        .tv_sec = milliseconds / 1000U,
        .tv_nsec = (long)(milliseconds % 1000U) * 1000000L,
    };
    struct timespec requested = remaining;

    while (nanosleep(&requested, &remaining) != 0) {
        if (errno != EINTR) {
            return uld_status(platform, errno);
        }
        requested = remaining;
    }
    return VL53L8CX_STATUS_OK;
}

uint8_t VL53L8CX_PulseSyncOnStop(VL53L8CX_Platform *platform)
{
    return platform->external_sync
               ? uld_status(platform, vl53l8cx_gpio_pulse(platform->sync_fd))
               : VL53L8CX_STATUS_OK;
}

void VL53L8CX_SwapBuffer(uint8_t *buffer, uint16_t size)
{
    /* Swap between 32-bit big-endian wire words and host byte order. */
    while (size >= sizeof(uint32_t)) {
        uint32_t word = ((uint32_t)buffer[0] << 24) | ((uint32_t)buffer[1] << 16) |
                        ((uint32_t)buffer[2] << 8) | buffer[3];
        memcpy(buffer, &word, sizeof(word));
        buffer += sizeof(word);
        size -= sizeof(word);
    }
}
