#pragma once

#include "session/sticker.h"

/* A pack of stickers and custom emoji that the open chat offers */
#define CRIMSON_TYPE_PACK (crimson_pack_get_type())
G_DECLARE_FINAL_TYPE(CrimsonPack, crimson_pack, CRIMSON, PACK, GObject)

struct _CrimsonPack {
	GObject parent_instance;
	/* What the engine knows it by */
	char *room, *key;
	char *name;
	/* The request of its picture */
	char *icon;
	/* The user has it in every chat, and not only where it belongs */
	gboolean is_everywhere;
	/* My Emoji, which the user fills one by one, and which is always there */
	gboolean is_own;
	/* Of CrimsonSticker. The code of an emoji is the text that stands for it in a message */
	GPtrArray *stickers, *emoji;
};

/* Reads the a{sv} the engine sends for a pack */
CrimsonPack *crimson_pack_new(GVariant *fields);
