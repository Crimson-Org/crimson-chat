#pragma once

#include <gtk/gtk.h>

#define MESSAGE_COLORS 2

/* What the user picked for their own messages, where the colors and the words stand out from each other */
typedef struct {
	/* The color at the bottom of the chat, and the one at the top */
	GskColorStop stops[MESSAGE_COLORS];
	GdkRGBA words;
} MessageColors;

MessageColors read_message_colors(void);
