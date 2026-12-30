#include <adwaita.h>

#include "conversation/chat-place.h"

/* Places count from the top of the content to the top of the view, so a chat shorter than the view has places above 0.
 * There a margin pushes the content down, since a list view cannot scroll past its top */
struct ChatPlace {
	GtkWidget *view;
	GtkAdjustment *adjustment;
	AdwAnimation *slide;
	/* The place that shows the newest message, and how far the slide still is above it */
	double end, distance;
	/* How many of the last rows still have to slide in, and how high the last row was before them */
	guint arrived;
	double last_height;
};


static double measure_end(ChatPlace *place) {
	/* The view's own height and the page follow the margin a frame late, and the scroller's height does not. GTK
	 * remembers what it measured at the width that it lays out with, so another width would measure every row twice */
	GtkWidget *scroller = gtk_widget_get_parent(place->view);
	int height = gtk_widget_get_height(scroller), least;
	graphene_rect_t box;
	double padding = gtk_widget_compute_bounds(place->view, place->view, &box)
		? box.size.height - gtk_widget_get_height(place->view) : 0;
	double content = gtk_adjustment_get_upper(place->adjustment) + padding;

	gboolean overflows = gtk_adjustment_get_upper(place->adjustment) > gtk_adjustment_get_page_size(place->adjustment);

	/* A chat taller than the view needs no measuring. The list tells the view's own height for any that is shorter */
	if (overflows && content > height)
		return content - height;
	/* A list gives its rows the least height they need, while a picture would like all of its own */
	gtk_widget_measure(place->view, GTK_ORIENTATION_VERTICAL, gtk_widget_get_width(scroller), &least, NULL, NULL, NULL);
	return least - gtk_widget_get_margin_top(place->view) - height;
}


void go_to_place(ChatPlace *place, double target) {
	/* The margin over an empty list would fill the view, and not fit once the box under it grows for the next chat */
	gboolean is_empty = g_list_model_get_n_items(G_LIST_MODEL(gtk_list_view_get_model(GTK_LIST_VIEW(place->view)))) == 0;
	int margin = is_empty ? 0 : MAX(0, -target);

	gtk_widget_set_margin_top(place->view, margin);
	gtk_adjustment_set_value(place->adjustment, target + margin);
}


static void follow_slide(double distance, gpointer data) {
	ChatPlace *place = data;

	place->distance = distance;
	/* A row that just arrived would move the view at once, before it is counted in the distance */
	if (place->arrived == 0)
		place->end = measure_end(place);
	go_to_place(place, place->end - distance);
}


static void slide_in(ChatPlace *place, double distance) {
	place->arrived = 0;
	adw_timed_animation_set_value_from(ADW_TIMED_ANIMATION(place->slide), distance);
	adw_animation_play(place->slide);
	/* The animation takes its first step in the next frame */
	place->distance = distance;
	go_to_place(place, place->end - distance);
}


static double measure_last(ChatPlace *place) {
	GtkWidget *last = gtk_widget_get_last_child(place->view);

	return last ? gtk_widget_get_height(last) : 0;
}


/* How far the rows that arrived push up what is above them. The height of the whole chat does not tell, since the list
 * guesses the height of the rows far out of sight */
static double measure_growth(ChatPlace *place) {
	GtkWidget *last = gtk_widget_get_last_child(place->view), *before = last;
	graphene_rect_t lower, upper = GRAPHENE_RECT_INIT(0, 0, 0, 0);

	for (guint index = 0; before && index < place->arrived; index++)
		before = gtk_widget_get_prev_sibling(before);
	/* The first messages of a chat have none before them */
	if (!last || !gtk_widget_compute_bounds(last, place->view, &lower)
		|| (before && !gtk_widget_compute_bounds(before, place->view, &upper)))
		return 0;
	return lower.origin.y + lower.size.height - upper.origin.y - place->last_height;
}


void settle_chat_place(ChatPlace *place, gboolean is_at_bottom) {
	double end = measure_end(place), growth = place->arrived > 0 ? measure_growth(place) : 0;

	if (place->arrived == 0)
		place->last_height = measure_last(place);

	/* The list keeps the place of a user who reads further up by itself */
	if (!is_at_bottom && gtk_widget_get_margin_top(place->view) == 0) {
		place->end = end;
		return;
	}

	if (is_at_bottom && growth >= 1) {
		place->end = end;
		place->last_height = measure_last(place);
		slide_in(place, MIN(place->distance + growth, gtk_adjustment_get_page_size(place->adjustment)));
		return;
	}
	if (adw_animation_get_state(place->slide) == ADW_ANIMATION_PLAYING) {
		/* The list would answer a new place in every layout with another layout */
		if (place->arrived == 0 && end != place->end)
			follow_slide(place->distance, place);
		return;
	}
	double current = gtk_adjustment_get_value(place->adjustment) - gtk_widget_get_margin_top(place->view);
	go_to_place(place, is_at_bottom ? end : MIN(end, current));
	place->end = end;
}


void slide_to_end(ChatPlace *place, double distance) {
	place->end = measure_end(place);
	slide_in(place, distance);
}


void expect_arrival(ChatPlace *place, guint count) {
	place->arrived += count;
}


double get_slide_distance(ChatPlace *place) {
	return place->distance;
}


void stop_sliding(ChatPlace *place) {
	adw_animation_pause(place->slide);
	place->distance = 0;
	place->arrived = 0;
}


ChatPlace *create_chat_place(GtkWidget *view, GtkAdjustment *adjustment) {
	const guint SLIDE_MILLISECONDS = 250;
	ChatPlace *place = g_new0(ChatPlace, 1);

	place->view = view;
	place->adjustment = adjustment;
	place->slide = adw_timed_animation_new(view, 0, 0, SLIDE_MILLISECONDS,
		adw_callback_animation_target_new(follow_slide, place, NULL));
	adw_timed_animation_set_easing(ADW_TIMED_ANIMATION(place->slide), ADW_EASE_OUT_CUBIC);
	return place;
}


void free_chat_place(ChatPlace *place) {
	adw_animation_pause(place->slide);
	g_object_unref(place->slide);
	g_free(place);
}
