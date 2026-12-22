#include "file.h"

int (*file_read_gate)(int fd, uint64_t at, size_t n);
int (*file_held)(int fd, uint64_t at, size_t n);
