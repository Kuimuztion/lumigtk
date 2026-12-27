/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef LUMIGTK_SYNC_H
#define LUMIGTK_SYNC_H

#include <stdbool.h>
#include <stdint.h>

#define SYNC_MAX_PEERS		8

struct sync_peer {
	char		name[64];
	char		endpoint[128];
	uint16_t	port;
};

struct sync_server_info {
	bool		running;
	uint16_t	port;
	char		ip[64];
	char		pin[16];
	char		endpoint[128];
};

typedef void (*sync_pull_done_fn)(bool ok, int audio_added, int covers_added,
				  int lyrics_added, const char *message,
				  void *data);

bool sync_server_start(struct sync_server_info *out_info);
void sync_server_stop(void);
void sync_server_status(struct sync_server_info *out_info);
int sync_discover_peers(struct sync_peer *out_peers, int max_peers,
			int wait_ms);

bool sync_pull_async(const char *host_port, const char *pin,
		     sync_pull_done_fn cb, void *data);

#endif /* LUMIGTK_SYNC_H */
