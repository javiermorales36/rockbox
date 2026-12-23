#ifndef PODCAST_TEST_CORE_ALLOC_H
#define PODCAST_TEST_CORE_ALLOC_H

#include <stddef.h>

int core_alloc(size_t size);
int core_free(int handle);
void *core_get_data_pinned(int handle);
void core_put_data_pinned(void *data);

#endif
