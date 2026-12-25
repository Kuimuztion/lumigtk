/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_LYRICS_H
#define LUMIGTK_LYRICS_H

#include <stdbool.h>
#include <stdint.h>

struct lyric_line {
	int64_t	time_ms;
	char	*text;
};

struct lyrics_doc {
	struct lyric_line	*lines;
	int			count;
	int			cap;
};

typedef void (*lyrics_fetch_done_fn)(bool ok, const char *track_fname,
				     const char *message, void *data);

void lyrics_free(struct lyrics_doc *doc);
bool lyrics_load(const char *audio_path, const char *track_fname,
		 struct lyrics_doc *out);
int lyrics_active_index(const struct lyrics_doc *doc, int64_t pos_ms);

bool lyrics_import_lrc(const char *track_fname, const char *src_lrc_path);
bool lyrics_clear(const char *track_fname);
void lyrics_on_rename(const char *old_fname, const char *new_fname);
void lyrics_on_delete(const char *track_fname);

bool lyrics_set_source(const char *track_fname, const char *source_url);
char *lyrics_get_source(const char *track_fname);

bool lyrics_convert_srt_to_lrc(const char *srt_path, const char *track_fname);
bool lyrics_convert_srt_to_lrc_ex(const char *srt_path, const char *track_fname,
				  bool overwrite);
bool lyrics_convert_bili_json_to_lrc(const char *json_text,
				     const char *track_fname, bool overwrite);
bool lyrics_fetch_online_async(const char *track_fname, const char *title,
			       lyrics_fetch_done_fn done, void *data);

#endif /* LUMIGTK_LYRICS_H */
