/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_IMPORTER_H
#define LUMIGTK_IMPORTER_H

#include <stdbool.h>

typedef void (*import_progress_fn)(double fraction, const char *text,
				   void *data);
typedef void (*import_done_fn)(bool ok, const char *message,
			       const char *audio_path, void *data);
typedef void (*ytdl_update_done_fn)(bool ok, const char *message, void *data);

char *importer_extract_url(const char *text);
char **importer_extract_all_urls(const char *text, int *out_count);
char **importer_expand_playlist(const char *url, int *out_count);
void importer_free_urls(char **urls, int count);

void importer_start(const char *url, import_progress_fn progress,
		    import_done_fn done, void *data);
void importer_start_ex(const char *url, double start_sec, double end_sec,
		       import_progress_fn progress, import_done_fn done,
		       void *data);
void importer_cancel(void);
bool importer_update_ytdl(ytdl_update_done_fn done, void *data);

#endif /* LUMIGTK_IMPORTER_H */
