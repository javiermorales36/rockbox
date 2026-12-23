/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   ( <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Podcast playback tracking module
 *
 ****************************************************************************/

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdbool.h>
#include <errno.h>
#include "file.h"
#include "dir.h"
#include "config.h"
#include "kernel.h"
#include "core_alloc.h"
#include "settings.h"
#include "misc.h"
#include "podcasts.h"
#include "logf.h"
#include "strcasecmp.h"
#include "strlcpy.h"
#include "appevents.h"
#include "audio.h"
#include "pathfuncs.h"
#ifdef HAVE_PITCHCONTROL
#include "sound.h"
#include "tdspeed.h"
#endif

#define PODCASTS_STATE_FILE "/.rockbox/podcasts.state"
#define PODCASTS_STATE_TEMP_FILE PODCASTS_STATE_FILE ".new"
#define PODCASTS_STATE_BACKUP_FILE PODCASTS_STATE_FILE ".old"
#define MAX_PODCAST_ENTRIES 500
#define MAX_PATH_LEN 256
#define PODCAST_MIN_LISTENED_MS (15 * 1000)
#define PODCAST_SPEED_PERCENT 125

struct podcast_entry
{
    char path[MAX_PATH_LEN];
    enum podcast_status status;
    unsigned long resume_elapsed;
    unsigned long resume_offset;
};

static int podcast_entries_handle = 0;
static struct mutex podcasts_mutex SHAREDBSS_ATTR;
static int podcast_entry_count = 0;
static int podcast_entry_capacity = 0;
static bool podcasts_loaded = false;
static bool podcasts_state_load_failed = false;
static bool podcast_track_active = false;
#ifdef HAVE_PITCHCONTROL
static bool podcast_speed_overridden = false;
static int32_t saved_music_speed = PITCH_SPEED_100;
#endif

static bool podcasts_normalize_path(const char *path, char *buffer,
                                    size_t buffer_size)
{
    const char *relative_path = path;
    if (!path)
        return false;

#ifdef HAVE_MULTIVOLUME
    path_strip_volume(path, &relative_path, true);
#endif
    while (*relative_path == PATH_SEPCH)
        relative_path++;

    size_t path_len = strlen(relative_path);
    if (path_len == 0 || path_len >= buffer_size)
        return false;

    memmove(buffer, relative_path, path_len + 1);
    return true;
}

/* Default podcast folders - can be extended via settings */
static const char* podcast_folders[] = {
    "Podcast",
    "Podcasts",
    NULL
};

/* Forward declaration */
static void podcasts_track_finish_event(unsigned short id, void *ev_data);
static struct podcast_entry *podcast_entries_acquire(void);
static void podcast_entries_release(struct podcast_entry *entries);

/* Check if a path starts with any of the podcast folders */
bool podcasts_is_podcast_file(const char* path)
{
    char relative_path[MAX_PATH_LEN];
    if (!podcasts_normalize_path(path, relative_path, sizeof(relative_path)))
        return false;
    
    for (int i = 0; podcast_folders[i] != NULL; i++) {
        const char* folder = podcast_folders[i];
        size_t folder_len = strlen(folder);
        
        if (strncasecmp(relative_path, folder, folder_len) == 0 &&
            (relative_path[folder_len] == '\0' ||
             relative_path[folder_len] == PATH_SEPCH))
            return true;
    }
    return false;
}

static int find_podcast_entry(const char* path)
{
    char normalized_path[MAX_PATH_LEN];
    if (!podcasts_normalize_path(path, normalized_path,
                                 sizeof(normalized_path)))
        return -1;

    struct podcast_entry *entries = podcast_entries_acquire();
    if (!entries)
        return -1;

    int index = -1;
    for (int i = 0; i < podcast_entry_count; i++)
    {
        if (strcasecmp(entries[i].path, normalized_path) == 0)
        {
            index = i;
            break;
        }
    }

    podcast_entries_release(entries);
    return index;
}

static bool reserve_podcast_entry(void)
{
    if (podcast_entry_count < podcast_entry_capacity)
        return true;

    int capacity = podcast_entry_capacity ?
                   podcast_entry_capacity * 2 : 16;
    if (capacity > MAX_PODCAST_ENTRIES)
        capacity = MAX_PODCAST_ENTRIES;

    int handle = core_alloc((size_t)capacity * sizeof(struct podcast_entry));
    if (handle <= 0)
    {
        podcasts_state_load_failed = true;
        logf("Podcasts: Failed to allocate state table");
        return false;
    }

    struct podcast_entry *entries = core_get_data_pinned(handle);
    if (!entries)
    {
        core_free(handle);
        podcasts_state_load_failed = true;
        logf("Podcasts: Failed to access state table");
        return false;
    }

    if (podcast_entry_count > 0)
    {
        if (podcast_entries_handle <= 0)
        {
            core_put_data_pinned(entries);
            core_free(handle);
            podcasts_state_load_failed = true;
            logf("Podcasts: Missing existing state table");
            return false;
        }

        struct podcast_entry *old_entries =
            core_get_data_pinned(podcast_entries_handle);
        if (!old_entries)
        {
            core_put_data_pinned(entries);
            core_free(handle);
            podcasts_state_load_failed = true;
            logf("Podcasts: Failed to access existing state table");
            return false;
        }

        memcpy(entries, old_entries,
               (size_t)podcast_entry_count * sizeof(*entries));
        core_put_data_pinned(old_entries);
    }
    core_put_data_pinned(entries);

    int old_handle = podcast_entries_handle;
    podcast_entries_handle = handle;
    podcast_entry_capacity = capacity;
    if (old_handle > 0)
        core_free(old_handle);
    return true;
}

static struct podcast_entry *podcast_entries_acquire(void)
{
    if (podcast_entries_handle <= 0)
    {
        if (podcast_entry_count > 0)
        {
            podcasts_state_load_failed = true;
            logf("Podcasts: Missing state table handle");
        }
        return NULL;
    }

    struct podcast_entry *entries =
        core_get_data_pinned(podcast_entries_handle);
    if (!entries)
    {
        podcasts_state_load_failed = true;
        logf("Podcasts: Failed to access state table");
    }
    return entries;
}

static void podcast_entries_release(struct podcast_entry *entries)
{
    if (entries)
        core_put_data_pinned(entries);
}

static bool set_podcast_status(const char* path, enum podcast_status status)
{
    if (podcasts_state_load_failed)
        return false;

    char normalized_path[MAX_PATH_LEN];
    if (!podcasts_normalize_path(path, normalized_path,
                                 sizeof(normalized_path)))
    {
        logf("Podcasts: Invalid or overlong path");
        return false;
    }

    int index = find_podcast_entry(normalized_path);
    if (status == PODCAST_STATUS_UNPLAYED)
    {
        if (index < 0)
            return false;

        struct podcast_entry *entries = podcast_entries_acquire();
        if (!entries)
            return false;
        for (int i = index; i < podcast_entry_count - 1; i++)
            entries[i] = entries[i + 1];
        podcast_entry_count--;
        podcast_entries_release(entries);
        if (podcast_entry_count == 0)
        {
            core_free(podcast_entries_handle);
            podcast_entries_handle = 0;
            podcast_entry_capacity = 0;
        }
        return true;
    }

    if (status != PODCAST_STATUS_PARTIAL && status != PODCAST_STATUS_PLAYED)
        return false;

    if (index >= 0)
    {
        struct podcast_entry *entries = podcast_entries_acquire();
        if (!entries)
            return false;

        if (entries[index].status == status ||
            (entries[index].status == PODCAST_STATUS_PLAYED &&
             status == PODCAST_STATUS_PARTIAL))
        {
            podcast_entries_release(entries);
            return false;
        }

        entries[index].status = status;
        if (status == PODCAST_STATUS_PLAYED)
        {
            entries[index].resume_elapsed = 0;
            entries[index].resume_offset = 0;
        }
        podcast_entries_release(entries);
        return true;
    }

    if (podcast_entry_count >= MAX_PODCAST_ENTRIES)
    {
        logf("Podcasts: State table full");
        return false;
    }

    if (!reserve_podcast_entry())
        return false;

    struct podcast_entry *entries = podcast_entries_acquire();
    if (!entries)
        return false;

    struct podcast_entry *entry = &entries[podcast_entry_count];
    strlcpy(entry->path, normalized_path, MAX_PATH_LEN);
    entry->status = status;
    entry->resume_elapsed = 0;
    entry->resume_offset = 0;
    podcast_entry_count++;
    podcast_entries_release(entries);
    return true;
}

static bool set_podcast_progress(const char *path, enum podcast_status status,
                                 unsigned long elapsed, unsigned long offset)
{
    if (podcasts_state_load_failed)
        return false;

    char normalized_path[MAX_PATH_LEN];
    if (!podcasts_normalize_path(path, normalized_path,
                                 sizeof(normalized_path)))
        return false;

    int index = find_podcast_entry(normalized_path);
    if (index < 0)
    {
        if (status == PODCAST_STATUS_UNPLAYED && elapsed < 3000)
            return false;
        if (podcast_entry_count >= MAX_PODCAST_ENTRIES)
        {
            logf("Podcasts: State table full");
            return false;
        }

        if (!reserve_podcast_entry())
            return false;

        index = podcast_entry_count;
        struct podcast_entry *entries = podcast_entries_acquire();
        if (!entries)
            return false;
        strlcpy(entries[index].path, normalized_path, MAX_PATH_LEN);
        entries[index].status = PODCAST_STATUS_UNPLAYED;
        entries[index].resume_elapsed = 0;
        entries[index].resume_offset = 0;
        podcast_entry_count++;
        podcast_entries_release(entries);
    }

    struct podcast_entry *entries = podcast_entries_acquire();
    if (!entries)
        return false;
    struct podcast_entry *entry = &entries[index];
    enum podcast_status old_status = entry->status;
    unsigned long old_elapsed = entry->resume_elapsed;
    unsigned long old_offset = entry->resume_offset;

    if (entry->status == PODCAST_STATUS_PLAYED &&
        status != PODCAST_STATUS_PLAYED)
    {
        podcast_entries_release(entries);
        return false;
    }

    if (status == PODCAST_STATUS_PLAYED)
    {
        entry->status = PODCAST_STATUS_PLAYED;
        entry->resume_elapsed = 0;
        entry->resume_offset = 0;
    }
    else
    {
        if (entry->status != PODCAST_STATUS_PLAYED &&
            status > entry->status)
            entry->status = status;

        if (elapsed >= 3000)
        {
            entry->resume_elapsed = elapsed;
            entry->resume_offset = offset;
        }
        else
        {
            entry->resume_elapsed = 0;
            entry->resume_offset = 0;
        }
    }

    bool changed = old_status != entry->status ||
                   old_elapsed != entry->resume_elapsed ||
                   old_offset != entry->resume_offset;
    podcast_entries_release(entries);
    return changed;
}

bool podcasts_clear_resume(const char *path)
{
    mutex_lock(&podcasts_mutex);
    if (podcasts_state_load_failed)
    {
        mutex_unlock(&podcasts_mutex);
        return false;
    }

    int index = find_podcast_entry(path);
    if (index < 0)
    {
        mutex_unlock(&podcasts_mutex);
        return false;
    }

    struct podcast_entry *entries = podcast_entries_acquire();
    if (!entries)
    {
        mutex_unlock(&podcasts_mutex);
        return false;
    }

    struct podcast_entry *entry = &entries[index];
    if (entry->resume_elapsed == 0 && entry->resume_offset == 0)
    {
        podcast_entries_release(entries);
        mutex_unlock(&podcasts_mutex);
        return false;
    }

    entry->resume_elapsed = 0;
    entry->resume_offset = 0;
    podcast_entries_release(entries);
    mutex_unlock(&podcasts_mutex);

    return podcasts_save();
}

enum podcast_status podcasts_get_status(const char* path)
{
    if (!path)
        return PODCAST_STATUS_UNPLAYED;

    mutex_lock(&podcasts_mutex);
    int index = find_podcast_entry(path);
    enum podcast_status status = PODCAST_STATUS_UNPLAYED;
    if (index >= 0)
    {
        struct podcast_entry *entries = podcast_entries_acquire();
        if (entries)
        {
            status = entries[index].status;
            podcast_entries_release(entries);
        }
    }
    mutex_unlock(&podcasts_mutex);
    return status;
}

bool podcasts_is_played(const char* path)
{
    return podcasts_get_status(path) == PODCAST_STATUS_PLAYED;
}

bool podcasts_set_played(const char* path, bool played)
{
    mutex_lock(&podcasts_mutex);
    bool changed = set_podcast_status(path, played ? PODCAST_STATUS_PLAYED :
                                      PODCAST_STATUS_UNPLAYED);
    mutex_unlock(&podcasts_mutex);

    return changed && podcasts_save();
}

static bool podcasts_write_all(int fd, const char* data, size_t length)
{
    while (length > 0)
    {
        ssize_t written = write(fd, data, length);
        if (written <= 0)
            return false;

        data += written;
        length -= written;
    }

    return true;
}

static bool podcasts_read_resume_fields(char *text, unsigned long *elapsed,
                                        unsigned long *offset, char **path)
{
    char *end;
    if (*text < '0' || *text > '9')
        return false;

    errno = 0;
    unsigned long parsed_elapsed = strtoul(text, &end, 10);
    if (end == text || errno == ERANGE || *end != '\t')
        return false;

    char *offset_text = end + 1;
    if (*offset_text < '0' || *offset_text > '9')
        return false;

    errno = 0;
    unsigned long parsed_offset = strtoul(offset_text, &end, 10);
    if (end == offset_text || errno == ERANGE || *end != '\t')
        return false;

    *elapsed = parsed_elapsed;
    *offset = parsed_offset;
    *path = end + 1;
    return **path != '\0';
}

static void podcasts_track_buffer_event(unsigned short id, void *ev_data)
{
    (void)id;
    if (!ev_data)
        return;

    struct track_event *te = (struct track_event *)ev_data;
    struct mp3entry *id3 = te->id3;
    if (!id3 || !id3->path[0] || !podcasts_is_podcast_file(id3->path) ||
        id3->elapsed || id3->offset)
        return;

    unsigned long resume_elapsed = 0;
    unsigned long resume_offset = 0;

    mutex_lock(&podcasts_mutex);
    int index = find_podcast_entry(id3->path);
    if (index >= 0)
    {
        struct podcast_entry *entries = podcast_entries_acquire();
        if (entries)
        {
            resume_elapsed = entries[index].resume_elapsed;
            resume_offset = entries[index].resume_offset;
            podcast_entries_release(entries);
        }
    }
    mutex_unlock(&podcasts_mutex);

    if (resume_elapsed)
    {
        id3->elapsed = resume_elapsed;
        id3->offset = resume_offset;
        logf("Podcasts: Resume %s at %lu", id3->path, id3->elapsed);
    }
}

static void podcasts_track_change_event(unsigned short id, void *ev_data)
{
    (void)id;
    if (!ev_data)
        return;

    struct track_event *te = (struct track_event *)ev_data;
    if (!te->id3 || !te->id3->path[0])
        return;

    bool is_podcast = podcasts_is_podcast_file(te->id3->path);
    if (is_podcast == podcast_track_active)
        return;

#ifdef HAVE_PITCHCONTROL
    if (is_podcast)
    {
        podcast_track_active = true;
        if (dsp_timestretch_available())
        {
            saved_music_speed = dsp_get_timestretch();
            if (saved_music_speed !=
                PODCAST_SPEED_PERCENT * PITCH_SPEED_PRECISION)
            {
                dsp_set_timestretch(PODCAST_SPEED_PERCENT *
                                    PITCH_SPEED_PRECISION);
                podcast_speed_overridden = true;
                /* Keep the normal speed as Rockbox's boot/resume speed. */
                global_status.resume_speed = saved_music_speed;
            }
        }
        else
        {
            podcast_speed_overridden = false;
            logf("Podcasts: Enable Timestretch to use podcast speed");
        }
    }
    else
    {
        podcast_track_active = false;
        if (podcast_speed_overridden)
        {
            dsp_set_timestretch(saved_music_speed);
            podcast_speed_overridden = false;
        }
    }
#else
    podcast_track_active = is_podcast;
#endif
}

/* Callback for track finish event to mark podcasts as played */
static void podcasts_track_finish_event(unsigned short id, void *ev_data)
{
    (void)id;
    if (!ev_data)
        return;

    struct track_event *te = (struct track_event *)ev_data;
    struct mp3entry *id3 = te->id3;
    
    if (!id3 || !id3->path[0] || !podcasts_is_podcast_file(id3->path))
        return;

    if (te->flags & TEF_REWIND)
    {
        podcasts_clear_resume(id3->path);
        return;
    }

    bool auto_skip = te->flags & TEF_AUTO_SKIP;
    enum podcast_status status;
    if (auto_skip || (id3->length > 0 &&
                      id3->elapsed >= id3->length - id3->length / 10))
        status = PODCAST_STATUS_PLAYED;
    else if (id3->elapsed >= PODCAST_MIN_LISTENED_MS)
        status = PODCAST_STATUS_PARTIAL;
    else
        status = PODCAST_STATUS_UNPLAYED;

    unsigned long elapsed = status == PODCAST_STATUS_PLAYED ? 0 : id3->elapsed;
    unsigned long offset = status == PODCAST_STATUS_PLAYED ? 0 : id3->offset;
    mutex_lock(&podcasts_mutex);
    bool changed = set_podcast_progress(id3->path, status, elapsed, offset);
    mutex_unlock(&podcasts_mutex);

    if (changed && podcasts_save())
    {
        logf("Podcasts: Saved %s at %lu status %d",
             id3->path, elapsed, status);
    }
}

void podcasts_init(void)
{
    if (podcasts_loaded)
        return;

    mutex_init(&podcasts_mutex);

    bool state_file_exists = file_exists(PODCASTS_STATE_FILE);
    int fd = open(PODCASTS_STATE_FILE, O_RDONLY);
    bool backup_used = false;
    if (fd < 0 && file_exists(PODCASTS_STATE_BACKUP_FILE))
    {
        logf("Podcasts: Loading backup state file");
        fd = open(PODCASTS_STATE_BACKUP_FILE, O_RDONLY);
        backup_used = fd >= 0;
    }

    podcast_entry_count = 0;
    if (fd < 0)
    {
        if (state_file_exists || file_exists(PODCASTS_STATE_BACKUP_FILE))
        {
            podcasts_state_load_failed = true;
            logf("Podcasts: State file unavailable; writes disabled");
        }
        else
            logf("Podcasts: No state file found, starting fresh");
    }
    else
    {
        char line[MAX_PATH_LEN + 32];
        int state_record_count = 0;

        while (state_record_count < MAX_PODCAST_ENTRIES)
        {
            int len = read_line(fd, line, sizeof(line));
            if (len < 0)
            {
                podcasts_state_load_failed = true;
                logf("Podcasts: Failed to read state file");
                break;
            }
            if (len == 0)
                break;

            if (strlen(line) >= sizeof(line) - 1)
            {
                podcasts_state_load_failed = true;
                logf("Podcasts: Overlong state line; writes disabled");
                break;
            }

            if (!line[0])
                continue;

            state_record_count++;

            enum podcast_status status = PODCAST_STATUS_PLAYED;
            char *path = line;
            bool has_resume = false;
            unsigned long elapsed = 0;
            unsigned long offset = 0;

            if (line[1] == '\t' &&
                (line[0] == 'P' || line[0] == 'D' || line[0] == 'U'))
            {
                status = line[0] == 'P' ? PODCAST_STATUS_PARTIAL :
                         line[0] == 'U' ? PODCAST_STATUS_UNPLAYED :
                                          PODCAST_STATUS_PLAYED;
                path += 2;
                has_resume = podcasts_read_resume_fields(path, &elapsed,
                                                         &offset, &path);
            }

            if (has_resume && podcasts_is_podcast_file(path))
                set_podcast_progress(path, status, elapsed, offset);
            else if (!has_resume && status != PODCAST_STATUS_UNPLAYED &&
                     podcasts_is_podcast_file(path))
                set_podcast_status(path, status);
            else if (status != PODCAST_STATUS_UNPLAYED)
            {
                logf("Podcasts: Discarded invalid state entry");
                podcasts_state_load_failed = true;
                break;
            }

            if (podcasts_state_load_failed)
                break;
        }

        if (!podcasts_state_load_failed &&
            state_record_count == MAX_PODCAST_ENTRIES)
        {
            int len = read_line(fd, line, sizeof(line));
            if (len < 0 || len > 0)
            {
                podcasts_state_load_failed = true;
                logf("Podcasts: State exceeds %d entries; writes disabled",
                     MAX_PODCAST_ENTRIES);
            }
        }

        if (close(fd) < 0)
        {
            podcasts_state_load_failed = true;
            logf("Podcasts: Failed to close state file");
        }
        if (backup_used && state_file_exists)
        {
            podcasts_state_load_failed = true;
            logf("Podcasts: Recovered backup is read-only");
        }
        logf("Podcasts: Loaded %d entries", podcast_entry_count);
    }
    
    add_event(PLAYBACK_EVENT_TRACK_BUFFER, podcasts_track_buffer_event);
    add_event(PLAYBACK_EVENT_TRACK_CHANGE, podcasts_track_change_event);
    add_event(PLAYBACK_EVENT_TRACK_FINISH, podcasts_track_finish_event);
    
    podcasts_loaded = true;
}

bool podcasts_save(void)
{
    mutex_lock(&podcasts_mutex);

    if (podcasts_state_load_failed)
    {
        logf("Podcasts: State is incomplete; refusing to overwrite it");
        mutex_unlock(&podcasts_mutex);
        return false;
    }

    int fd = open(PODCASTS_STATE_TEMP_FILE,
                  O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) {
        logf("Podcasts: Failed to open state file for writing");
        mutex_unlock(&podcasts_mutex);
        return false;
    }
    
    for (int i = 0; i < podcast_entry_count; i++) {
        struct podcast_entry current_entry;
        struct podcast_entry *entries = podcast_entries_acquire();
        if (!entries)
        {
            close(fd);
            remove(PODCASTS_STATE_TEMP_FILE);
            mutex_unlock(&podcasts_mutex);
            return false;
        }
        current_entry = entries[i];
        podcast_entries_release(entries);

        const struct podcast_entry *entry = &current_entry;
        if (entry->status == PODCAST_STATUS_UNPLAYED &&
            entry->resume_elapsed == 0)
            continue;

        char prefix[2] = {
            entry->status == PODCAST_STATUS_PARTIAL ? 'P' :
            entry->status == PODCAST_STATUS_UNPLAYED ? 'U' : 'D',
            '\t'
        };
        char resume_fields[48];
        int resume_len = 0;
        if (entry->resume_elapsed)
            resume_len = snprintf(resume_fields, sizeof(resume_fields),
                                  "%lu\t%lu\t", entry->resume_elapsed,
                                  entry->resume_offset);

        if (!podcasts_write_all(fd, prefix, sizeof(prefix)) ||
            (resume_len > 0 &&
             !podcasts_write_all(fd, resume_fields, (size_t)resume_len)) ||
            !podcasts_write_all(fd, entry->path, strlen(entry->path)) ||
            !podcasts_write_all(fd, "\n", 1))
        {
            logf("Podcasts: Failed to write state file");
            close(fd);
            remove(PODCASTS_STATE_TEMP_FILE);
            mutex_unlock(&podcasts_mutex);
            return false;
        }
    }
    
    if (close(fd) < 0) {
        logf("Podcasts: Failed to close state file");
        remove(PODCASTS_STATE_TEMP_FILE);
        mutex_unlock(&podcasts_mutex);
        return false;
    }

    bool backup_created = false;
    if (file_exists(PODCASTS_STATE_FILE))
    {
        if (file_exists(PODCASTS_STATE_BACKUP_FILE) &&
            remove(PODCASTS_STATE_BACKUP_FILE) < 0)
        {
            logf("Podcasts: Failed to remove old backup file");
            remove(PODCASTS_STATE_TEMP_FILE);
            mutex_unlock(&podcasts_mutex);
            return false;
        }

        if (rename(PODCASTS_STATE_FILE, PODCASTS_STATE_BACKUP_FILE) < 0)
        {
            logf("Podcasts: Failed to back up state file");
            remove(PODCASTS_STATE_TEMP_FILE);
            mutex_unlock(&podcasts_mutex);
            return false;
        }

        backup_created = true;
    }

    if (rename(PODCASTS_STATE_TEMP_FILE, PODCASTS_STATE_FILE) < 0)
    {
        logf("Podcasts: Failed to replace state file");
        if (backup_created &&
            rename(PODCASTS_STATE_BACKUP_FILE, PODCASTS_STATE_FILE) < 0)
            logf("Podcasts: Failed to restore backup state file");
        remove(PODCASTS_STATE_TEMP_FILE);
        mutex_unlock(&podcasts_mutex);
        return false;
    }

    if (file_exists(PODCASTS_STATE_BACKUP_FILE) &&
        remove(PODCASTS_STATE_BACKUP_FILE) < 0)
        logf("Podcasts: Failed to remove backup state file");

    logf("Podcasts: Saved %d entries", podcast_entry_count);
    mutex_unlock(&podcasts_mutex);
    return true;
}
