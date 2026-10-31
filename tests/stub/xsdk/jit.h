#pragma once
#include <stddef.h>
void xsdk_jit_pool(void **base, size_t *bytes);
void xsdk_code_flush(const void *start, size_t bytes);
