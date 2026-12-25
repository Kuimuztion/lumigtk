/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_AUDIO_OPT_H
#define LUMIGTK_AUDIO_OPT_H

#include <stdbool.h>
#include <stdint.h>

#define AUDIO_OPT_VERSION	1

struct opt_progress_ev {
	int		done;
	int		total;
	double		fraction;
	uint64_t	bytes_saved;
	char		*old_fname;
	char		*new_fname;
	char		*text;
};

struct opt_done_ev {
	int		optimized;
	int		skipped_busy;
	int		failed;
	uint64_t	bytes_saved;
};

typedef void (*opt_progress_fn)(const struct opt_progress_ev *ev, void *data);
typedef void (*opt_done_fn)(const struct opt_done_ev *ev, void *data);

void audio_opt_set_bitrate(int kbps);
int audio_opt_get_bitrate(void);
bool audio_opt_remux_m4a(const char *src_path, const char *dst_path,
			 char **err_out);
bool audio_opt_encode_m4a(const char *src_path, const char *dst_path,
			  double start_sec, double end_sec, char **err_out);
void audio_opt_mark_current(const char *audio_path);
void audio_opt_rename_record(const char *old_fname, const char *new_fname);
void audio_opt_remove_record(const char *fname);
void audio_opt_set_playing(const char *playing_path);
bool audio_opt_start_library(opt_progress_fn on_prog, opt_done_fn on_done,
			     void *data);
bool audio_opt_is_running(void);
void audio_opt_request_stop(void);

#endif /* LUMIGTK_AUDIO_OPT_H */
