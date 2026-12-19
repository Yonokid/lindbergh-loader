#pragma once
#include <stddef.h>
#include <sys/types.h>

size_t axaCardReaderWrite(const void *buf, size_t count);
ssize_t axaCardReaderRead(void *buf, size_t count);
