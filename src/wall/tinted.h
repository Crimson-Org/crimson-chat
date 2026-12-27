#pragma once

#include <gtk/gtk.h>

/* A frame around one widget that is a window onto the colors of the user's own messages. These run over the whole wall
 * it is on and stand still while the frame scrolls over them */
#define CRIMSON_TYPE_TINTED (crimson_tinted_get_type())
G_DECLARE_FINAL_TYPE(CrimsonTinted, crimson_tinted, CRIMSON, TINTED, GtkWidget)

typedef enum {
	/* Behind the widget, up to the corners that the style gives the frame */
	TINT_BEHIND,
	/* In the shape of the widget itself */
	TINT_IN_SHAPE,
} TintPlace;

GtkWidget *create_tinted(GtkWidget *child, TintPlace place);
/* Meanwhile the frame has the CSS class "tinted" */
void show_tint(CrimsonTinted *tinted, gboolean is_shown);
/* Shows the colors that the user picked now */
void redraw_tints(void);
