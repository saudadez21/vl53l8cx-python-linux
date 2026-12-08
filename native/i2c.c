#define _POSIX_C_SOURCE 200809L

#include "platform.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

/* Use bounded transactions and a fixed-size write buffer. */
enum { I2C_CHUNK_SIZE = 240 };

static int transfer(int fd, struct i2c_msg *messages, uint32_t count)
{
    struct i2c_rdwr_ioctl_data request = {
        .msgs = messages,
        .nmsgs = count,
    };
    int result = ioctl(fd, I2C_RDWR, &request);
    if (result < 0) {
        return errno;
    }
    return (uint32_t)result == count ? 0 : EIO;
}

static int i2c_read(VL53L8CX_Platform *platform, uint16_t reg, uint8_t *data,
                    uint32_t size)
{
    if (size > (uint32_t)UINT16_MAX + 1U - reg) {
        return EINVAL;
    }

    for (uint32_t offset = 0; offset < size;) {
        uint16_t length = size - offset > I2C_CHUNK_SIZE
                              ? I2C_CHUNK_SIZE
                              : (uint16_t)(size - offset);
        uint16_t first = reg + offset;
        uint8_t address_bytes[] = {(uint8_t)(first >> 8), (uint8_t)first};
        uint16_t address7 = platform->address >> 1;
        struct i2c_msg messages[] = {
            {.addr = address7, .len = sizeof(address_bytes), .buf = address_bytes},
            {.addr = address7, .flags = I2C_M_RD, .len = length, .buf = data + offset},
        };
        int error = transfer(platform->fd, messages, 2);
        if (error != 0) {
            return error;
        }
        offset += length;
    }
    return 0;
}

static int i2c_write(VL53L8CX_Platform *platform, uint16_t reg,
                     const uint8_t *data, uint32_t size)
{
    if (size > (uint32_t)UINT16_MAX + 1U - reg) {
        return EINVAL;
    }

    uint8_t payload[2 + I2C_CHUNK_SIZE];
    for (uint32_t offset = 0; offset < size;) {
        uint16_t length = size - offset > I2C_CHUNK_SIZE
                              ? I2C_CHUNK_SIZE
                              : (uint16_t)(size - offset);
        uint16_t first = reg + offset;
        payload[0] = (uint8_t)(first >> 8);
        payload[1] = (uint8_t)first;
        memcpy(payload + 2, data + offset, length);

        struct i2c_msg message = {
            .addr = platform->address >> 1,
            .len = length + 2,
            .buf = payload,
        };
        int error = transfer(platform->fd, &message, 1);
        if (error != 0) {
            return error;
        }
        offset += length;
    }
    return 0;
}

static const vl53l8cx_transport_ops i2c_transport = {
    .read = i2c_read,
    .write = i2c_write,
};

int vl53l8cx_i2c_open(VL53L8CX_Platform *platform, const char *device,
                      uint8_t address7)
{
    if (platform->transport != NULL) {
        return EBUSY;
    }
    platform->fd = -1;
    platform->io_error = 0;

    int fd = open(device, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        return errno;
    }

    int error = 0;
    unsigned long functions = 0;
    if (ioctl(fd, I2C_FUNCS, &functions) < 0) {
        error = errno;
    } else if ((functions & I2C_FUNC_I2C) == 0) {
        error = EOPNOTSUPP;
    } else if (ioctl(fd, I2C_SLAVE, (unsigned long)address7) < 0) {
        error = errno;
    }
    if (error != 0) {
        close(fd);
        return error;
    }

    platform->fd = fd;
    platform->address = (uint16_t)address7 << 1;
    platform->transport = &i2c_transport;
    return 0;
}
