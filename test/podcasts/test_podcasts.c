#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool test_fail_allocation;

#define __SETTINGS_H__
#define _APPEVENTS_H
#define MISC_H

#define PLAYBACK_EVENT_TRACK_BUFFER 1
#define PLAYBACK_EVENT_TRACK_FINISH 2
#define PLAYBACK_EVENT_TRACK_CHANGE 3
#define TEF_AUTO_SKIP 0x2
#define TEF_REWIND 0x4

struct mp3entry
{
    char path[260];
    unsigned long elapsed;
    unsigned long offset;
    unsigned long length;
};

struct track_event
{
    unsigned int flags;
    struct mp3entry *id3;
};

bool add_event(unsigned short id,
               void (*handler)(unsigned short id, void *event_data));

#include "../../apps/podcasts.c"

#define TEST_FILE_CAPACITY 65536
#define TEST_FD_CAPACITY 8
#define TEST_CORE_ALLOCATION_CAPACITY 8

struct test_file
{
    char data[TEST_FILE_CAPACITY];
    size_t size;
    bool exists;
};

struct test_descriptor
{
    int file_index;
    size_t position;
    bool open;
    bool writable;
};

static struct test_file test_files[3];
static struct test_descriptor test_descriptors[TEST_FD_CAPACITY];
static int test_fail_write_after = -1;
static int test_written_bytes;
static int test_fail_rename_mask;
static int test_rename_count;
static void *test_core_allocations[TEST_CORE_ALLOCATION_CAPACITY];

int core_alloc(size_t size)
{
    if (test_fail_allocation)
        return -1;

    for (int i = 0; i < TEST_CORE_ALLOCATION_CAPACITY; i++)
    {
        if (test_core_allocations[i])
            continue;

        test_core_allocations[i] = malloc(size);
        return test_core_allocations[i] ? i + 1 : -1;
    }

    return -1;
}

void *core_get_data_pinned(int handle)
{
    if (handle <= 0 || handle > TEST_CORE_ALLOCATION_CAPACITY)
        return NULL;
    return test_core_allocations[handle - 1];
}

void core_put_data_pinned(void *data)
{
    (void)data;
}

int core_free(int handle)
{
    if (handle <= 0 || handle > TEST_CORE_ALLOCATION_CAPACITY)
        return -1;

    free(test_core_allocations[handle - 1]);
    test_core_allocations[handle - 1] = NULL;
    return 0;
}

static int test_file_index(const char *path)
{
    if (strcmp(path, PODCASTS_STATE_FILE) == 0)
        return 0;
    if (strcmp(path, PODCASTS_STATE_TEMP_FILE) == 0)
        return 1;
    if (strcmp(path, PODCASTS_STATE_BACKUP_FILE) == 0)
        return 2;
    return -1;
}

static void test_set_file(const char *path, const char *contents)
{
    int index = test_file_index(path);
    assert(index >= 0);
    size_t length = strlen(contents);
    assert(length < sizeof(test_files[index].data));
    memcpy(test_files[index].data, contents, length);
    test_files[index].size = length;
    test_files[index].exists = true;
}

static void test_restart(void)
{
    memset(test_descriptors, 0, sizeof(test_descriptors));
    if (podcast_entries_handle > 0)
        core_free(podcast_entries_handle);
    memset(test_core_allocations, 0, sizeof(test_core_allocations));
    podcast_entries_handle = 0;
    podcast_entry_count = 0;
    podcast_entry_capacity = 0;
    podcasts_loaded = false;
    podcasts_state_load_failed = false;
    podcast_track_active = false;
    test_fail_allocation = false;
    test_fail_write_after = -1;
    test_written_bytes = 0;
    test_fail_rename_mask = 0;
    test_rename_count = 0;
}

static void test_reset(void)
{
    memset(test_files, 0, sizeof(test_files));
    test_restart();
}

int podcast_test_open(const char *path, int flags, ...)
{
    int file_index = test_file_index(path);
    if (file_index < 0)
        return -1;

    bool writable = (flags & O_WRONLY) != 0;
    if (!writable && !test_files[file_index].exists)
        return -1;

    if (writable)
    {
        if (!test_files[file_index].exists && !(flags & O_CREAT))
            return -1;
        test_files[file_index].exists = true;
        if (flags & O_TRUNC)
            test_files[file_index].size = 0;
    }

    for (int fd = 3; fd < TEST_FD_CAPACITY; fd++)
    {
        if (test_descriptors[fd].open)
            continue;

        test_descriptors[fd].file_index = file_index;
        test_descriptors[fd].position = 0;
        test_descriptors[fd].open = true;
        test_descriptors[fd].writable = writable;
        return fd;
    }

    return -1;
}

ssize_t podcast_test_read(int fd, void *buffer, size_t count)
{
    assert(fd >= 3 && fd < TEST_FD_CAPACITY);
    struct test_descriptor *descriptor = &test_descriptors[fd];
    assert(descriptor->open && !descriptor->writable);

    struct test_file *file = &test_files[descriptor->file_index];
    size_t remaining = file->size - descriptor->position;
    if (count > remaining)
        count = remaining;
    memcpy(buffer, file->data + descriptor->position, count);
    descriptor->position += count;
    return (ssize_t)count;
}

ssize_t podcast_test_write(int fd, const void *buffer, size_t count)
{
    assert(fd >= 3 && fd < TEST_FD_CAPACITY);
    struct test_descriptor *descriptor = &test_descriptors[fd];
    assert(descriptor->open && descriptor->writable);

    if (test_fail_write_after >= 0)
    {
        int remaining = test_fail_write_after - test_written_bytes;
        if (remaining <= 0)
            return -1;
        if (count > (size_t)remaining)
            count = (size_t)remaining;
    }

    struct test_file *file = &test_files[descriptor->file_index];
    assert(descriptor->position + count <= sizeof(file->data));
    memcpy(file->data + descriptor->position, buffer, count);
    descriptor->position += count;
    if (file->size < descriptor->position)
        file->size = descriptor->position;
    test_written_bytes += (int)count;
    return (ssize_t)count;
}

int podcast_test_close(int fd)
{
    assert(fd >= 3 && fd < TEST_FD_CAPACITY);
    assert(test_descriptors[fd].open);
    test_descriptors[fd].open = false;
    return 0;
}

int podcast_test_remove(const char *path)
{
    int file_index = test_file_index(path);
    if (file_index < 0 || !test_files[file_index].exists)
        return -1;

    test_files[file_index].exists = false;
    test_files[file_index].size = 0;
    return 0;
}

int podcast_test_rename(const char *old_path, const char *new_path)
{
    test_rename_count++;
    if (test_fail_rename_mask & (1 << test_rename_count))
        return -1;

    int old_index = test_file_index(old_path);
    int new_index = test_file_index(new_path);
    if (old_index < 0 || new_index < 0 ||
        !test_files[old_index].exists || test_files[new_index].exists)
        return -1;

    test_files[new_index] = test_files[old_index];
    memset(&test_files[old_index], 0, sizeof(test_files[old_index]));
    return 0;
}

bool podcast_test_file_exists(const char *path)
{
    int file_index = test_file_index(path);
    return file_index >= 0 && test_files[file_index].exists;
}

int read_line(int fd, char *buffer, int buffer_size)
{
    assert(fd >= 3 && fd < TEST_FD_CAPACITY);
    assert(buffer_size > 0);
    struct test_descriptor *descriptor = &test_descriptors[fd];
    assert(descriptor->open && !descriptor->writable);

    struct test_file *file = &test_files[descriptor->file_index];
    int length = 0;
    while (descriptor->position < file->size && length < buffer_size - 1)
    {
        char c = file->data[descriptor->position++];
        if (c == '\n')
            break;
        buffer[length++] = c;
    }
    buffer[length] = '\0';
    return length;
}

size_t strlcpy(char *destination, const char *source, size_t size)
{
    size_t length = strlen(source);
    if (size > 0)
    {
        size_t copied = length < size - 1 ? length : size - 1;
        memcpy(destination, source, copied);
        destination[copied] = '\0';
    }
    return length;
}

bool add_event(unsigned short id,
               void (*handler)(unsigned short id, void *event_data))
{
    (void)id;
    (void)handler;
    return true;
}

static void test_paths(void)
{
    assert(podcasts_is_podcast_file("/Podcast/episode.mp3"));
    assert(podcasts_is_podcast_file("podcasts/episode.mp3"));
    assert(!podcasts_is_podcast_file("/Music/Podcasts/episode.mp3"));
    assert(!podcasts_is_podcast_file("/PodcastsArchive/episode.mp3"));
}

static void test_resume_round_trip(void)
{
    test_reset();
    test_set_file(PODCASTS_STATE_FILE,
                  "P\t45000\t1234\tPodcasts/episode.mp3\n");
    podcasts_init();
    assert(podcasts_get_status("Podcasts/episode.mp3") ==
           PODCAST_STATUS_PARTIAL);

    struct mp3entry track = { 0 };
    strlcpy(track.path, "/Podcasts/episode.mp3", sizeof(track.path));
    struct track_event event = { .id3 = &track };
    podcasts_track_buffer_event(0, &event);
    assert(track.elapsed == 45000);
    assert(track.offset == 1234);

    track.elapsed = 20000;
    track.offset = 5678;
    track.length = 100000;
    podcasts_track_finish_event(0, &event);
    assert(podcasts_get_status(track.path) == PODCAST_STATUS_PARTIAL);
    assert(test_files[0].exists);
    assert(strstr(test_files[0].data,
                  "P\t20000\t5678\tPodcasts/episode.mp3\n") != NULL);

    test_restart();
    podcasts_init();
    struct mp3entry resumed_track = { 0 };
    strlcpy(resumed_track.path, "/Podcasts/episode.mp3",
            sizeof(resumed_track.path));
    struct track_event resumed_event = { .id3 = &resumed_track };
    podcasts_track_buffer_event(0, &resumed_event);
    assert(resumed_track.elapsed == 20000);
    assert(resumed_track.offset == 5678);
}

static void test_status_thresholds(void)
{
    test_reset();
    podcasts_init();
    struct mp3entry track = { .elapsed = 14999, .length = 60000 };
    strlcpy(track.path, "Podcast/short.mp3", sizeof(track.path));
    struct track_event event = { .id3 = &track };
    podcasts_track_finish_event(0, &event);
    assert(podcasts_get_status(track.path) == PODCAST_STATUS_UNPLAYED);

    test_reset();
    podcasts_init();
    track.elapsed = 15000;
    track.length = 60000;
    podcasts_track_finish_event(0, &event);
    assert(podcasts_get_status(track.path) == PODCAST_STATUS_PARTIAL);

    test_reset();
    podcasts_init();
    track.elapsed = 54000;
    track.length = 60000;
    podcasts_track_finish_event(0, &event);
    assert(podcasts_get_status(track.path) == PODCAST_STATUS_PLAYED);

    test_reset();
    podcasts_init();
    track.elapsed = 1000;
    track.length = 60000;
    event.flags = TEF_AUTO_SKIP;
    podcasts_track_finish_event(0, &event);
    assert(podcasts_get_status(track.path) == PODCAST_STATUS_PLAYED);
}

static void test_invalid_resume_records_are_preserved(void)
{
    const char *invalid_state =
        "P\t-1\t0\tPodcasts/negative.mp3\n"
        "P\t999999999999999999999999\t0\tPodcasts/overflow.mp3\n";
    test_reset();
    test_set_file(PODCASTS_STATE_FILE, invalid_state);
    podcasts_init();
    assert(podcast_entry_count == 0);
    assert(podcasts_state_load_failed);
    assert(podcasts_get_status("Podcasts/negative.mp3") ==
           PODCAST_STATUS_UNPLAYED);
    assert(podcasts_get_status("Podcasts/overflow.mp3") ==
           PODCAST_STATUS_UNPLAYED);
    assert(!podcasts_save());
    assert(test_files[0].size == strlen(invalid_state));
    assert(memcmp(test_files[0].data, invalid_state,
                  strlen(invalid_state)) == 0);
}

static void test_lazy_table_allocation_and_release(void)
{
    test_reset();
    podcasts_init();
    assert(podcast_entries_handle == 0);
    assert(podcast_entry_capacity == 0);
    assert(podcasts_get_status("Podcast/new.mp3") ==
           PODCAST_STATUS_UNPLAYED);
    assert(podcast_entries_handle == 0);

    assert(podcasts_set_played("Podcast/new.mp3", true));
    assert(podcast_entries_handle > 0);
    assert(podcast_entry_capacity >= 1);
    assert(podcasts_set_played("Podcast/new.mp3", false));
    assert(podcast_entry_count == 0);
    assert(podcast_entries_handle == 0);
    assert(podcast_entry_capacity == 0);
}

static void test_allocation_failure_preserves_state(void)
{
    const char *old_state = "D\tPodcasts/keep.mp3\n";
    test_reset();
    test_set_file(PODCASTS_STATE_FILE, old_state);
    test_fail_allocation = true;
    podcasts_init();
    test_fail_allocation = false;

    assert(podcasts_state_load_failed);
    assert(podcast_entry_count == 0);
    assert(!podcasts_set_played("Podcasts/new.mp3", true));
    assert(!podcasts_save());
    assert(test_files[0].size == strlen(old_state));
    assert(memcmp(test_files[0].data, old_state, strlen(old_state)) == 0);
    assert(!test_files[1].exists);
}

static size_t build_test_state(char *state, int entry_count)
{
    size_t used = 0;
    for (int i = 0; i < entry_count; i++)
    {
        int length = snprintf(state + used, TEST_FILE_CAPACITY - used,
                              "D\tPodcasts/episode%03d.mp3\n", i);
        assert(length > 0 && (size_t)length < TEST_FILE_CAPACITY - used);
        used += (size_t)length;
    }
    return used;
}

static void test_exact_entry_limit_is_accepted(void)
{
    char state[TEST_FILE_CAPACITY];
    size_t used = build_test_state(state, MAX_PODCAST_ENTRIES);
    assert(used > 0);

    test_reset();
    test_set_file(PODCASTS_STATE_FILE, state);
    podcasts_init();
    assert(podcast_entry_count == MAX_PODCAST_ENTRIES);
    assert(!podcasts_state_load_failed);
    assert(podcasts_save());
}

static void test_entry_limit_preserves_state(void)
{
    char state[TEST_FILE_CAPACITY];
    size_t used = build_test_state(state, MAX_PODCAST_ENTRIES + 1);

    test_reset();
    test_set_file(PODCASTS_STATE_FILE, state);
    podcasts_init();
    assert(podcast_entry_count == MAX_PODCAST_ENTRIES);
    assert(podcasts_state_load_failed);
    assert(!podcasts_save());
    assert(test_files[0].size == used);
    assert(memcmp(test_files[0].data, state, used) == 0);
    assert(!test_files[1].exists);
}

static void test_backup_recovery(void)
{
    test_reset();
    test_set_file(PODCASTS_STATE_BACKUP_FILE,
                  "D\tPodcasts/recovered.mp3\n");
    podcasts_init();
    assert(podcasts_get_status("Podcasts/recovered.mp3") ==
           PODCAST_STATUS_PLAYED);

    assert(podcasts_save());
    assert(test_files[0].exists);
    assert(!test_files[2].exists);
}

static void test_failed_save_preserves_previous_state(void)
{
    const char *old_state = "D\tPodcasts/previous.mp3\n";
    test_reset();
    test_set_file(PODCASTS_STATE_FILE, old_state);
    podcasts_init();

    test_fail_write_after = 4;
    assert(!podcasts_set_played("Podcasts/new.mp3", true));
    assert(test_files[0].exists);
    assert(test_files[0].size == strlen(old_state));
    assert(memcmp(test_files[0].data, old_state, strlen(old_state)) == 0);
}

static void test_failed_replace_restores_previous_state(void)
{
    const char *old_state = "D\tPodcasts/previous.mp3\n";
    test_reset();
    test_set_file(PODCASTS_STATE_FILE, old_state);
    podcasts_init();

    test_fail_rename_mask = 1 << 2;
    assert(!podcasts_set_played("Podcasts/new.mp3", true));
    assert(test_files[0].exists);
    assert(test_files[0].size == strlen(old_state));
    assert(memcmp(test_files[0].data, old_state, strlen(old_state)) == 0);
    assert(!test_files[1].exists);
    assert(!test_files[2].exists);
}

static void test_failed_restore_leaves_recoverable_backup(void)
{
    const char *old_state = "D\tPodcasts/previous.mp3\n";
    test_reset();
    test_set_file(PODCASTS_STATE_FILE, old_state);
    podcasts_init();

    test_fail_rename_mask = (1 << 2) | (1 << 3);
    assert(!podcasts_set_played("Podcasts/new.mp3", true));
    assert(!test_files[0].exists);
    assert(test_files[2].exists);
    assert(test_files[2].size == strlen(old_state));
    assert(memcmp(test_files[2].data, old_state, strlen(old_state)) == 0);
    assert(!test_files[1].exists);

    test_restart();
    podcasts_init();
    assert(podcasts_get_status("Podcasts/previous.mp3") ==
           PODCAST_STATUS_PLAYED);
    assert(!podcasts_state_load_failed);
}

int main(void)
{
    test_paths();
    test_resume_round_trip();
    test_status_thresholds();
    test_invalid_resume_records_are_preserved();
    test_lazy_table_allocation_and_release();
    test_allocation_failure_preserves_state();
    test_exact_entry_limit_is_accepted();
    test_entry_limit_preserves_state();
    test_backup_recovery();
    test_failed_save_preserves_previous_state();
    test_failed_replace_restores_previous_state();
    test_failed_restore_leaves_recoverable_backup();
    puts("Podcast tests passed");
    return 0;
}
