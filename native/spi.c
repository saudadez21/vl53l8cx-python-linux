#define _POSIX_C_SOURCE 200809L

#include "platform.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/spi/spidev.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

enum {
    /* Leave room for the command and alignment in spidev's bounce buffers. */
    SPI_CHUNK_SIZE = 1024,
    SPI_REGISTER_COUNT = 1U << 15,
    SPI_WRITE_FLAG = 1U << 15,
};

static int spi_transfer(VL53L8CX_Platform *platform, uint16_t reg, uint8_t *rx,
                        const uint8_t *tx, uint32_t size)
{
    if (reg >= SPI_REGISTER_COUNT || size > (uint32_t)SPI_REGISTER_COUNT - reg) {
        return EINVAL;
    }

    uint16_t direction = tx == NULL ? 0 : SPI_WRITE_FLAG;
    uint8_t command_bytes[2 + SPI_CHUNK_SIZE];
    uint8_t response_bytes[sizeof(command_bytes)];
    for (uint32_t offset = 0; offset < size;) {
        uint32_t length =
            size - offset > SPI_CHUNK_SIZE ? SPI_CHUNK_SIZE : size - offset;
        uint16_t command = (reg + offset) | direction;
        command_bytes[0] = (uint8_t)(command >> 8);
        command_bytes[1] = (uint8_t)command;
        if (tx == NULL) {
            memset(command_bytes + 2, 0, length);
        } else {
            memcpy(command_bytes + 2, tx + offset, length);
        }

        /* Clock the command and data in one transfer on the same chip select. */
        struct spi_ioc_transfer transfer = {
            .tx_buf = (uintptr_t)command_bytes,
            .rx_buf = rx == NULL ? 0 : (uintptr_t)response_bytes,
            .len = 2 + length,
            .speed_hz = platform->spi_speed_hz,
            .bits_per_word = 8,
        };
        int result = ioctl(platform->fd, SPI_IOC_MESSAGE(1), &transfer);
        if (result < 0) {
            return errno;
        }
        if ((uint32_t)result != transfer.len) {
            return EIO;
        }
        if (rx != NULL) {
            memcpy(rx + offset, response_bytes + 2, length);
        }
        offset += length;
    }
    return 0;
}

static int spi_read(VL53L8CX_Platform *platform, uint16_t reg, uint8_t *data,
                    uint32_t size)
{
    return spi_transfer(platform, reg, data, NULL, size);
}

static int spi_write(VL53L8CX_Platform *platform, uint16_t reg, const uint8_t *data,
                     uint32_t size)
{
    return spi_transfer(platform, reg, NULL, data, size);
}

static const vl53l8cx_transport_ops spi_transport = {
    .read = spi_read,
    .write = spi_write,
};

int vl53l8cx_spi_open(VL53L8CX_Platform *platform, const char *device,
                      uint32_t speed_hz)
{
    if (platform->transport != NULL) {
        return EBUSY;
    }
    platform->fd = -1;
    platform->io_error = 0;
    if (speed_hz == 0 || speed_hz > VL53L8CX_SPI_MAX_SPEED_HZ) {
        return EINVAL;
    }

    int fd = open(device, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        return errno;
    }

    /* Mode 3 with MSB-first words and active-low chip select. */
    uint32_t mode = SPI_MODE_3;
    if (ioctl(fd, SPI_IOC_WR_MODE32, &mode) < 0) {
        int error = errno;
        close(fd);
        return error;
    }

    platform->fd = fd;
    platform->spi_speed_hz = speed_hz;
    platform->transport = &spi_transport;
    return 0;
}
