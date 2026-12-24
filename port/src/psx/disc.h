#ifndef DISC_H
#define DISC_H

/* Where the player's disc image is, for the game and for the launcher. */

#define DISC_FOLDER "disk" /* next to the programs: any .cue and .bin in it will do */
#define DISC_MISSING "Game data not found. Move your copy of Rogue Trip to the disk folder, " \
                     "or set it to a specific path on your machine through the launcher."

/* Finds the disc image: `setting` is a .cue, a .bin or a folder (disc= in
 * roguetrip.ini), from `base` if it is relative. When there is nothing there, the
 * disk folder in `base`. Gives the .cue if there is one, else the .bin. 0 if none. */
int disc_find(const char *base, const char *setting, char *out, int size);
/* Only what `setting` says. */
int disc_find_at(const char *base, const char *setting, char *out, int size);
/* The file that a FILE line of a .cue means, which may have been renamed since. */
int disc_cue_file(const char *cue, const char *name, char *out, int size);
/* Makes the disk folder if it is not there. */
void disc_make_folder(const char *base);

#endif
