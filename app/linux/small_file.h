/*
 * Small text files, as the reference application and its root programs keep
 * them: read whole, and replaced in one step.
 */
#ifndef SMALL_FILE_H
#define SMALL_FILE_H

#include <stdbool.h>
#include <stddef.h>

#define SMALL_PATH_MAX 128U

/* A whole file as text, "" if false: errno says why, ENOENT for none. Follows
 * no link at its end, and never waits, whatever the file is: another
 * user may have made it. */
bool small_file_read(const char *path, char *text, size_t cap);

bool small_file_write_all(int fd, const char *b, size_t n);

/* A power cut leaves the old file or the new one. The path, of less than
 * SMALL_PATH_MAX characters, has a '/'. mode: as open()'s. */
bool small_file_replace(const char *path, const char *text, size_t len, unsigned int mode);

#endif /* SMALL_FILE_H */
