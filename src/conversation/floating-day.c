#include "conversation/day-button.h"
#include "conversation/floating-day.h"
#include "conversation/message-row.h"

/* The height of a line across the chat, such as that of a day, and a little more */
#define LINE_REACH 50.0

typedef struct {
	GtkWidget *view, *revealer, *button;
	/* Runs while the user scrolls, and a moment longer */
	guint scrolling;
} FloatingDay;


void hide_floating_day(GtkWidget *widget) {
	FloatingDay *day = g_object_get_data(G_OBJECT(widget), "floating-day");

	g_clear_handle_id(&day->scrolling, g_source_remove);
	gtk_revealer_set_reveal_child(GTK_REVEALER(day->revealer), FALSE);
}


static gboolean has_open_calendar(FloatingDay *day) {
	return GTK_IS_POPOVER(gtk_widget_get_last_child(day->button));
}


/* It stays for as long as the user is about to click it, or has its calendar open */
static void leave(gpointer data) {
	FloatingDay *day = data;

	day->scrolling = 0;
	if (has_open_calendar(day) || gtk_widget_get_state_flags(day->button) & GTK_STATE_FLAG_PRELIGHT)
		expect_floating_day(day->revealer);
	else
		hide_floating_day(day->revealer);
}


void expect_floating_day(GtkWidget *widget) {
	const guint SHOWN_MILLISECONDS = 1500;
	FloatingDay *day = g_object_get_data(G_OBJECT(widget), "floating-day");

	g_clear_handle_id(&day->scrolling, g_source_remove);
	day->scrolling = g_timeout_add_once(SHOWN_MILLISECONDS, leave, day);
}


static gboolean has_day_line(FloatingDay *day) {
	CrimsonMessage *highest = find_message_at(day->view, 1), *next = find_message_at(day->view, LINE_REACH);

	return (highest && highest->kind == MESSAGE_DAY) || (next && next->kind == MESSAGE_DAY);
}


/* The line above the new messages has no time of its own, and the message under it is of the same day */
static CrimsonMessage *find_message_with_day(GtkWidget *view) {
	CrimsonMessage *highest = find_message_at(view, 1);
	CrimsonMessage *message = highest && highest->time > 0 ? highest : find_message_at(view, LINE_REACH);

	return message && message->time > 0 ? message : NULL;
}


void show_floating_day(GtkWidget *widget) {
	FloatingDay *day = g_object_get_data(G_OBJECT(widget), "floating-day");
	CrimsonMessage *message = day->scrolling ? find_message_with_day(day->view) : NULL;
	gboolean is_shown = message && !has_day_line(day);

	if (!day->scrolling || has_open_calendar(day))
		return;
	if (is_shown)
		show_day(day->button, message->time);
	gtk_revealer_set_reveal_child(GTK_REVEALER(day->revealer), is_shown);
	expect_floating_day(widget);
}


static void free_floating_day(gpointer data) {
	FloatingDay *day = data;

	g_clear_handle_id(&day->scrolling, g_source_remove);
	g_free(day);
}


GtkWidget *create_floating_day(Session *session, GtkWidget *view) {
	FloatingDay *day = g_new0(FloatingDay, 1);

	day->view = view;
	day->button = create_day_button(session);
	gtk_widget_add_css_class(day->button, "floating");
	day->revealer = gtk_revealer_new();
	gtk_revealer_set_transition_type(GTK_REVEALER(day->revealer), GTK_REVEALER_TRANSITION_TYPE_CROSSFADE);
	gtk_revealer_set_child(GTK_REVEALER(day->revealer), day->button);
	gtk_widget_set_halign(day->revealer, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(day->revealer, GTK_ALIGN_START);
	g_object_bind_property(day->revealer, "reveal-child", day->revealer, "can-target", G_BINDING_SYNC_CREATE);
	g_object_set_data_full(G_OBJECT(day->revealer), "floating-day", day, free_floating_day);
	return day->revealer;
}
