#include "conversation/day-button.h"
#include "lang/en.h"
#include "rooms/room.h"
#include "widgets/day-picker.h"
#include "widgets/menu-popover.h"

typedef struct {
	Session *session;
	gint64 time;
} DayButton;


void open_calendar(GtkWidget *button) {
	const DayButton *day = g_object_get_data(G_OBJECT(button), "day-button");

	open_popover_at(create_day_popover(day->time), button, gtk_widget_get_width(button) / 2.0,
		gtk_widget_get_height(button));
}


void show_day(GtkWidget *button, gint64 time) {
	DayButton *day = g_object_get_data(G_OBJECT(button), "day-button");
	g_autofree char *name = describe_day(time);

	day->time = time;
	gtk_button_set_label(GTK_BUTTON(button), name);
	/* A thread and a chat that the user is not in show only what is there */
	gtk_widget_set_can_target(button, !day->session->open_thread_id && !day->session->previewed_room);
}


GtkWidget *create_day_button(Session *session) {
	GtkWidget *button = gtk_button_new();
	DayButton *day = g_new0(DayButton, 1);

	day->session = session;
	g_object_set_data_full(G_OBJECT(button), "day-button", day, g_free);
	gtk_widget_set_focus_on_click(button, FALSE);
	gtk_widget_set_focusable(button, FALSE);
	gtk_widget_set_halign(button, GTK_ALIGN_CENTER);
	gtk_widget_add_css_class(button, "message-day");
	gtk_widget_set_tooltip_text(button, TEXT_GO_TO_DATE);
	g_signal_connect(button, "clicked", G_CALLBACK(open_calendar), NULL);
	return button;
}
