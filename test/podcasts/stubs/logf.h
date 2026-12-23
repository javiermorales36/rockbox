#ifndef PODCAST_TEST_LOGF_H
#define PODCAST_TEST_LOGF_H

static inline void podcast_test_logf(const char *format, ...)
{
    (void)format;
}

#define logf(...) podcast_test_logf(__VA_ARGS__)

#endif
