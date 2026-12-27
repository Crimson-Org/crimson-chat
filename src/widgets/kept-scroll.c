#include "widgets/kept-scroll.h"

typedef struct {
	double value;
	guint timer;
} KeptScroll;


static gboolean return_to_kept(gpointer data) {
	GtkAdjustment *scroll = data;
	KeptScroll *kept = g_object_get_data(G_OBJECT(scroll), "kept-scroll");

	kept->timer = 0;
	gtk_adjustment_set_value(scroll, kept->value);
	return G_SOURCE_REMOVE;
}


/* The view does not hear a value while it lays its content out, so it is told right after */
static void follow_size(GtkAdjustment *scroll, KeptScroll *kept) {
	if (!kept->timer && gtk_adjustment_get_value(scroll) < kept->value)
		kept->timer = g_idle_add_full(G_PRIORITY_HIGH_IDLE, return_to_kept, scroll, NULL);
}


/* Content that is too short shows its end, and any other place is one the user scrolled to */
static void follow_value(GtkAdjustment *scroll, KeptScroll *kept) {
	double value = gtk_adjustment_get_value(scroll);
	double end = gtk_adjustment_get_upper(scroll) - gtk_adjustment_get_page_size(scroll);

	if (value < MIN(kept->value, end) || value > kept->value)
		kept->value = value;
}


static void free_kept(gpointer data) {
	KeptScroll *kept = data;

	g_clear_handle_id(&kept->timer, g_source_remove);
	g_free(kept);
}


void keep_scroll(GtkAdjustment *scroll, double value) {
	KeptScroll *kept = g_object_get_data(G_OBJECT(scroll), "kept-scroll");

	if (!kept) {
		kept = g_new0(KeptScroll, 1);
		g_object_set_data_full(G_OBJECT(scroll), "kept-scroll", kept, free_kept);
		g_signal_connect(scroll, "changed", G_CALLBACK(follow_size), kept);
		g_signal_connect(scroll, "value-changed", G_CALLBACK(follow_value), kept);
	}
	kept->value = value;
	gtk_adjustment_set_value(scroll, value);
}
