#define _POSIX_C_SOURCE 200809L

#include "gpio.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/gpio.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

int vl53l8cx_gpio_request(const vl53l8cx_gpio_line *line, bool output,
                          bool initial_high, int *fd)
{
    if (line == NULL || line->chip == NULL || fd == NULL) {
        return EINVAL;
    }
    int chip_fd = open(line->chip, O_RDONLY | O_CLOEXEC);
    if (chip_fd < 0) {
        return errno;
    }

    struct gpio_v2_line_request request = {
        .offsets = {line->offset},
        .consumer = "vl53l8cx",
        .num_lines = 1,
    };
    if (output) {
        request.config.flags = GPIO_V2_LINE_FLAG_OUTPUT;
        request.config.num_attrs = 1;
        request.config.attrs[0] = (struct gpio_v2_line_config_attribute){
            .attr = {.id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES, .values = initial_high},
            .mask = 1,
        };
    } else {
        request.config.flags = GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_EDGE_FALLING;
    }

    int error = ioctl(chip_fd, GPIO_V2_GET_LINE_IOCTL, &request) < 0 ? errno : 0;
    (void)close(chip_fd);
    if (error != 0) {
        return error;
    }

    /* The kernel returns a close-on-exec fd. Concurrent waiters share its queue. */
    if (!output) {
        int flags = fcntl(request.fd, F_GETFL);
        if (flags < 0 || fcntl(request.fd, F_SETFL, flags | O_NONBLOCK) < 0) {
            error = errno;
            (void)close(request.fd);
            return error;
        }
    }
    *fd = request.fd;
    return 0;
}

int vl53l8cx_gpio_set(int fd, bool high)
{
    struct gpio_v2_line_values values = {.bits = high, .mask = 1};
    return ioctl(fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &values) < 0 ? errno : 0;
}

int vl53l8cx_gpio_pulse(int fd)
{
    int error = vl53l8cx_gpio_set(fd, false);
    if (error == 0) {
        error = vl53l8cx_gpio_set(fd, true);
    }
    if (error != 0) {
        return error;
    }

    struct timespec interval = {.tv_nsec = 1000000L};
    while (nanosleep(&interval, &interval) != 0) {
        if (errno != EINTR) {
            error = errno;
            break;
        }
    }
    int cleanup_error = vl53l8cx_gpio_set(fd, false);
    return error != 0 ? error : cleanup_error;
}

int vl53l8cx_gpio_wait(int fd, int timeout_ms, bool *edge)
{
    if (edge == NULL) {
        return EINVAL;
    }
    *edge = false;
    if (fd < 0) {
        return EBADF;
    }

    struct pollfd line = {.fd = fd, .events = POLLIN};
    if (poll(&line, 1, timeout_ms) < 0) {
        return errno;
    }
    if (line.revents & POLLNVAL) {
        return EBADF;
    }
    if (line.revents & (POLLERR | POLLHUP)) {
        return EIO;
    }
    if (!(line.revents & POLLIN)) {
        return 0;
    }

    struct gpio_v2_line_event event;
    ssize_t received = read(fd, &event, sizeof(event));
    if (received < 0) {
        return errno == EAGAIN ? 0 : errno;
    }
    if ((size_t)received != sizeof(event)) {
        return EIO;
    }
    *edge = event.id == GPIO_V2_LINE_EVENT_FALLING_EDGE;
    return 0;
}
