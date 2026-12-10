#ifndef VL53L8CX_LINUX_PLATFORM_H
#define VL53L8CX_LINUX_PLATFORM_H

#include <stdint.h>

#define VL53L8CX_NB_TARGET_PER_ZONE 1U
/* Keep the enabled result fields in sync with valid_ranging_frame(). */
#define VL53L8CX_DISABLE_AMBIENT_PER_SPAD
#define VL53L8CX_DISABLE_NB_SPADS_ENABLED
#define VL53L8CX_DISABLE_SIGNAL_PER_SPAD
#define VL53L8CX_DISABLE_RANGE_SIGMA_MM
#define VL53L8CX_DISABLE_REFLECTANCE_PERCENT
#define VL53L8CX_DISABLE_MOTION_INDICATOR

typedef struct vl53l8cx_platform VL53L8CX_Platform;

/* Return zero on success or a positive errno on failure. */
typedef struct {
    int (*read)(VL53L8CX_Platform *platform, uint16_t reg, uint8_t *data,
                uint32_t size);
    int (*write)(VL53L8CX_Platform *platform, uint16_t reg, const uint8_t *data,
                 uint32_t size);
} vl53l8cx_transport_ops;

struct vl53l8cx_platform {
    const vl53l8cx_transport_ops *transport;
    int fd;
    /* Preserve the first POSIX error across a ULD call and its cleanup. */
    int io_error;
    /* The ULD stores the I2C address shifted left by one bit. */
    uint16_t address;
    /* Nonzero while the ULD is reading a complete ranging frame. */
    uint8_t frame_zones;
};

int vl53l8cx_i2c_open(VL53L8CX_Platform *platform, const char *device,
                      uint8_t address7);
int vl53l8cx_platform_close(VL53L8CX_Platform *platform);

uint8_t VL53L8CX_RdByte(VL53L8CX_Platform *platform, uint16_t reg, uint8_t *value);
uint8_t VL53L8CX_WrByte(VL53L8CX_Platform *platform, uint16_t reg, uint8_t value);
uint8_t VL53L8CX_RdMulti(VL53L8CX_Platform *platform, uint16_t reg, uint8_t *data,
                         uint32_t size);
uint8_t VL53L8CX_WrMulti(VL53L8CX_Platform *platform, uint16_t reg, uint8_t *data,
                         uint32_t size);
uint8_t VL53L8CX_WaitMs(VL53L8CX_Platform *platform, uint32_t milliseconds);
void VL53L8CX_SwapBuffer(uint8_t *buffer, uint16_t size);

#endif
