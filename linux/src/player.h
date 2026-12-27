/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_PLAYER_H
#define LUMIGTK_PLAYER_H

#include <stdbool.h>
#include <stdint.h>

typedef void (*player_eos_fn)(void *data);

void player_preinit(int *argc, char ***argv);
bool player_init(player_eos_fn on_eos, void *data);
void player_shutdown(void);

bool player_open(const char *path);
bool player_open_at(const char *path, int64_t start_ns, bool start_paused);
void player_toggle(void);
void player_play(void);
void player_pause(void);
void player_stop(void);

bool player_is_playing(void);
int64_t player_position(void);
int64_t player_duration(void);
void player_seek(int64_t ns);

void player_set_volume(double vol);
double player_get_volume(void);
void player_set_mute(bool mute);
bool player_is_muted(void);
void player_set_drag_mute(bool drag_mute);

void player_set_speed(double speed);
double player_get_speed(void);
void player_set_gain_linear(double gain);
void player_set_fade_factor(double factor);
void player_set_eq(bool enabled, const int bands[5]);

#endif /* LUMIGTK_PLAYER_H */
