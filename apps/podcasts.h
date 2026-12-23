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

#ifndef __PODCASTS_H__
#define __PODCASTS_H__

#include <stdbool.h>

enum podcast_status
{
    PODCAST_STATUS_UNPLAYED,
    PODCAST_STATUS_PARTIAL,
    PODCAST_STATUS_PLAYED
};

/* Check if a file path is within a podcast folder */
bool podcasts_is_podcast_file(const char* path);

/* Get the listening state for a podcast file */
enum podcast_status podcasts_get_status(const char* path);

/* Check if a podcast file has been marked as played */
bool podcasts_is_played(const char* path);

/* Mark a podcast file as played or unplayed */
bool podcasts_set_played(const char* path, bool played);
bool podcasts_clear_resume(const char* path);

/* Initialize the podcasts module (load state from disk) */
void podcasts_init(void);

/* Save podcasts state to disk */
bool podcasts_save(void);

#endif /* __PODCASTS_H__ */
