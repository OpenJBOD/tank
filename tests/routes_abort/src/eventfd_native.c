/*
 * native_sim links the host libc, so the HTTP server's eventfd() would return a
 * host descriptor that aliases Zephyr socket numbers and hangs the server.
 * Route the three calls to Zephyr's own eventfd.
 */
#include <zephyr/zvfs/eventfd.h>

int eventfd(unsigned int initval, int flags) { return zvfs_eventfd(initval, flags); }
int eventfd_read(int fd, zvfs_eventfd_t *value) { return zvfs_eventfd_read(fd, value); }
int eventfd_write(int fd, zvfs_eventfd_t value) { return zvfs_eventfd_write(fd, value); }
