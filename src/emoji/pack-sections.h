#pragma once

#include "emoji/tile-grid.h"
#include "session/session.h"

/* The sections of a grid for the packs of a chat that have either stickers or emoji. They stay as they were when
 * the grid opened, so nothing moves under the pointer */
typedef struct {
	Session *session;
	/* NULL for the open chat */
	const char *room_id;
	gboolean is_for_emoji;
	/* Of CrimsonPack */
	GPtrArray *packs;
} PackSections;

/* Takes the packs that the chat has now, and adds a section for each */
void add_pack_sections(PackSections *sections, GArray *added);
/* The stickers or emoji of a pack */
const GPtrArray *get_pack_images(const PackSections *sections, guint index);
/* An Emoji for each emoji of a pack, whose texts are the pack's own */
GPtrArray *make_custom_emoji(const GPtrArray *images);
void switch_pack(PackSections *sections, guint index, gboolean is_everywhere);
