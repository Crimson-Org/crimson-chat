#pragma once

#include <glib-object.h>

/* A sticker of the user's own */
#define CRIMSON_TYPE_STICKER (crimson_sticker_get_type())
G_DECLARE_FINAL_TYPE(CrimsonSticker, crimson_sticker, CRIMSON, STICKER, GObject)

struct _CrimsonSticker {
	GObject parent_instance;
	/* What the engine knows it by */
	char *code;
	char *name;
	/* The request of its picture, or empty while the file is read */
	char *picture;
	/* The request of the same picture in full size */
	char *whole;
	/* Still on its way to the server, so it cannot be sent yet */
	gboolean is_adding;
};

/* Reads the a{sv} the engine sends for a sticker */
CrimsonSticker *crimson_sticker_new(GVariant *fields);
