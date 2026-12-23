#ifndef PODCAST_TEST_FILE_H
#define PODCAST_TEST_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

#define O_RDONLY 0x0000
#define O_WRONLY 0x0001
#define O_CREAT  0x0040
#define O_TRUNC  0x0200

#define open       podcast_test_open
#define read       podcast_test_read
#define write      podcast_test_write
#define close      podcast_test_close
#define remove     podcast_test_remove
#define rename     podcast_test_rename
#define file_exists podcast_test_file_exists

int podcast_test_open(const char *path, int flags, ...);
ssize_t podcast_test_read(int fd, void *buffer, size_t count);
ssize_t podcast_test_write(int fd, const void *buffer, size_t count);
int podcast_test_close(int fd);
int podcast_test_remove(const char *path);
int podcast_test_rename(const char *old_path, const char *new_path);
bool podcast_test_file_exists(const char *path);
int read_line(int fd, char *buffer, int buffer_size);

#endif
