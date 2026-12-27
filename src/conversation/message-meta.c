#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "conversation/message-meta.h"
#include "conversation/message-people.h"
#include "lang/en.h"
#include "widgets/css-class.h"
#include "widgets/hover-card.h"
#include "widgets/menu-popover.h"


void show_message_meta(GtkWidget *meta, Session *session, CrimsonMessage *message) {
	GtkWidget *edited = gtk_widget_get_first_child(meta), *moment = gtk_widget_get_last_child(meta);
	GtkWidget *clock_label = gtk_widget_get_first_child(moment), *state = gtk_widget_get_last_child(moment);
	GtkWidget *ticks = gtk_overlay_get_child(GTK_OVERLAY(state));
	g_autoptr(GDateTime) time = g_date_time_new_from_unix_local(message->time / 1000);
	g_autofree char *clock = g_date_time_format(time, "%H:%M");

	g_object_set_data_full(G_OBJECT(moment), "message", g_object_ref(message), g_object_unref);
	gtk_actionable_set_action_target(GTK_ACTIONABLE(edited), "s", message->event_id);
	gtk_widget_set_visible(edited, message->is_edited);
	/* A preview shows the chat to someone who is not in it, and whom the server tells of no edits */
	gtk_widget_set_can_target(edited, !session->previewed_room);
	gtk_widget_set_focusable(edited, !session->previewed_room);
	gtk_label_set_text(GTK_LABEL(clock_label), clock);
	gtk_widget_set_visible(state, message->is_own);
	gtk_widget_set_opacity(ticks, message->is_sending ? 0 : 1);
	gtk_widget_set_visible(g_object_get_data(G_OBJECT(moment), "spinner"), message->is_sending);
	gtk_image_set_from_icon_name(GTK_IMAGE(ticks), message->failed ? "crimson-failed-symbolic"
		: message->is_read ? "crimson-read-symbolic" : "crimson-sent-symbolic");
	set_css_class(meta, "error", message->failed);
	gtk_widget_set_cursor_from_name(moment, message->failed ? "pointer" : NULL);
}


char *describe_moment(gint64 milliseconds) {
	g_autoptr(GDateTime) time = g_date_time_new_from_unix_local(milliseconds / 1000);
	g_autoptr(GDateTime) now = g_date_time_new_now_local();
	gboolean is_today = g_date_time_get_day_of_year(now) == g_date_time_get_day_of_year(time)
		&& g_date_time_get_year(now) == g_date_time_get_year(time);
	gboolean is_this_year = g_date_time_get_year(now) == g_date_time_get_year(time);

	return g_date_time_format(time, is_today ? "%H:%M" : is_this_year ? TEXT_MOMENT : TEXT_MOMENT_OF_YEAR);
}


/* A chat sends its messages in order, so one that failed holds up those after it */
static gboolean waits_for_failed(Session *session, CrimsonMessage *waiting) {
	CrimsonMessage *message;

	for (guint index = 0; (message = g_list_model_get_item(G_LIST_MODEL(session->messages), index)); index++) {
		g_object_unref(message);
		if (message->failed || message == waiting)
			return message->failed;
	}
	return FALSE;
}


char *describe_unsent(Session *session, CrimsonMessage *message) {
	if (message->failed)
		return g_strdup(TEXT_SEND_FAILED);
	return g_strdup(waits_for_failed(session, message) ? TEXT_SEND_WAITS : TEXT_SENDING);
}


/* A message that the server has shows a card, which tells who read it */
static gboolean is_sent(CrimsonMessage *message) {
	return message && message->event_id[0] && !message->failed && !message->is_sending;
}


static gboolean show_state(GtkWidget *moment, int x, int y, gboolean is_keyboard, GtkTooltip *tooltip, Session *session) {
	CrimsonMessage *message = g_object_get_data(G_OBJECT(moment), "message");

	if (!message || is_sent(message))
		return FALSE;
	g_autofree char *state = describe_unsent(session, message);
	gtk_tooltip_set_text(tooltip, state);
	return TRUE;
}


/* The menu of a message that failed holds what the user can do about it */
static void press_state(GtkGestureClick *gesture, int presses, double x, double y, gpointer data) {
	GtkWidget *moment = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
	CrimsonMessage *message = g_object_get_data(G_OBJECT(moment), "message");

	if (!message || !message->failed)
		return;
	gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
	ask_for_menu_at(moment, x, y);
}


static void ask_for_card(GtkWidget *moment, gpointer session) {
	CrimsonMessage *message = g_object_get_data(G_OBJECT(moment), "message");

	if (is_sent(message))
		ask_readers(session, message);
}


static GtkWidget *create_card(GtkWidget *moment, gpointer session) {
	CrimsonMessage *message = g_object_get_data(G_OBJECT(moment), "message");

	return is_sent(message) ? create_readers_card(session, message) : NULL;
}


static GtkWidget *create_edited_button(void) {
	GtkWidget *button = gtk_button_new_with_label(TEXT_EDITED);

	gtk_widget_add_css_class(button, "flat");
	gtk_widget_add_css_class(button, "message-edited");
	gtk_widget_set_tooltip_text(button, TEXT_SHOW_EDITS);
	gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
	/* A click leaves the keyboard in the box to write in, and a message's menu opens the edits too */
	gtk_widget_set_focus_on_click(button, FALSE);
	gtk_actionable_set_action_target(GTK_ACTIONABLE(button), "s", "");
	gtk_actionable_set_action_name(GTK_ACTIONABLE(button), "win.show-edits");
	return button;
}


/* When the message was sent, and whether the server has it */
static GtkWidget *create_moment(Session *session) {
	static const HoverCardEvents CARD = {ask_for_card, create_card};
	const int TICKS_SIZE = 16;
	GtkWidget *moment = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_TIGHT);
	GtkWidget *state = gtk_overlay_new();
	GtkWidget *ticks = gtk_image_new();
	GtkWidget *spinner = create_loading_spinner();

	gtk_image_set_pixel_size(GTK_IMAGE(ticks), TICKS_SIZE);
	gtk_box_append(GTK_BOX(moment), gtk_label_new(NULL));
	gtk_widget_set_size_request(spinner, TICKS_SIZE, TICKS_SIZE);
	/* The spinner takes the place of the ticks, so nothing moves once the message is sent */
	gtk_overlay_set_child(GTK_OVERLAY(state), ticks);
	gtk_overlay_add_overlay(GTK_OVERLAY(state), spinner);
	gtk_box_append(GTK_BOX(moment), state);
	g_object_set_data(G_OBJECT(moment), "spinner", spinner);
	gtk_widget_set_has_tooltip(moment, TRUE);
	g_signal_connect(moment, "query-tooltip", G_CALLBACK(show_state), session);
	GtkGesture *click = gtk_gesture_click_new();
	g_signal_connect(click, "pressed", G_CALLBACK(press_state), NULL);
	gtk_widget_add_controller(moment, GTK_EVENT_CONTROLLER(click));
	add_hover_card(moment, &CARD, G_LIST_MODEL(session->readers), session);
	return moment;
}


GtkWidget *create_message_meta(Session *session) {
	GtkWidget *meta = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_TIGHT);

	gtk_box_append(GTK_BOX(meta), create_edited_button());
	gtk_box_append(GTK_BOX(meta), create_moment(session));
	gtk_widget_add_css_class(meta, "message-meta");
	gtk_widget_set_halign(meta, GTK_ALIGN_END);
	gtk_widget_set_valign(meta, GTK_ALIGN_END);
	return meta;
}
