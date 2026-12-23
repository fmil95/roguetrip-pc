#ifndef UPDATE_H
#define UPDATE_H

/* The launcher's updates: the newest release on GitHub, its .zip put over the
 * program's files. Both functions return at once and tell the window how it
 * goes with WM_UPDATE: wp is one of these, lp the percentage of UPDATE_PROGRESS. */
#define WM_UPDATE (WM_APP + 1)
enum
{
    UPDATE_CURRENT, /* nothing newer is there */
    UPDATE_FOUND,
    UPDATE_PROGRESS,
    UPDATE_DONE, /* the new files are in place: start the new launcher */
    UPDATE_FAILED
};

void update_check(HWND hwnd);
/* After UPDATE_FOUND. dir is the program's folder, with a \ at its end. */
void update_install(HWND hwnd, const char *dir);
/* Deletes what the last update left: the old launcher.exe could not while it ran. */
void update_clean(const char *dir);
const char *update_version(void); /* what UPDATE_FOUND found */
const char *update_error(void);   /* why UPDATE_FAILED */

#endif
