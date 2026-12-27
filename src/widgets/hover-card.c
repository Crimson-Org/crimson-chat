#include "widgets/hover-card.h"

typedef struct Hover Hover;

/* The one card of a view that scrolls. A list replaces a row whenever its item changes and moves it as others come,
 * while the card stays where it is */
typedef struct {
	GtkWidget *popover;
	GtkEventController *over_card, *over_view;
	GtkAdjustment *scroll;
	/* Where the widget that the card tells about was in the view, and whether the pointer is there */
	GdkRectangle place;
	gboolean is_in_place;
	guint closing;
	/* The widget that the pointer rests on until the card opens, or NULL */
	Hover *resting;
} Card;

/* A widget with a card, which is NULL unless the pointer rests on the widget */
struct Hover {
	GtkWidget *widget;
	const HoverCardEvents *events;
	GListModel *answers;
	gpointer data;
	Card *card;
	gulong follower;
	guint opening;
};


static void leave_widget(Hover *hover) {
	if (hover->card)
		hover->card->resting = NULL;
	hover->card = NULL;
	g_clear_signal_handler(&hover->follower, hover->answers);
	g_clear_handle_id(&hover->opening, g_source_remove);
}


/* A card that closes under the pointer never tells its controller that the pointer left */
static gboolean is_in_card(Card *card) {
	return (gtk_widget_get_state_flags(card->popover) & GTK_STATE_FLAG_PRELIGHT) != 0;
}


static void close_left_card(gpointer data) {
	Card *card = data;

	card->closing = 0;
	if (!card->is_in_place && !is_in_card(card))
		gtk_popover_popdown(GTK_POPOVER(card->popover));
}


/* The pointer crosses a gap on its way from the widget to the card */
static void close_soon(Card *card) {
	const guint CROSSING_MILLISECONDS = 300;

	if (!card->closing && gtk_widget_get_visible(card->popover))
		card->closing = g_timeout_add_once(CROSSING_MILLISECONDS, close_left_card, card);
}


static void follow_pointer(GtkEventControllerMotion *motion, double x, double y, Card *card) {
	card->is_in_place = gdk_rectangle_contains_point(&card->place, (int)x, (int)y);
	if (!card->is_in_place)
		close_soon(card);
}


static void leave_place(Card *card) {
	card->is_in_place = FALSE;
	close_soon(card);
}


/* A controller that joins a view under the pointer never tells that the pointer left, while the state is always true */
static void follow_view(GtkWidget *view, GtkStateFlags before, Card *card) {
	if (!(gtk_widget_get_state_flags(view) & GTK_STATE_FLAG_PRELIGHT) && (before & GTK_STATE_FLAG_PRELIGHT))
		leave_place(card);
}


/* The widget moves away, while a pointer in the card may be about to click there */
static void lose_place(Card *card) {
	card->place = (GdkRectangle){0};
	leave_place(card);
}


static void close_card(Card *card) {
	if (card->resting)
		leave_widget(card->resting);
	gtk_popover_popdown(GTK_POPOVER(card->popover));
}


/* A press may open a menu there, so the card goes as a tooltip does */
static void press_view(Card *card) {
	if (!is_in_card(card))
		close_card(card);
}


/* A popover belongs to the widget it points at, which cannot go before it */
static void leave_view(GtkWidget *view, Card *card) {
	if (card->resting)
		leave_widget(card->resting);
	g_clear_handle_id(&card->closing, g_source_remove);
	g_signal_handlers_disconnect_by_data(card->scroll, card);
	g_object_unref(card->scroll);
	g_signal_handlers_disconnect_by_data(card->over_card, card);
	g_signal_handlers_disconnect_by_data(card->over_view, card);
	g_signal_handlers_disconnect_by_data(view, card);
	gtk_widget_unparent(card->popover);
}


static Card *create_card(GtkWidget *view) {
	Card *card = g_new0(Card, 1);
	GtkGesture *press = gtk_gesture_click_new();

	card->popover = gtk_popover_new();
	card->over_card = gtk_event_controller_motion_new();
	card->over_view = gtk_event_controller_motion_new();
	card->scroll = g_object_ref(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(view)));
	gtk_popover_set_has_arrow(GTK_POPOVER(card->popover), FALSE);
	/* The keyboard stays where it is, such as in the message being written */
	gtk_popover_set_autohide(GTK_POPOVER(card->popover), FALSE);
	gtk_widget_set_can_focus(card->popover, FALSE);
	gtk_widget_add_css_class(card->popover, "hover-card");
	gtk_widget_add_controller(card->popover, card->over_card);
	gtk_widget_add_controller(view, card->over_view);
	gtk_widget_set_parent(card->popover, view);
	/* The view holds the card, so the pointer never leaves it on the way there */
	g_signal_connect_swapped(card->over_card, "enter", G_CALLBACK(leave_place), card);
	g_signal_connect_swapped(card->over_card, "leave", G_CALLBACK(close_soon), card);
	g_signal_connect(card->over_view, "motion", G_CALLBACK(follow_pointer), card);
	g_signal_connect(view, "state-flags-changed", G_CALLBACK(follow_view), card);
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(press), 0);
	gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(press), GTK_PHASE_CAPTURE);
	g_signal_connect_swapped(press, "pressed", G_CALLBACK(press_view), card);
	gtk_widget_add_controller(view, GTK_EVENT_CONTROLLER(press));
	g_signal_connect_swapped(card->scroll, "value-changed", G_CALLBACK(lose_place), card);
	g_signal_connect_object(view, "unmap", G_CALLBACK(gtk_popover_popdown), card->popover, G_CONNECT_SWAPPED);
	g_signal_connect(view, "destroy", G_CALLBACK(leave_view), card);
	g_object_set_data_full(G_OBJECT(view), "hover-card", card, g_free);
	return card;
}


/* The card lines up with the widget and grows towards the middle of the view, away from its edge */
static void open_card(Card *card, GtkWidget *widget, GtkWidget *content) {
	/* Clears the edge of the bubble around the widget, also when the card opens above it */
	const float GAP = 10;
	GtkWidget *view = gtk_widget_get_parent(card->popover);
	graphene_rect_t bounds;

	gtk_popover_set_child(GTK_POPOVER(card->popover), content);
	if (!gtk_widget_compute_bounds(widget, view, &bounds))
		return;
	graphene_rect_inset(&bounds, 0, -GAP);
	graphene_rect_round_extents(&bounds, &bounds);
	card->place = (GdkRectangle){(int)bounds.origin.x, (int)bounds.origin.y, (int)bounds.size.width,
		(int)bounds.size.height};
	card->is_in_place = TRUE;
	gtk_widget_set_halign(card->popover, card->place.x + card->place.width / 2 > gtk_widget_get_width(view) / 2
		? GTK_ALIGN_END : GTK_ALIGN_START);
	gtk_popover_set_pointing_to(GTK_POPOVER(card->popover), &card->place);
	gtk_popover_popup(GTK_POPOVER(card->popover));
}


/* A menu marks the row that it is open for, and opening it brings the pointer to the widget once more */
static gboolean has_open_menu(GtkWidget *widget) {
	while (widget && !gtk_widget_has_css_class(widget, "has-open-popup"))
		widget = gtk_widget_get_parent(widget);
	return widget != NULL;
}


static void open_answered(Hover *hover) {
	gboolean is_ready = !hover->opening && gtk_widget_get_mapped(hover->widget) && !has_open_menu(hover->widget);
	GtkWidget *content = is_ready ? hover->events->create(hover->widget, hover->data) : NULL;

	if (!content)
		return;
	open_card(hover->card, hover->widget, content);
	leave_widget(hover);
}


static void end_rest(gpointer data) {
	Hover *hover = data;

	hover->opening = 0;
	open_answered(hover);
}


static void enter_widget(Hover *hover) {
	/* As long as GTK waits with a tooltip */
	const guint REST_MILLISECONDS = 500;
	GtkWidget *view = gtk_widget_get_ancestor(hover->widget, GTK_TYPE_SCROLLED_WINDOW);
	Card *card = g_object_get_data(G_OBJECT(view), "hover-card");

	leave_widget(hover);
	hover->card = card ? card : create_card(view);
	if (hover->card->resting)
		leave_widget(hover->card->resting);
	hover->card->resting = hover;
	hover->follower = g_signal_connect_swapped(hover->answers, "items-changed", G_CALLBACK(open_answered), hover);
	hover->opening = g_timeout_add_once(REST_MILLISECONDS, end_rest, hover);
	hover->events->ask(hover->widget, hover->data);
}


static void free_hover(gpointer data) {
	Hover *hover = data;

	leave_widget(hover);
	g_object_unref(hover->answers);
	g_free(hover);
}


void add_hover_card(GtkWidget *widget, const HoverCardEvents *events, GListModel *answers, gpointer data) {
	GtkEventController *motion = gtk_event_controller_motion_new();
	Hover *hover = g_new0(Hover, 1);

	*hover = (Hover){.widget = widget, .events = events, .answers = g_object_ref(answers), .data = data};
	g_signal_connect_swapped(motion, "enter", G_CALLBACK(enter_widget), hover);
	g_signal_connect_swapped(motion, "leave", G_CALLBACK(leave_widget), hover);
	gtk_widget_add_controller(widget, motion);
	g_object_set_data_full(G_OBJECT(widget), "hover", hover, free_hover);
}


void close_hover_card(GtkWidget *content) {
	gtk_popover_popdown(GTK_POPOVER(gtk_widget_get_ancestor(content, GTK_TYPE_POPOVER)));
}


void close_card_over(GtkWidget *view) {
	Card *card = g_object_get_data(G_OBJECT(view), "hover-card");

	if (card)
		close_card(card);
}
