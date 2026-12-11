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
#include "file.h"
#include "dir.h"
#include "config.h"
#include "settings.h"
#include "misc.h"
#include "podcasts.h"
#include "logf.h"
#include "strcasecmp.h"
#include "strlcpy.h"
#include "appevents.h"
#include "audio.h"
#include "pathfuncs.h"

#define PODCASTS_STATE_FILE "/.rockbox/podcasts.state"
#define MAX_PODCAST_ENTRIES 500
#define MAX_PATH_LEN 256
#define PODCAST_MIN_LISTENED_MS (15 * 1000)

struct podcast_entry
{
    char path[MAX_PATH_LEN];
    enum podcast_status status;
    unsigned long resume_elapsed;
    unsigned long resume_offset;
};

static struct podcast_entry podcast_entries[MAX_PODCAST_ENTRIES];
static int podcast_entry_count = 0;
static bool podcasts_loaded = false;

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

    for (int i = 0; i < podcast_entry_count; i++)
    {
        if (strcasecmp(podcast_entries[i].path, normalized_path) == 0)
            return i;
    }

    return -1;
}

static bool set_podcast_status(const char* path, enum podcast_status status)
{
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

        for (int i = index; i < podcast_entry_count - 1; i++)
            podcast_entries[i] = podcast_entries[i + 1];
        podcast_entry_count--;
        return true;
    }

    if (status != PODCAST_STATUS_PARTIAL && status != PODCAST_STATUS_PLAYED)
        return false;

    if (index >= 0)
    {
        if (podcast_entries[index].status == status ||
            (podcast_entries[index].status == PODCAST_STATUS_PLAYED &&
             status == PODCAST_STATUS_PARTIAL))
            return false;

        podcast_entries[index].status = status;
        if (status == PODCAST_STATUS_PLAYED)
        {
            podcast_entries[index].resume_elapsed = 0;
            podcast_entries[index].resume_offset = 0;
        }
        return true;
    }

    if (podcast_entry_count >= MAX_PODCAST_ENTRIES)
    {
        logf("Podcasts: State table full");
        return false;
    }

    strlcpy(podcast_entries[podcast_entry_count].path, normalized_path,
            MAX_PATH_LEN);
    podcast_entries[podcast_entry_count].status = status;
    podcast_entries[podcast_entry_count].resume_elapsed = 0;
    podcast_entries[podcast_entry_count].resume_offset = 0;
    podcast_entry_count++;
    return true;
}

static bool set_podcast_progress(const char *path, enum podcast_status status,
                                 unsigned long elapsed, unsigned long offset)
{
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

        index = podcast_entry_count++;
        strlcpy(podcast_entries[index].path, normalized_path, MAX_PATH_LEN);
        podcast_entries[index].status = PODCAST_STATUS_UNPLAYED;
        podcast_entries[index].resume_elapsed = 0;
        podcast_entries[index].resume_offset = 0;
    }

    struct podcast_entry *entry = &podcast_entries[index];
    enum podcast_status old_status = entry->status;
    unsigned long old_elapsed = entry->resume_elapsed;
    unsigned long old_offset = entry->resume_offset;

    if (entry->status == PODCAST_STATUS_PLAYED &&
        status != PODCAST_STATUS_PLAYED)
        return false;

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

    return old_status != entry->status ||
           old_elapsed != entry->resume_elapsed ||
           old_offset != entry->resume_offset;
}

bool podcasts_clear_resume(const char *path)
{
    int index = find_podcast_entry(path);
    if (index < 0)
        return false;

    struct podcast_entry *entry = &podcast_entries[index];
    if (entry->resume_elapsed == 0 && entry->resume_offset == 0)
        return false;

    entry->resume_elapsed = 0;
    entry->resume_offset = 0;
    podcasts_save();
    return true;
}

enum podcast_status podcasts_get_status(const char* path)
{
    if (!path)
        return PODCAST_STATUS_UNPLAYED;

    int index = find_podcast_entry(path);
    return index >= 0 ? podcast_entries[index].status :
                        PODCAST_STATUS_UNPLAYED;
}

bool podcasts_is_played(const char* path)
{
    return podcasts_get_status(path) == PODCAST_STATUS_PLAYED;
}

void podcasts_set_played(const char* path, bool played)
{
    if (set_podcast_status(path, played ? PODCAST_STATUS_PLAYED :
                           PODCAST_STATUS_UNPLAYED))
        podcasts_save();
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

static void podcasts_discard_line(int fd)
{
    char discard[32];
    int len;
    do
    {
        len = read_line(fd, discard, sizeof(discard));
    }
    while (strlen(discard) == sizeof(discard) - 1 && len > 0);
}

static bool podcasts_read_resume_fields(char *text, unsigned long *elapsed,
                                        unsigned long *offset, char **path)
{
    char *end;
    unsigned long parsed_elapsed = strtoul(text, &end, 10);
    if (end == text || *end != '\t')
        return false;

    char *offset_text = end + 1;
    unsigned long parsed_offset = strtoul(offset_text, &end, 10);
    if (end == offset_text || *end != '\t')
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

    int index = find_podcast_entry(id3->path);
    if (index >= 0 && podcast_entries[index].resume_elapsed)
    {
        id3->elapsed = podcast_entries[index].resume_elapsed;
        id3->offset = podcast_entries[index].resume_offset;
        logf("Podcasts: Resume %s at %lu", id3->path, id3->elapsed);
    }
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
    if (set_podcast_progress(id3->path, status, elapsed, offset))
    {
        podcasts_save();
        logf("Podcasts: Saved %s at %lu status %d",
             id3->path, elapsed, status);
    }
}

void podcasts_init(void)
{
    if (podcasts_loaded)
        return;
    
    int fd = open(PODCASTS_STATE_FILE, O_RDONLY);
    if (fd < 0) {
        logf("Podcasts: No state file found, starting fresh");
    } else {
        char line[MAX_PATH_LEN + 32];
        podcast_entry_count = 0;
        
        while (podcast_entry_count < MAX_PODCAST_ENTRIES) {
            int len = read_line(fd, line, sizeof(line));
            if (len <= 0)
                break;

            if (strlen(line) >= sizeof(line) - 1)
            {
                podcasts_discard_line(fd);
                logf("Podcasts: Discarded overlong state line");
                continue;
            }

            if (!line[0])
                continue;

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

            if (has_resume)
                set_podcast_progress(path, status, elapsed, offset);
            else if (status != PODCAST_STATUS_UNPLAYED)
                set_podcast_status(path, status);
        }
        
        close(fd);
        logf("Podcasts: Loaded %d entries", podcast_entry_count);
    }
    
    add_event(PLAYBACK_EVENT_TRACK_BUFFER, podcasts_track_buffer_event);
    add_event(PLAYBACK_EVENT_TRACK_FINISH, podcasts_track_finish_event);
    
    podcasts_loaded = true;
}

void podcasts_save(void)
{
    int fd = open(PODCASTS_STATE_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) {
        logf("Podcasts: Failed to open state file for writing");
        return;
    }
    
    for (int i = 0; i < podcast_entry_count; i++) {
        const struct podcast_entry *entry = &podcast_entries[i];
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
            return;
        }
    }
    
    if (close(fd) < 0) {
        logf("Podcasts: Failed to close state file");
        return;
    }
    logf("Podcasts: Saved %d entries", podcast_entry_count);
}

void podcasts_mark_folder_played(const char* folder, bool played)
{
    /* This would require directory traversal - implement if needed */
    /* For now, users can mark individual files via onplay menu */
    (void)folder;
    (void)played;
}
