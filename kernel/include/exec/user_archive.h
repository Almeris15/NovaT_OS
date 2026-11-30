#ifndef _USER_ARCHIVE_H
#define _USER_ARCHIVE_H

/* Populate the read-only /bin memfs from the archive embedded in the kernel
 * image (built by scripts/python/mk-user-archive.py). Safe to call once after
 * VFS and memfs are initialized. */
void user_archive_init(void);

#endif
