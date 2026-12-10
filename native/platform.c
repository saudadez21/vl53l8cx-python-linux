#define _POSIX_C_SOURCE 200809L

#include "platform.h"

#include <errno.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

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

static bool valid_ranging_frame(const uint8_t *data, uint32_t size, uint8_t zones)
{
    enum { DISTANCE = 1U, STATUS = 2U, COUNT = 4U };
    unsigned int fields = 0;
    if (size < 24 || size % 4 != 0) {
        return false;
    }

    /* Follow the ULD's block boundaries before its parser copies block data. */
    for (uint32_t offset = 16; offset < size;) {
        if (offset % 4 != 0 || size - offset < 4) {
            return false;
        }
        const uint8_t *wire = data + offset;
        const union Block_header header = {
            .bytes = ((uint32_t)wire[0] << 24) | ((uint32_t)wire[1] << 16) |
                     ((uint32_t)wire[2] << 8) | wire[3],
        };
        uint32_t type = header.type;
        uint32_t payload = header.size;
        if (type > 1 && type < 13) {
            payload *= type;
        }

        uint32_t remaining = size - offset - 4;
        unsigned int field = 0;
        uint32_t expected = zones;
        switch (header.idx) {
            case VL53L8CX_DISTANCE_IDX:
                field = DISTANCE;
                expected *= sizeof(int16_t);
                break;
            case VL53L8CX_TARGET_STATUS_IDX:
                field = STATUS;
                break;
            case VL53L8CX_NB_TARGET_DETECTED_IDX:
                field = COUNT;
                break;
            case VL53L8CX_METADATA_IDX:
                /* The ULD reads the silicon temperature at offset + 12. */
                if (payload < 9 || payload > remaining) {
                    return false;
                }
                break;
            default:
                /* The ULD skips opaque footer words without reading a payload. */
                if (offset < size - 8 && payload > remaining) {
                    return false;
                }
                break;
        }
        if (field && ((fields & field) || payload != expected || payload > remaining)) {
            return false;
        }
        fields |= field;
        offset += 4 + payload;
    }
    return fields == (DISTANCE | STATUS | COUNT);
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
    if (error == 0 && platform->frame_zones != 0 &&
        !valid_ranging_frame(data, size, platform->frame_zones)) {
        error = EPROTO;
    }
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
