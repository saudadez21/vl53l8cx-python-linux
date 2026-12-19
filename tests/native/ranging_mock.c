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

#include "gpio.h"
#include "vl53l8cx_api.h"
#include "vl53l8cx_plugin_xtalk.h"

static bool stop_timeout;
static uint8_t stop_go2_status;
static bool interrupt_start;
static bool interrupt_read;
static bool init_failure;
static bool start_failure;
static bool integration_failure;
static int config_log_fd = -1;
static int power_log_fd = -1;
static char power_fault[16];
static uint8_t power_mode;
static bool wake_pending;
static int dci_log_fd = -1;
static uint16_t dci_index;
static unsigned int motion_fail_write;
static char xtalk_fault[16];
static uint8_t xtalk_data[VL53L8CX_XTALK_BUFFER_SIZE];
static bool calibration_configured;
static bool calibrating;
static unsigned int decoder_size;
static int sync_gpio_fd = -1;
static int lp_gpio_fd = -1;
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
            /* Stop checks bit 7. Wake waits for bit 0 to be set. */
            data[0] = 0x80;
            if (wake_pending && strcmp(power_fault, "wake-timeout") != 0) {
                data[0] |= 1;
                wake_pending = false;
            }
            if (power_log_fd >= 0) {
                (void)dprintf(power_log_fd, "poll\n");
            }
        } else if (reg == 0x07) {
            data[0] = stop_go2_status;
        } else if (reg == 0x09) {
            if (power_log_fd >= 0) {
                (void)dprintf(power_log_fd, "mode\n");
            }
            if (strcmp(power_fault, "read") == 0) {
                return EREMOTEIO;
            }
            data[0] = power_mode;
        } else if (reg == 0x0f) {
            if (strcmp(power_fault, "wake-read") == 0) {
                return EREMOTEIO;
            }
            data[0] = 0x40; /* Ordinary sleep retains firmware. */
        }
    }
    return 0;
}

static int mock_write(VL53L8CX_Platform *platform, uint16_t reg, const uint8_t *data,
                      uint32_t size)
{
    (void)platform;
    if (reg == 0x7fff && size == 1 && data[0] == 0 && power_mode != 0 &&
        strcmp(power_fault, "bank") == 0) {
        return EREMOTEIO;
    }
    if (size == 1 && (reg == 0x09 || reg == 0x0f)) {
        if (power_log_fd >= 0) {
            (void)dprintf(power_log_fd, "%02x=%02x\n", reg, data[0]);
        }
        if (strcmp(power_fault, "write") == 0) {
            return EREMOTEIO;
        }
        if (reg == 0x09) {
            wake_pending = power_mode == 0x02 && data[0] == 0x04;
            power_mode = data[0];
        }
    }
    return 0;
}

static int frame_read(VL53L8CX_Platform *platform, uint16_t reg, uint8_t *data,
                      uint32_t size)
{
    if (reg == VL53L8CX_UI_CMD_STATUS && size == 4) {
        memset(data, 0, size);
        data[1] = 3;
        return 0;
    }
    if (reg == VL53L8CX_UI_CMD_START) {
        /* DCI replies have a four-byte header and big-endian words. */
        memset(data, 0, size);
        if (dci_index == VL53L8CX_DCI_ZONE_CONFIG && size == 20) {
            data[6] = data[7] = platform->ranging_resolution == 16 ? 4 : 8;
        } else if (dci_index == 0x5440 && size == 24) {
            /* Each start consumes the fixture's firmware-reported frame size. */
            return read(platform->fd, data + 14, 2) == 2 ? 0 : EIO;
        } else if (size == sizeof(xtalk_data) + 4) {
            if (strcmp(xtalk_fault, "read") == 0) {
                return EREMOTEIO;
            }
            /* The plugin reads the blocks after an eight-byte prefix. */
            memcpy(data + 8, xtalk_data, sizeof(xtalk_data) - 8);
            if (strcmp(xtalk_fault, "malformed") == 0) {
                data[8] ^= 1;
            }
        } else if ((dci_index == VL53L8CX_DCI_FW_NB_TARGET ||
                    dci_index == VL53L8CX_DCI_VHV_CONFIG ||
                    dci_index == VL53L8CX_DCI_XTALK_CFG) &&
                   size == 28) {
            /* Detect writes that replace more than the selected field. */
            memset(data + 4, 0xa5, 16);
        } else if (!xtalk_fault[0] && (dci_index != 0xE0C4 || size != 20)) {
            return EPROTO;
        }
        return 0;
    }
    if (reg == 0 && size == 4 && calibration_configured) {
        if (!calibrating) {
            return EPROTO;
        }
        memset(data, 0, size);
        if (strcmp(xtalk_fault, "timeout") == 0) {
            data[0] = 0xff;
        } else {
            calibrating = false;
            if (strcmp(xtalk_fault, "failed") == 0) {
                data[2] = 0x7f;
                data[3] = 0x80;
            } else {
                /* Distinguish the calibrated signal grid from the factory data. */
                memcpy(xtalk_data + 0x34, "\x00\x01\x02\x03", 4);
            }
        }
        return 0;
    }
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

static int frame_write(VL53L8CX_Platform *platform, uint16_t reg, const uint8_t *data,
                       uint32_t size)
{
    if (reg == 0x2cf8 && size == sizeof(xtalk_data)) {
        if (strcmp(xtalk_fault, "write") == 0 && platform->ranging_resolution != 0) {
            return EREMOTEIO;
        }
        memcpy(xtalk_data, data, size);
    } else if (reg == 0x2c28) {
        calibration_configured = true;
    } else if (calibration_configured && reg == 0x2ffc && size == 4) {
        if (memcmp(data, "\x00\x03\x00\x00", 4) != 0) {
            return EPROTO;
        }
        calibrating = true;
        if (strcmp(xtalk_fault, "start") == 0) {
            return EREMOTEIO;
        }
    } else if (reg == 0x2c34 && strcmp(xtalk_fault, "reset") == 0 &&
               platform->ranging_resolution != 0) {
        return EREMOTEIO;
    } else if (reg == 0x2c34) {
        calibration_configured = false;
    }
    /* Only single-block DCI writes have a matching payload length. */
    if (reg + size == VL53L8CX_UI_CMD_END + 1 && size >= 12) {
        uint16_t index = ((uint16_t)data[0] << 8) | data[1];
        if (size == 12) {
            dci_index = index;
        } else if (index == VL53L8CX_DCI_MOTION_DETECTOR_CFG &&
                   motion_fail_write != 0 && --motion_fail_write == 0) {
            return EREMOTEIO;
        } else if (dci_log_fd >= 0 &&
                   size == 12U + (((uint32_t)data[2] << 4) | (data[3] >> 4)) &&
                   write(dci_log_fd, data, size) != size) {
            return EIO;
        }
    }
    return mock_write(platform, reg, data, size);
}

/* Minimal boot replies for the real ULD initialization and target setup. */
static int boot_read(VL53L8CX_Platform *platform, uint16_t reg, uint8_t *data,
                     uint32_t size)
{
    memset(data, 0, size);
    if (reg == 0x06 && size == 1) {
        data[0] = 1;
    } else if (reg == 0x21 && size == 1) {
        data[0] = 4;
    } else if (reg == 0x2ffc && size == 4) {
        memcpy(data, "\x0c\x0b\x6c\x9e", 4); /* Pinned firmware checksum. */
    } else if (reg == VL53L8CX_UI_CMD_STATUS && size == 4) {
        data[0] = 2;
        data[1] = 3;
    } else if (reg == VL53L8CX_UI_CMD_START && dci_index == VL53L8CX_DCI_FW_NB_TARGET &&
               size == 28) {
        memset(data + 4, 0xa5, 16);
    } else {
        return mock_read(platform, reg, data, size);
    }
    return 0;
}

static const vl53l8cx_transport_ops boot_transport = {
    .read = boot_read,
    .write = frame_write,
};

static const vl53l8cx_transport_ops frame_transport = {
    .read = frame_read,
    .write = frame_write,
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
    config_log_fd = -1;
    int fail_integration;
    bool trace_config =
        sscanf(device, "config-log:%d:%d", &config_log_fd, &fail_integration) == 2;
    integration_failure = trace_config && fail_integration != 0;
    power_mode = 0;
    wake_pending = false;
    power_log_fd = -1;
    power_fault[0] = '\0';
    bool trace_power =
        sscanf(device, "power-log:%d:%15s", &power_log_fd, power_fault) == 2;
    notify_fd = -1;
    release_fd = -1;
    const char *path = "/dev/null";
    const vl53l8cx_transport_ops *transport = &mock_transport;
    dci_log_fd = -1;
    motion_fail_write = 0;
    decoder_size = 0;
    xtalk_fault[0] = '\0';
    calibration_configured = false;
    calibrating = false;
    int offset = 0;
    int unexpected_go2_status;
    if (sscanf(device, "boot-log:%d", &dci_log_fd) == 1) {
        transport = &boot_transport;
    } else if ((sscanf(device, "xtalk:%d:%15[^:]:%n", &dci_log_fd, xtalk_fault,
                       &offset) == 2 ||
                sscanf(device, "frame-stream:%d:%n", &dci_log_fd, &offset) == 1 ||
                sscanf(device, "motion-fault:%u:%n", &motion_fail_write, &offset) ==
                    1 ||
                sscanf(device, "decode-frames:%u:%n", &decoder_size, &offset) == 1) &&
               offset > 0) {
        path = device + offset;
        transport = &frame_transport;
    } else if (sscanf(device, "stop-unexpected:%d", &unexpected_go2_status) == 1 &&
               (unexpected_go2_status == 0 || unexpected_go2_status == 1)) {
        stop_go2_status = (uint8_t)unexpected_go2_status;
    } else if (!trace_config && !trace_power && !stop_timeout && !interrupt_start &&
               !interrupt_read && !init_failure && strcmp(device, "not-ready") != 0 &&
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

uint8_t __real_vl53l8cx_init(VL53L8CX_Configuration *device);

uint8_t __wrap_vl53l8cx_init(VL53L8CX_Configuration *device)
{
    if (xtalk_fault[0]) {
        /* Initialize the real ULD default configuration, offset and Xtalk data. */
        device->platform.transport = &boot_transport;
        uint8_t status = __real_vl53l8cx_init(device);
        device->platform.transport = &frame_transport;
        device->platform.ranging_resolution = VL53L8CX_RESOLUTION_4X4;
        return status;
    }
    if (device->platform.transport == &boot_transport) {
        return __real_vl53l8cx_init(device);
    }
    if (init_failure) {
        device->platform.io_error = EREMOTEIO;
        return VL53L8CX_STATUS_ERROR;
    }
    power_mode = 0x04;
    if (power_log_fd >= 0) {
        (void)dprintf(power_log_fd, "init\n");
    }
    return VL53L8CX_STATUS_OK;
}

static void trace_setting(const char *name, uint32_t value)
{
    if (config_log_fd >= 0) {
        (void)dprintf(config_log_fd, "%s %u\n", name, (unsigned int)value);
    }
}

int __wrap_vl53l8cx_gpio_request(const vl53l8cx_gpio_line *line, bool output,
                                 bool initial_high, int *fd)
{
    if (!output || strcmp(line->chip, initial_high ? "mock-lp" : "mock-sync") != 0) {
        return EINVAL;
    }
    *fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (*fd < 0) {
        return errno;
    }
    if (initial_high) {
        lp_gpio_fd = *fd;
    } else {
        sync_gpio_fd = *fd;
    }
    return 0;
}

int __wrap_vl53l8cx_gpio_set(int fd, bool high)
{
    if (fd != sync_gpio_fd && fd != lp_gpio_fd) {
        return EBADF;
    }
    trace_setting("gpio-state", high);
    return 0;
}

int __wrap_vl53l8cx_gpio_pulse(int fd)
{
    if (fd != sync_gpio_fd) {
        return EBADF;
    }
    trace_setting("gpio-pulse", 0);
    return 0;
}

uint8_t __real_vl53l8cx_set_resolution(VL53L8CX_Configuration *device,
                                       uint8_t resolution);

uint8_t __wrap_vl53l8cx_set_resolution(VL53L8CX_Configuration *device,
                                       uint8_t resolution)
{
    trace_setting("resolution", resolution);
    device->platform.ranging_resolution = resolution;
    return xtalk_fault[0] ? __real_vl53l8cx_set_resolution(device, resolution)
                          : VL53L8CX_STATUS_OK;
}

uint8_t __real_vl53l8cx_set_ranging_mode(VL53L8CX_Configuration *device, uint8_t mode);

uint8_t __wrap_vl53l8cx_set_ranging_mode(VL53L8CX_Configuration *device, uint8_t mode)
{
    trace_setting("mode", mode);
    return xtalk_fault[0] ? __real_vl53l8cx_set_ranging_mode(device, mode)
                          : VL53L8CX_STATUS_OK;
}

uint8_t __wrap_vl53l8cx_set_ranging_frequency_hz(VL53L8CX_Configuration *device,
                                                 uint8_t frequency)
{
    (void)device;
    trace_setting("frequency", frequency);
    return VL53L8CX_STATUS_OK;
}

uint8_t __wrap_vl53l8cx_set_integration_time_ms(VL53L8CX_Configuration *device,
                                                uint32_t integration_ms)
{
    trace_setting("integration", integration_ms);
    if (integration_failure) {
        integration_failure = false;
        device->platform.io_error = EREMOTEIO;
        return VL53L8CX_STATUS_ERROR;
    }
    return VL53L8CX_STATUS_OK;
}

uint8_t __wrap_vl53l8cx_set_target_order(VL53L8CX_Configuration *device, uint8_t order)
{
    (void)device;
    trace_setting("target-order", order);
    return VL53L8CX_STATUS_OK;
}

uint8_t __wrap_vl53l8cx_set_sharpener_percent(VL53L8CX_Configuration *device,
                                              uint8_t percent)
{
    (void)device;
    trace_setting("sharpener-percent", percent);
    return VL53L8CX_STATUS_OK;
}

uint8_t __real_vl53l8cx_set_VHV_repeat_count(VL53L8CX_Configuration *device,
                                             uint32_t count);

uint8_t __wrap_vl53l8cx_set_VHV_repeat_count(VL53L8CX_Configuration *device,
                                             uint32_t count)
{
    return xtalk_fault[0] ? __real_vl53l8cx_set_VHV_repeat_count(device, count)
                          : VL53L8CX_STATUS_OK;
}

uint8_t __real_vl53l8cx_dci_replace_data(VL53L8CX_Configuration *device, uint8_t *data,
                                         uint32_t index, uint16_t data_size,
                                         uint8_t *new_data, uint16_t new_data_size,
                                         uint16_t new_data_pos);

uint8_t __wrap_vl53l8cx_dci_replace_data(VL53L8CX_Configuration *device, uint8_t *data,
                                         uint32_t index, uint16_t data_size,
                                         uint8_t *new_data, uint16_t new_data_size,
                                         uint16_t new_data_pos)
{
    if (xtalk_fault[0] || index == VL53L8CX_DCI_FW_NB_TARGET) {
        return __real_vl53l8cx_dci_replace_data(device, data, index, data_size,
                                                new_data, new_data_size, new_data_pos);
    }
    if (index == VL53L8CX_DCI_XTALK_CFG) {
        return VL53L8CX_STATUS_OK;
    }
    if (index != VL53L8CX_DCI_SHARPENER || data_size != 16 || new_data_size != 1 ||
        new_data_pos != 0xD) {
        return VL53L8CX_STATUS_INVALID_PARAM;
    }
    trace_setting("factory-sharpener", new_data[0]);
    return VL53L8CX_STATUS_OK;
}

uint8_t __real_vl53l8cx_set_external_sync_pin_enable(VL53L8CX_Configuration *device,
                                                     uint8_t enable);

uint8_t __wrap_vl53l8cx_set_external_sync_pin_enable(VL53L8CX_Configuration *device,
                                                     uint8_t enable)
{
    trace_setting("external-sync", enable);
    return xtalk_fault[0] ? __real_vl53l8cx_set_external_sync_pin_enable(device, enable)
                          : VL53L8CX_STATUS_OK;
}

uint8_t __real_vl53l8cx_start_ranging(VL53L8CX_Configuration *device);

uint8_t __wrap_vl53l8cx_start_ranging(VL53L8CX_Configuration *device)
{
    trace_setting("start", 0);
    if (start_failure) {
        device->platform.io_error = EREMOTEIO;
        return VL53L8CX_STATUS_ERROR;
    }
    if (device->platform.transport == &frame_transport) {
        if (decoder_size == 0) {
            return __real_vl53l8cx_start_ranging(device);
        }
        /* Decoder-only fixtures can include synthetic blocks of arbitrary size. */
        device->data_read_size = decoder_size;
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
    if (stop_timeout || dci_log_fd >= 0 || power_log_fd >= 0) {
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
