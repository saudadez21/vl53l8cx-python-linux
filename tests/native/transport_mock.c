#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <linux/spi/spidev.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "vl53l8cx_api.h"
#include "vl53l8cx_plugin_xtalk.h"

enum { TEST_ADDRESS = 0x2A, TEST_SPEED_HZ = 1500000 };

typedef enum { I2C, SPI } bus_kind;
typedef enum { TRANSFER_OK, SHORT_READ, WRITE_ERROR } transfer_fault;
typedef enum { MATCHING_ID, WRONG_REVISION, SHORT_ID_READ } probe_reply;
typedef enum { NO_DCI_FAILURE, DCI_PAYLOAD_ERROR, DCI_MCU_ERROR } dci_failure;

static bus_kind bus;
static int adapter_fd;
static unsigned int probe_step;
static bool probing;
static probe_reply reply;
static uint16_t first_register;
static uint32_t expected_size;
static uint32_t transferred;
static uint32_t chunk_size;
static transfer_fault fault;
static bool reading;
static dci_failure dci_fault;
static unsigned int dci_step;

static uint8_t payload_byte(uint32_t offset)
{
    return (uint8_t)(offset ^ (offset >> 8));
}

static int exchange_failed_dci_read(uint16_t reg, uint8_t *read_buffer,
                                    const uint8_t *write_buffer, uint32_t size)
{
    unsigned int step = dci_step++;
    if (step == 0) {
        /* The DCI request is the only write permitted when the read fails. */
        assert(reg == VL53L8CX_UI_CMD_END - 11 && size == 12);
        assert(write_buffer != NULL && write_buffer[9] == 0x02);
        return TRANSFER_OK;
    }
    if (step == 1) {
        assert(reg == VL53L8CX_UI_CMD_STATUS && size == 4 && read_buffer != NULL);
        memset(read_buffer, 0, size);
        read_buffer[1] = 0x03;
        if (dci_fault == DCI_MCU_ERROR) {
            read_buffer[2] = 0x7f;
        }
        return TRANSFER_OK;
    }
    assert(step == 2 && reg == VL53L8CX_UI_CMD_START && read_buffer != NULL);
    memset(read_buffer, 0, size);
    return dci_fault == DCI_PAYLOAD_ERROR ? SHORT_READ : TRANSFER_OK;
}

static int exchange(uint16_t reg, uint8_t *read_buffer, const uint8_t *write_buffer,
                    uint32_t size)
{
    if (dci_fault != NO_DCI_FAILURE) {
        return exchange_failed_dci_read(reg, read_buffer, write_buffer, size);
    }
    if (probing) {
        /* Sensor identity uses the same bank select and reads on both buses. */
        static const uint16_t registers[] = {0x7fff, 0, 1, 0x7fff};
        assert(probe_step < 4 && size == 1 && reg == registers[probe_step]);
        unsigned int step = probe_step++;
        if (step == 0 || step == 3) {
            assert(write_buffer != NULL && write_buffer[0] == (step == 0 ? 0 : 2));
        } else {
            assert(read_buffer != NULL);
            read_buffer[0] = step == 1 ? 0xf0 : (reply == WRONG_REVISION ? 0 : 0x0c);
            if (step == 1 && reply == SHORT_ID_READ) {
                return SHORT_READ;
            }
        }
        return TRANSFER_OK;
    }

    assert(transferred < expected_size && reg == first_register + transferred);
    uint32_t remaining = expected_size - transferred;
    assert(size == (remaining > chunk_size ? chunk_size : remaining));
    assert((read_buffer != NULL) == reading);
    if (transferred != 0 && fault != TRANSFER_OK) {
        return fault;
    }
    for (uint32_t index = 0; index < size; ++index) {
        uint8_t value = payload_byte(transferred + index);
        if (reading) {
            read_buffer[index] = value;
        } else {
            assert(write_buffer[index] == value);
        }
    }
    transferred += size;
    return TRANSFER_OK;
}

static int i2c_transfer(const struct i2c_rdwr_ioctl_data *request)
{
    uint32_t count = request->nmsgs;
    const struct i2c_msg *messages = request->msgs;
    assert(count == 1 || count == 2);
    assert(messages[0].addr == TEST_ADDRESS && messages[0].flags == 0);
    assert(messages[0].len >= 2);
    uint16_t reg = (uint16_t)((messages[0].buf[0] << 8) | messages[0].buf[1]);
    int result;
    if (count == 2) {
        assert(messages[0].len == 2);
        assert(messages[1].addr == TEST_ADDRESS && messages[1].flags == I2C_M_RD);
        result = exchange(reg, messages[1].buf, NULL, messages[1].len);
    } else {
        result = exchange(reg, NULL, messages[0].buf + 2, messages[0].len - 2U);
    }
    if (result == WRITE_ERROR) {
        errno = EREMOTEIO;
        return -1;
    }
    return result == SHORT_READ ? (int)count - 1 : (int)count;
}

static int spi_transfer(const struct spi_ioc_transfer *message)
{
    assert(message->tx_buf != 0 && message->len > 2);
    assert(message->speed_hz == TEST_SPEED_HZ);
    assert(message->bits_per_word == 8 && message->cs_change == 0);

    const uint8_t *command = (const uint8_t *)(uintptr_t)message->tx_buf;
    uint16_t reg = (uint16_t)(((command[0] & 0x7fU) << 8) | command[1]);
    uint32_t size = message->len - 2;
    bool write = (command[0] & 0x80U) != 0;
    assert(write == (message->rx_buf == 0));
    int result;
    if (write) {
        result = exchange(reg, NULL, command + 2, size);
    } else {
        for (uint32_t index = 0; index < size; ++index) {
            assert(command[index + 2] == 0);
        }
        uint8_t *reply = (uint8_t *)(uintptr_t)message->rx_buf;
        reply[0] = 0xa5;
        reply[1] = 0x5a;
        result = exchange(reg, reply + 2, NULL, size);
    }
    if (result == WRITE_ERROR) {
        errno = EREMOTEIO;
        return -1;
    }
    return result == SHORT_READ ? (int)message->len - 1 : (int)message->len;
}

int __wrap_ioctl(int fd, unsigned long request, ...)
{
    va_list args;
    va_start(args, request);

    int result = 0;
    if (bus == SPI) {
        if (request == SPI_IOC_WR_MODE32) {
            assert(adapter_fd == -1);
            adapter_fd = fd;
            assert(*va_arg(args, uint32_t *) == SPI_MODE_3);
        } else {
            assert(fd == adapter_fd && request == SPI_IOC_MESSAGE(1));
            result = spi_transfer(va_arg(args, struct spi_ioc_transfer *));
        }
    } else if (request == I2C_FUNCS) {
        assert(adapter_fd == -1);
        adapter_fd = fd;
        *va_arg(args, unsigned long *) = I2C_FUNC_I2C;
    } else {
        assert(fd == adapter_fd);
        if (request == I2C_SLAVE) {
            assert(va_arg(args, unsigned long) == TEST_ADDRESS);
        } else {
            assert(request == I2C_RDWR);
            result = i2c_transfer(va_arg(args, struct i2c_rdwr_ioctl_data *));
        }
    }
    va_end(args);
    return result;
}

static void select_transfer(uint16_t reg, uint32_t size, bool read,
                            transfer_fault error)
{
    first_register = reg;
    expected_size = size;
    transferred = 0;
    reading = read;
    fault = error;
}

static void check_probe(VL53L8CX_Configuration *sensor, probe_reply response,
                        int expected_error)
{
    uint8_t alive = 0;
    probing = true;
    reply = response;
    probe_step = 0;
    sensor->platform.io_error = 0;
    assert((vl53l8cx_is_alive(sensor, &alive) == VL53L8CX_STATUS_OK) ==
           (expected_error == 0));
    assert((alive != 0) == (response == MATCHING_ID));
    assert(probe_step == 4 && sensor->platform.io_error == expected_error);
    probing = false;
}

static void check_failed_dci_read(VL53L8CX_Configuration *sensor,
                                  uint8_t (*set_config)(VL53L8CX_Configuration *,
                                                        uint8_t),
                                  uint8_t value)
{
    dci_fault = DCI_PAYLOAD_ERROR;
    dci_step = 0;
    sensor->platform.io_error = 0;
    assert(set_config(sensor, value) != VL53L8CX_STATUS_OK);
    assert(dci_step == 3 && sensor->platform.io_error == EIO);

    dci_fault = DCI_MCU_ERROR;
    dci_step = 0;
    sensor->platform.io_error = 0;
    assert(set_config(sensor, value) == VL53L8CX_MCU_ERROR);
    assert(dci_step >= 2 && sensor->platform.io_error == 0);

    dci_fault = NO_DCI_FAILURE;
}

static uint8_t calibrate_xtalk(VL53L8CX_Configuration *sensor, uint8_t samples)
{
    return vl53l8cx_calibrate_xtalk(sensor, 3, samples, 600);
}

static void check_bus(bus_kind kind, uint32_t chunk, uint32_t write_size)
{
    VL53L8CX_Configuration sensor = {0};
    VL53L8CX_Platform *platform = &sensor.platform;
    bus = kind;
    chunk_size = chunk;
    adapter_fd = -1;
    if (bus == SPI) {
        assert(vl53l8cx_spi_open(platform, "/dev/null", TEST_SPEED_HZ) == 0);
    } else {
        assert(vl53l8cx_i2c_open(platform, "/dev/null", TEST_ADDRESS) == 0);
    }

    check_probe(&sensor, SHORT_ID_READ, EIO);
    check_probe(&sensor, WRONG_REVISION, 0);
    check_probe(&sensor, MATCHING_ID, 0);

    static uint8_t data[0x8000];
    uint32_t read_size = 2 * chunk_size + 7;
    select_transfer(0x0102, read_size, true, TRANSFER_OK);
    assert(VL53L8CX_RdMulti(platform, first_register, data, read_size) ==
           VL53L8CX_STATUS_OK);
    assert(transferred == read_size);
    for (uint32_t index = 0; index < read_size; ++index) {
        assert(data[index] == payload_byte(index));
    }

    for (uint32_t index = 0; index < write_size; ++index) {
        data[index] = payload_byte(index);
    }
    select_transfer(0, write_size, false, TRANSFER_OK);
    assert(VL53L8CX_WrMulti(platform, first_register, data, write_size) ==
           VL53L8CX_STATUS_OK);
    assert(transferred == write_size);

    select_transfer(0x0102, read_size, true, SHORT_READ);
    assert(VL53L8CX_RdMulti(platform, first_register, data, read_size) !=
           VL53L8CX_STATUS_OK);
    assert(transferred == chunk && platform->io_error == EIO);

    platform->io_error = 0;
    for (uint32_t index = 0; index < write_size; ++index) {
        data[index] = payload_byte(index);
    }
    select_transfer(0, write_size, false, WRITE_ERROR);
    assert(VL53L8CX_WrMulti(platform, first_register, data, write_size) !=
           VL53L8CX_STATUS_OK);
    assert(transferred == chunk && platform->io_error == EREMOTEIO);

    platform->io_error = 0;
    uint16_t last_register = bus == SPI ? 0x7fff : 0xffff;
    assert(VL53L8CX_WrMulti(platform, last_register, data, 2) != VL53L8CX_STATUS_OK);
    assert(platform->io_error == EINVAL);

    check_failed_dci_read(&sensor, vl53l8cx_set_resolution, VL53L8CX_RESOLUTION_4X4);
    check_failed_dci_read(&sensor, vl53l8cx_set_resolution, VL53L8CX_RESOLUTION_8X8);
    check_failed_dci_read(&sensor, vl53l8cx_set_ranging_mode,
                          VL53L8CX_RANGING_MODE_CONTINUOUS);
    check_failed_dci_read(&sensor, vl53l8cx_set_external_sync_pin_enable, 1);
    check_failed_dci_read(&sensor, vl53l8cx_set_ranging_frequency_hz, 30);
    check_failed_dci_read(&sensor, calibrate_xtalk, 4);

    assert(vl53l8cx_platform_close(platform) == 0);
    assert(fcntl(adapter_fd, F_GETFD) == -1 && errno == EBADF);
}

int main(void)
{
    check_bus(I2C, 240, 2 * 240 + 7);
    check_bus(SPI, 1024, 0x8000);
    return 0;
}
