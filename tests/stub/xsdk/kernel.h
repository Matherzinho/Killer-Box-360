#pragma once
#include <stdint.h>
enum { PAGE_READWRITE = 4 };
void MmSetAddressProtect(void *base, uint32_t size, uint32_t protect);
