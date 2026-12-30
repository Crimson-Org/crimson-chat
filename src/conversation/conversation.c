#include <adwaita.h>

#include "common/widgets/loading.h"
#include "common/widgets/smooth-scroll.h"
#include "common/widgets/spacing.h"
#include "common/widgets/typing-faces.h"
#include "conversation/chat-place.h"
#include "conversation/composer.h"
#include "conversation/conversation.h"
#include "conversation/floating-day.h"
#include "media/media-cache.h"
#include "conversation/message-row.h"
#include "conversation/pinned-bar.h"
#include "conversation/selection.h"
#include "conversation/shown-messages.h"
#include "lang/en.h"
#include "media/avatars.h"
#include "wall/chat-wall.h"
#include "widgets/corner-button.h"
#include "widgets/css-class.h"
#include "widgets/focus-door.h"
#include "widgets/hover-card.h"
#include "widgets/menu-popover.h"

/* Older messages load while the top of the history is this many screens away */
#define LOAD_OLDER_SCREENS 1.0
/* Newer ones load as early at the bottom of a part of the chat apart from its end */
#define LOAD_NEWER_SCREENS 1.0

/* A message, and how far down the view its row ends, or starts */
typedef struct {
	char *event_id;
	double height;
	gboolean is_top;
} KeptPlace;

typedef struct {
	Session *session;
	GtkWidget *view, *scroller, *floating_day;
	/* Shows while nothing of the chat is there yet */
	GtkWidget *waiting;
	GtkWidget *typing_faces;
	Composer *composer;
	MessageSelection *selection;
	/* The header of the chat, whose place the bar for the selected messages takes */
	GtkWidget *header, *header_stack;
	ShownMessages *shown;
	guint showing_tick;
	MessageRows *rows;
	MediaCache *media;
	/* Shows while the user reads more than a screen above the newest message, and glides back down to it */
	GtkWidget *jump_button, *mention_button;
	/* New messages from others that are still below the view, the loaded ones of them that mention the user, and the
	 * position of the first one, or the length of the chat while it is not loaded */
	guint unseen, mentions, first_unseen;
	/* As many as the server counts, also those that a part of the chat does not have */
	guint unread;
	gboolean needs_counting;
	int counted_width;
	GtkAdjustment *adjustment;
	ChatPlace *place;
	/* The view is locked to the bottom until the user goes up, and again once the user is back down */
	gboolean is_at_bottom, is_held, is_heading_down;
	/* A key moves the view in the layout after it was pressed, which may be after its release */
	gboolean follows_key;
	/* The list moves the view by itself then, such as when a row above gets lower */
	gboolean is_laying_out;
	double last_value;
	gboolean needs_settling;
	/* The user sent something since the last layout, which closes the line over the new messages */
	gboolean has_answered;
	/* The event ID of the message the user goes to until it is loaded, or NULL, and whether show_part was asked for it */
	char *sought;
	gboolean has_asked, is_going_to_end;
	/* The user goes to the day above that message, which find_day looks for first */
	gboolean seeks_day, is_finding_day;
	/* Where the user was in each chat and thread they left above its bottom, by describe_open_chat */
	GHashTable *places;
	/* The chat opens again at its kept place, or else at its first new message, and stays there until the user moves it.
	 * It hides until its rows are there, or the limit passes */
	KeptPlace *returning, new_place;
	guint returning_limit;
	gboolean is_finding_new;
	/* Where the new messages start did not load */
	gboolean misses_new;
} Conversation;


static gboolean is_looked_at(Conversation *conversation) {
	GtkRoot *root = gtk_widget_get_root(conversation->view);

	/* A dialog, such as the info of the chat, covers its messages */
	return gtk_widget_get_mapped(conversation->view) && gtk_window_is_active(GTK_WINDOW(root))
		&& !adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(root));
}


static gboolean is_watched(Conversation *conversation) {
	return conversation->is_at_bottom && is_looked_at(conversation);
}


static void mark_read_when_seen(Conversation *conversation) {
	if (is_watched(conversation))
		mark_read(conversation->session);
}


/* The sign shows until there are messages, until the sought one is there, and while the user looks at the oldest one and
 * waits for those before it */
static void show_waiting(Conversation *conversation) {
	Session *session = conversation->session;
	gboolean is_empty = g_list_model_get_n_items(G_LIST_MODEL(session->messages)) == 0;
	gboolean shows_oldest = gtk_adjustment_get_value(conversation->adjustment) < 1
		&& get_first_shown(conversation->shown) == 0;

	gtk_widget_set_visible(conversation->waiting, conversation->sought || conversation->is_finding_day
		|| conversation->returning_limit
		|| (is_empty && !session->has_all_history) || (shows_oldest && session->is_loading_older));
}


/* Only scrolling asks for older messages, so a chat that does not fill its view asks for them itself */
static void fill_view(Conversation *conversation) {
	int margin = gtk_widget_get_margin_top(conversation->view);
	double content = gtk_adjustment_get_upper(conversation->adjustment) - margin;
	gboolean is_filled = content > gtk_adjustment_get_page_size(conversation->adjustment)
		|| get_first_shown(conversation->shown) > 0;

	conversation->session->wants_more_history = !is_filled;
	if (conversation->session->wants_more_history)
		load_older_messages(conversation->session);
	show_waiting(conversation);
}


/* The position of the message in the chat, or the length of the chat when it is not loaded */
static guint find_message(Conversation *conversation, const char *event_id) {
	GListModel *messages = G_LIST_MODEL(conversation->session->messages);
	guint count = g_list_model_get_n_items(messages);

	for (guint index = 0; index < count; index++) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(messages, index);
		if (g_str_equal(message->event_id, event_id))
			return index;
	}
	return count;
}


static void settle_view_soon(Conversation *conversation) {
	GdkFrameClock *clock = gtk_widget_get_frame_clock(conversation->view);

	conversation->needs_settling = TRUE;
	if (clock)
		gdk_frame_clock_request_phase(clock, GDK_FRAME_CLOCK_PHASE_LAYOUT);
}


static void leave_bottom(Conversation *conversation) {
	conversation->is_at_bottom = FALSE;
	conversation->is_heading_down = FALSE;
	stop_sliding(conversation->place);
}


/* The view has no height of its own before the first chat opens in a narrow window */
static int get_height_to_fill(Conversation *conversation) {
	return gtk_widget_get_height(GTK_WIDGET(gtk_widget_get_root(conversation->view)));
}


static gboolean shows_end(Conversation *conversation) {
	GtkAdjustment *adjustment = conversation->adjustment;

	return gtk_adjustment_get_value(adjustment) + gtk_adjustment_get_page_size(adjustment)
		>= gtk_adjustment_get_upper(adjustment) - 1 && has_newest_shown(conversation->shown);
}


static void open_at_end(Conversation *conversation) {
	guint count = g_list_model_get_n_items(G_LIST_MODEL(conversation->shown));

	if (count > 0)
		gtk_list_view_scroll_to(GTK_LIST_VIEW(conversation->view), count - 1, GTK_LIST_SCROLL_NONE, NULL);
}


static void show_newest(Conversation *conversation) {
	if (!conversation->is_going_to_end)
		show_part(conversation->session, NULL);
	conversation->is_going_to_end = TRUE;
}


/* A part of the chat apart from its end grows as the user goes down, until the end itself takes its place */
static void follow_part_end(Conversation *conversation) {
	GtkAdjustment *adjustment = conversation->adjustment;
	double page = gtk_adjustment_get_page_size(adjustment);
	double below = gtk_adjustment_get_upper(adjustment) - page - gtk_adjustment_get_value(adjustment);

	if (!conversation->session->is_apart || !has_newest_shown(conversation->shown) || below > page * LOAD_NEWER_SCREENS)
		return;
	if (!conversation->session->has_all_newer)
		load_newer_messages(conversation->session);
	else if (below < 1 && conversation->is_heading_down)
		show_newest(conversation);
}


/* Nothing comes in under a held scroll bar, which would throw the view elsewhere */
static gboolean show_more_rows(GtkWidget *view, GdkFrameClock *clock, gpointer data) {
	const guint ROWS_IN_FRAME = 8;
	const double SCREENS_AHEAD = 2;
	Conversation *conversation = data;
	GtkAdjustment *adjustment = conversation->adjustment;
	double value = gtk_adjustment_get_value(adjustment), page = gtk_adjustment_get_page_size(adjustment);
	double below = gtk_adjustment_get_upper(adjustment) - page - value;
	guint above_rows = value < page * SCREENS_AHEAD ? ROWS_IN_FRAME : 0;
	guint below_rows = below < page * SCREENS_AHEAD ? ROWS_IN_FRAME : 0;

	if (!conversation->is_held && show_more_messages(conversation->shown, above_rows, below_rows))
		return G_SOURCE_CONTINUE;
	if (!conversation->is_held && value < page * LOAD_OLDER_SCREENS && get_first_shown(conversation->shown) == 0)
		load_older_messages(conversation->session);
	show_waiting(conversation);
	if (!conversation->is_held)
		follow_part_end(conversation);
	conversation->showing_tick = 0;
	return G_SOURCE_REMOVE;
}


static void show_more_rows_soon(Conversation *conversation) {
	if (!conversation->showing_tick)
		conversation->showing_tick = gtk_widget_add_tick_callback(conversation->view, show_more_rows, conversation, NULL);
}


static void show_returned(Conversation *conversation) {
	g_clear_handle_id(&conversation->returning_limit, g_source_remove);
	conversation->has_asked = FALSE;
	show_waiting(conversation);
	gtk_widget_set_opacity(conversation->view, 1);
}


/* The chat shows wherever it now is, and no longer holds its place */
static void end_return(Conversation *conversation) {
	conversation->returning = NULL;
	conversation->is_finding_new = FALSE;
	show_returned(conversation);
}


/* The place of a message near the oldest loaded one needs older ones above it */
static gboolean awaits_older(Conversation *conversation) {
	if (get_first_shown(conversation->shown) > 0) {
		show_more_rows_soon(conversation);
		return TRUE;
	}
	if (!conversation->has_asked)
		load_older_messages(conversation->session);
	conversation->has_asked = TRUE;
	return conversation->session->is_loading_older;
}


static void see_all(Conversation *conversation) {
	conversation->unseen = conversation->mentions = 0;
	conversation->first_unseen = g_list_model_get_n_items(G_LIST_MODEL(conversation->session->messages));
}


static void stay_at_end(Conversation *conversation) {
	conversation->is_at_bottom = TRUE;
	see_all(conversation);
	mark_read_when_seen(conversation);
}


/* The list places the message's row as it lays out after it is told to go there, and only then the row can be measured.
 * It moves again when the rows get another width, such as while the list of members slides in beside them */
static void keep_returned(Conversation *conversation) {
	const KeptPlace *kept = conversation->returning;
	double top, bottom;

	if (!find_drawn_message(conversation->rows, conversation->view, kept->event_id, &top, &bottom)) {
		end_return(conversation);
		return;
	}
	double target = gtk_adjustment_get_value(conversation->adjustment) + (kept->is_top ? top : bottom) - kept->height;
	go_to_place(conversation->place, target);
	if (target < 0 && awaits_older(conversation))
		return;
	show_returned(conversation);
	if (shows_end(conversation) && !conversation->session->is_apart) {
		end_return(conversation);
		stay_at_end(conversation);
	}
}


static void forget_sought(Conversation *conversation) {
	g_clear_pointer(&conversation->sought, g_free);
	conversation->seeks_day = conversation->is_finding_day = FALSE;
	conversation->has_asked = FALSE;
}


static void end_seeking(Conversation *conversation) {
	if (conversation->sought || conversation->is_finding_day)
		stop_showing_part(conversation->session);
	forget_sought(conversation);
	show_waiting(conversation);
}


static void return_to_end(Conversation *conversation) {
	end_return(conversation);
	if (conversation->session->is_apart) {
		show_newest(conversation);
	} else {
		open_at_end(conversation);
		settle_view_soon(conversation);
		stay_at_end(conversation);
	}
}


/* A chat that cannot return to its place opens at its end, which needs no explanation */
static void give_up_seeking(Conversation *conversation) {
	end_seeking(conversation);
	if (conversation->returning)
		return_to_end(conversation);
	else
		send_notice(conversation->session, TEXT_MESSAGE_GONE);
}


/* Messages that take long to load never hold back what is there */
static void show_early(gpointer data) {
	Conversation *conversation = data;

	conversation->returning_limit = 0;
	if (conversation->sought)
		give_up_seeking(conversation);
	else
		end_return(conversation);
}


static void show_row(Conversation *conversation, guint position) {
	leave_bottom(conversation);
	show_messages_around(conversation->shown, position, get_height_to_fill(conversation));
	show_more_rows_soon(conversation);
	gtk_list_view_scroll_to(GTK_LIST_VIEW(conversation->view), position - get_first_shown(conversation->shown),
		GTK_LIST_SCROLL_NONE, NULL);
	settle_view_soon(conversation);
}


static gboolean is_day(Conversation *conversation, guint position) {
	g_autoptr(CrimsonMessage) message =
		g_list_model_get_item(G_LIST_MODEL(conversation->session->messages), position);

	return message->kind == MESSAGE_DAY;
}


static guint find_day_above(Conversation *conversation, guint position) {
	guint day = position;

	while (day > 0 && !is_day(conversation, day))
		day--;
	return is_day(conversation, day) ? day : position;
}


static guint count_others(Conversation *conversation, guint start, guint end) {
	GListModel *messages = G_LIST_MODEL(conversation->session->messages);
	guint others = 0;

	for (guint index = start; index < end; index++) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(messages, index);
		others += is_bubble(message) && !message->is_own;
	}
	return others;
}


static gboolean mentions_user(Conversation *conversation, guint position) {
	g_autoptr(CrimsonMessage) message =
		g_list_model_get_item(G_LIST_MODEL(conversation->session->messages), position);

	return message->is_mention && !message->is_own;
}


static void count_mentions(Conversation *conversation) {
	guint count = g_list_model_get_n_items(G_LIST_MODEL(conversation->session->messages));

	conversation->mentions = 0;
	for (guint index = conversation->first_unseen; index < count; index++)
		conversation->mentions += mentions_user(conversation, index);
}


static void count_new(Conversation *conversation, guint first) {
	guint count = g_list_model_get_n_items(G_LIST_MODEL(conversation->session->messages));

	conversation->first_unseen = first;
	conversation->unseen = conversation->session->is_apart ? conversation->unread : count_others(conversation, first, count);
	count_mentions(conversation);
}


/* The first new message keeps its place while others come and go around it */
static void follow_first_unseen(Conversation *conversation, guint position, guint removed, guint added) {
	if (conversation->first_unseen >= position + removed)
		conversation->first_unseen = conversation->first_unseen - removed + added;
	else if (conversation->first_unseen > position)
		conversation->first_unseen = position + MIN(added, conversation->first_unseen - position);
}


/* The way down shows a screen away from the newest message, or as soon as a new one arrives out of sight, with
 * their count */
static void show_jump_button(Conversation *conversation) {
	GtkAdjustment *adjustment = conversation->adjustment;
	double page = gtk_adjustment_get_page_size(adjustment);
	double below = gtk_adjustment_get_upper(adjustment) - (gtk_adjustment_get_value(adjustment) + page);

	show_counting_button(conversation->jump_button, !conversation->is_at_bottom
		&& (below > page || conversation->unseen > 0 || conversation->session->is_apart), conversation->unseen);
	show_counting_button(conversation->mention_button, !conversation->is_at_bottom && conversation->mentions > 0,
		conversation->mentions);
}


/* Rows are where the user sees them only once the frame is drawn, since the view may move after each layout */
static void count_seen(GdkFrameClock *clock, Conversation *conversation) {
	if (!conversation->needs_counting || conversation->returning_limit
		|| (conversation->unseen == 0 && conversation->mentions == 0))
		return;
	/* More messages fit in a wide view, and one that narrows, as beside members who slide in, shows them for a moment only */
	int width = gtk_widget_get_width(conversation->view);
	if (width != conversation->counted_width) {
		conversation->counted_width = width;
		gtk_widget_queue_draw(conversation->view);
		return;
	}
	conversation->needs_counting = FALSE;
	guint start = conversation->first_unseen, end = find_lowest_position(conversation->rows, conversation->view) + 1;
	if (end <= start)
		return;
	conversation->unseen -= MIN(conversation->unseen, count_others(conversation, start, end));
	for (guint index = start; index < end; index++)
		conversation->mentions -= mentions_user(conversation, index);
	conversation->first_unseen = end;
	show_jump_button(conversation);
}


/* The chat opens at its end while its new messages wait further up, and stays unread until the user goes on from there */
static void open_past_new(Conversation *conversation) {
	conversation->misses_new = FALSE;
	end_return(conversation);
	if (conversation->session->is_apart) {
		show_newest(conversation);
	} else {
		open_at_end(conversation);
		settle_view_soon(conversation);
	}
}


/* The first new message shows under the line over it, with a bit of what the user read before */
static void go_to_new(Conversation *conversation) {
	const guint LONGEST_WAIT_MS = 500;
	const double TOP = 120;
	guint first = find_first_new(conversation->rows);

	if (first == GTK_INVALID_LIST_POSITION) {
		if (conversation->misses_new)
			open_past_new(conversation);
		else
			return_to_end(conversation);
		return;
	}
	g_autoptr(CrimsonMessage) message = g_list_model_get_item(G_LIST_MODEL(conversation->session->messages), first);
	conversation->is_finding_new = FALSE;
	g_free(conversation->new_place.event_id);
	conversation->new_place = (KeptPlace){g_strdup(message->event_id), TOP, TRUE};
	conversation->returning = &conversation->new_place;
	conversation->returning_limit = g_timeout_add_once(LONGEST_WAIT_MS, show_early, conversation);
	count_new(conversation, first);
	show_row(conversation, first);
}


/* Goes to the sought message once it is loaded */
static void go_to_sought(Conversation *conversation) {
	guint position = find_message(conversation, conversation->sought);
	gboolean is_loaded = position < g_list_model_get_n_items(G_LIST_MODEL(conversation->session->messages));

	if (!is_loaded) {
		if (!conversation->has_asked)
			show_part(conversation->session, conversation->sought);
		conversation->has_asked = TRUE;
		return;
	}
	show_row(conversation, conversation->seeks_day ? find_day_above(conversation, position) : position);
	/* The user is at the end of the chat too when the message shows there */
	conversation->is_heading_down = !conversation->returning;
	gboolean has_place = conversation->first_unseen < g_list_model_get_n_items(G_LIST_MODEL(conversation->session->messages));
	guint first = conversation->unseen > 0 && !has_place ? find_first_new(conversation->rows) : GTK_INVALID_LIST_POSITION;
	if (first != GTK_INVALID_LIST_POSITION)
		count_new(conversation, first);
	if (!conversation->returning && !conversation->seeks_day)
		glow_message(conversation->rows, conversation->sought);
	end_seeking(conversation);
}


static void seek(Conversation *conversation, const char *event_id, gboolean seeks_day) {
	if (!event_id[0])
		return;
	end_return(conversation);
	end_seeking(conversation);
	conversation->sought = g_strdup(event_id);
	conversation->seeks_day = seeks_day;
	show_waiting(conversation);
	go_to_sought(conversation);
}


static void seek_message(const char *event_id, gpointer data) {
	seek(data, event_id, FALSE);
}


static void go_to_mention(Conversation *conversation) {
	GListModel *messages = G_LIST_MODEL(conversation->session->messages);
	guint count = g_list_model_get_n_items(messages), next = conversation->first_unseen;

	while (next < count && !mentions_user(conversation, next))
		next++;
	if (next == count)
		return;
	g_autoptr(CrimsonMessage) message = g_list_model_get_item(messages, next);
	seek_message(message->event_id, conversation);
}


/* A reply in a thread shows there, since the chat itself leaves it out, and any other message shows in the chat */
static void seek_in_thread(Conversation *conversation, const char *event_id, const char *thread_id) {
	if (thread_id[0] && g_strcmp0(thread_id, conversation->session->open_thread_id) != 0)
		gtk_widget_activate_action(conversation->view, "win.open-thread", "s", thread_id);
	else if (!thread_id[0] && conversation->session->open_thread_id
		&& g_strcmp0(event_id, conversation->session->open_thread_id) != 0) {
		/* While messages are selected, the way back only ends that */
		clear_selection(conversation->selection);
		gtk_widget_activate_action(conversation->view, "win.go-back", NULL);
	}
	seek_message(event_id, conversation);
}


static void seek_pinned(CrimsonMessage *message, gpointer data) {
	seek_in_thread(data, message->event_id, message->thread_id);
}


/* The list view sets its own scroll position while it lays out rows, so the view settles right after, before the frame
 * is drawn. What moves then is laid out again in the same frame */
static void settle_view(GdkFrameClock *clock, Conversation *conversation) {
	if (conversation->needs_settling) {
		conversation->needs_settling = FALSE;
		if (conversation->sought)
			go_to_sought(conversation);
		else if (conversation->is_finding_new && g_list_model_get_n_items(G_LIST_MODEL(conversation->session->messages)) > 0)
			go_to_new(conversation);
		else if (conversation->returning)
			keep_returned(conversation);
		fill_view(conversation);
		conversation->needs_counting = TRUE;
		show_jump_button(conversation);
	}
	conversation->follows_key = FALSE;
	/* Nothing tells when the rows of a chat shorter than the view change their height, so every layout places it */
	settle_chat_place(conversation->place, conversation->is_at_bottom);
	/* The answer slides in by its own height, so the line goes once that is measured */
	if (conversation->has_answered) {
		conversation->has_answered = FALSE;
		close_new_line(conversation->rows);
	}
}


static void follow_places(GdkFrameClock *clock, Conversation *conversation) {
	hold_sender_in_sight(conversation->rows, conversation->view, get_slide_distance(conversation->place));
	if (!conversation->returning_limit)
		follow_new_line(conversation->rows, conversation->view);
}


/* A list scrolls to all of the row that gets the keyboard, which under a click would move what was clicked away from the
 * mouse. This signal makes it keep what it shows instead, before it draws */
static void stay_under_click(GtkRoot *root, GParamSpec *property, Conversation *conversation) {
	if (conversation->is_held)
		g_signal_emit_by_name(conversation->adjustment, "value-changed");
}


static void start_layout(GdkFrameClock *clock, Conversation *conversation) {
	conversation->is_laying_out = TRUE;
}


static void end_layout(GdkFrameClock *clock, Conversation *conversation) {
	conversation->is_laying_out = FALSE;
}


static void start_settling(GtkWidget *view, Conversation *conversation) {
	GdkFrameClock *clock = gtk_widget_get_frame_clock(view);

	g_signal_connect(gtk_widget_get_root(view), "notify::focus-widget", G_CALLBACK(stay_under_click), conversation);
	g_signal_connect_after(clock, "update", G_CALLBACK(start_layout), conversation);
	g_signal_connect_after(clock, "layout", G_CALLBACK(settle_view), conversation);
	g_signal_connect_after(clock, "layout", G_CALLBACK(follow_places), conversation);
	g_signal_connect(clock, "after-paint", G_CALLBACK(end_layout), conversation);
	g_signal_connect(clock, "after-paint", G_CALLBACK(count_seen), conversation);
	settle_view_soon(conversation);
}


static void end_settling(GtkWidget *view, Conversation *conversation) {
	g_signal_handlers_disconnect_by_data(gtk_widget_get_frame_clock(view), conversation);
	g_signal_handlers_disconnect_by_data(gtk_widget_get_root(view), conversation);
	conversation->is_laying_out = FALSE;
}


static void follow_messages(GListModel *messages, guint position, guint removed, guint added,
	Conversation *conversation) {
	guint count = g_list_model_get_n_items(messages);
	gboolean has_arrival = !conversation->session->is_apart && added > removed && position + removed > 0
		&& position + added == count;

	for (guint index = position + removed; has_arrival && index < count && is_watched(conversation); index++) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(messages, index);
		mark_watched_message(conversation->rows, message->id);
	}
	follow_message_change(conversation->rows, position, added);
	show_more_rows_soon(conversation);
	refresh_selection(conversation->selection);
	show_waiting(conversation);
	settle_view_soon(conversation);
	if (conversation->is_at_bottom && added > 0) {
		if (has_arrival)
			expect_arrival(conversation->place, added - removed);
		else if (added == count)
			open_at_end(conversation);
		mark_read_when_seen(conversation);
	}
	follow_first_unseen(conversation, position, removed, added);
	if (!conversation->is_at_bottom && has_arrival) {
		conversation->first_unseen = MIN(conversation->first_unseen, position + removed);
		conversation->unseen += count_others(conversation, position + removed, position + added);
	}
	if (conversation->unseen > 0 || conversation->mentions > 0) {
		count_mentions(conversation);
		show_jump_button(conversation);
	}
}


/* Rows take their real height only once drawn, so the view settles again each time the height changes. A view that grew,
 * such as the first time it shows, may also have room for more rows */
static void follow_size(GtkAdjustment *adjustment, Conversation *conversation) {
	settle_view_soon(conversation);
	show_more_rows_soon(conversation);
}


static GPtrArray *find_typing(Conversation *conversation) {
	const char *room_id = conversation->session->open_room_id;

	return room_id ? g_hash_table_lookup(conversation->session->typing, room_id) : NULL;
}


static void click_typing_face(GtkGestureClick *gesture, int presses, double x, double y, CrimsonRoom *person) {
	gtk_widget_activate_action(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture)), "win.show-person",
		"(sss)", person->id, person->name, person->avatar);
}


static void open_person_on_click(GtkWidget *face, CrimsonRoom *person) {
	GtkGesture *click = gtk_gesture_click_new();

	g_signal_connect_object(click, "released", G_CALLBACK(click_typing_face), person, G_CONNECT_DEFAULT);
	g_object_set_data_full(G_OBJECT(face), "person", g_object_ref(person), g_object_unref);
	gtk_widget_add_controller(face, GTK_EVENT_CONTROLLER(click));
	gtk_widget_set_cursor_from_name(face, "pointer");
}


static void fill_typing_face(AdwAvatar *face, const char *id, gpointer data) {
	GPtrArray *people = find_typing(data);

	for (guint index = 0; index < people->len; index++) {
		CrimsonRoom *person = g_ptr_array_index(people, index);
		if (!g_str_equal(person->id, id))
			continue;
		show_room_avatar(face, person);
		open_person_on_click(GTK_WIDGET(face), person);
	}
}


/* The avatars hop in the empty strip that ends the chat, so they cover no message, and sink while the user reads further
 * up. Hovering them names everyone who writes, also those with no room for an avatar */
static void show_typing_faces(Conversation *conversation) {
	GPtrArray *people = conversation->is_at_bottom ? find_typing(conversation) : NULL;
	g_autoptr(GPtrArray) ids = g_ptr_array_new_null_terminated(0, NULL, TRUE);
	g_autofree char *names = people ? name_typing(people) : NULL;

	for (guint index = 0; people && index < people->len; index++) {
		CrimsonRoom *person = g_ptr_array_index(people, index);
		g_ptr_array_add(ids, person->id);
	}
	gtk_widget_set_tooltip_text(conversation->typing_faces, names);
	crimson_typing_faces_show(CRIMSON_TYPING_FACES(conversation->typing_faces), (const char *const *)ids->pdata);
}


static void follow_scrolling(GtkAdjustment *adjustment, Conversation *conversation) {
	double value = gtk_adjustment_get_value(adjustment);
	gboolean is_at_end = shows_end(conversation);
	gboolean is_by_user = (conversation->is_held && !conversation->is_laying_out) || conversation->follows_key;
	gboolean is_going_up = is_by_user && value < conversation->last_value;

	if (is_by_user && value != conversation->last_value) {
		conversation->is_heading_down = !is_going_up;
		expect_floating_day(conversation->floating_day);
	}
	show_floating_day(conversation->floating_day);
	conversation->last_value = value;
	if (conversation->is_at_bottom && !is_at_end) {
		if (is_going_up)
			leave_bottom(conversation);
		else
			settle_view_soon(conversation);
	} else if (!conversation->is_at_bottom && is_at_end && conversation->is_heading_down
		&& !conversation->session->is_apart) {
		stay_at_end(conversation);
	}
	conversation->needs_counting = TRUE;
	show_jump_button(conversation);
	show_typing_faces(conversation);
	show_more_rows_soon(conversation);
}


static double get_scroll_step(GdkEvent *event) {
	GdkScrollDirection direction = gdk_scroll_event_get_direction(event);
	double across, down;

	if (direction != GDK_SCROLL_SMOOTH)
		return direction == GDK_SCROLL_UP ? -1 : direction == GDK_SCROLL_DOWN ? 1 : 0;
	gdk_scroll_event_get_deltas(event, &across, &down);
	return down;
}


/* A right click opens a menu, which then takes the release, and it never scrolls */
static gboolean is_hold(GdkEvent *event, GdkEventType type) {
	return type == GDK_TOUCH_BEGIN
		|| (type == GDK_BUTTON_PRESS && gdk_button_event_get_button(event) == GDK_BUTTON_PRIMARY);
}


/* Only the user locks the view to the bottom or unlocks it, never a row that loads or changes: with a key, with a wheel
 * step up, or by moving the view while a button or a finger is down */
static gboolean follow_input(GtkEventControllerLegacy *controller, GdkEvent *event, Conversation *conversation) {
	GdkEventType type = gdk_event_get_event_type(event);
	double step = type == GDK_SCROLL ? get_scroll_step(event) : 0;

	if (conversation->returning && !conversation->sought && (type == GDK_SCROLL || type == GDK_KEY_PRESS || is_hold(event, type)))
		end_return(conversation);
	if (type == GDK_KEY_PRESS) {
		conversation->follows_key = TRUE;
		settle_view_soon(conversation);
	}
	if (is_hold(event, type))
		conversation->is_held = TRUE;
	else if (type == GDK_BUTTON_RELEASE || type == GDK_TOUCH_END || type == GDK_TOUCH_CANCEL
		|| (type == GDK_MOTION_NOTIFY && !(gdk_event_get_modifier_state(event) & GDK_BUTTON1_MASK)))
		conversation->is_held = FALSE;
	if (!conversation->is_held)
		show_more_rows_soon(conversation);
	if (step != 0)
		expect_floating_day(conversation->floating_day);
	if (step > 0)
		conversation->is_heading_down = TRUE;
	else if (step < 0 && gtk_adjustment_get_value(conversation->adjustment) > 0)
		leave_bottom(conversation);
	return GDK_EVENT_PROPAGATE;
}


static void jump_down(Conversation *conversation) {
	const double FARTHEST_SLIDE = 2;
	double page = gtk_adjustment_get_page_size(conversation->adjustment);
	double below = gtk_adjustment_get_upper(conversation->adjustment) - page
		- gtk_adjustment_get_value(conversation->adjustment);

	end_return(conversation);
	end_seeking(conversation);
	if (conversation->session->is_apart) {
		show_newest(conversation);
		return;
	}
	if (below <= page * FARTHEST_SLIDE && has_newest_shown(conversation->shown)) {
		slide_to_end(conversation->place, below);
	} else {
		show_messages_around(conversation->shown, g_list_model_get_n_items(G_LIST_MODEL(conversation->session->messages)),
			get_height_to_fill(conversation));
		open_at_end(conversation);
	}
	conversation->follows_key = FALSE;
	stay_at_end(conversation);
	show_jump_button(conversation);
}


static gboolean enter_messages(gpointer data) {
	Conversation *conversation = data;

	return focus_lowest_row(conversation->view);
}


/* Brings more of a message into view that is too tall for it, or tells that all of it on that side is there */
static gboolean scroll_in_message(Conversation *conversation, double screens) {
	GtkAdjustment *adjustment = conversation->adjustment;
	double page = gtk_adjustment_get_page_size(adjustment);
	graphene_rect_t row;

	if (!gtk_widget_compute_bounds(gtk_widget_get_focus_child(conversation->view), conversation->view, &row)
		|| row.size.height <= page)
		return FALSE;
	double above = -row.origin.y, below = row.origin.y + row.size.height - page;
	if (screens > 0 ? below < 1 : above < 1)
		return FALSE;
	gtk_adjustment_set_value(adjustment, gtk_adjustment_get_value(adjustment) + CLAMP(page * screens, -above, below));
	return TRUE;
}


/* The box to write in comes after the newest message. The line over new messages has no height while there are none,
 * so the list itself would seem to stop there */
static gboolean step_in_messages(Conversation *conversation, guint position, int step) {
	const double SCREENS = 0.5;
	GListModel *shown = G_LIST_MODEL(conversation->shown);
	gboolean is_marker = TRUE;

	if (scroll_in_message(conversation, step * SCREENS))
		return GDK_EVENT_STOP;
	while (is_marker) {
		position += (guint)step;
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(shown, position);
		is_marker = message && message->kind == MESSAGE_READ_MARKER;
	}
	if (position < g_list_model_get_n_items(shown)) {
		gtk_list_view_scroll_to(GTK_LIST_VIEW(conversation->view), position, GTK_LIST_SCROLL_FOCUS, NULL);
		return GDK_EVENT_STOP;
	}
	return step > 0 && !conversation->session->is_apart && has_newest_shown(conversation->shown)
		&& focus_composer(conversation->composer);
}


/* The rows may all be new by then, and the list only takes note of the row while none of them has the keyboard */
static gboolean go_to_newest(Conversation *conversation) {
	guint count;

	jump_down(conversation);
	count = g_list_model_get_n_items(G_LIST_MODEL(conversation->shown));
	if (count > 0)
		gtk_list_view_scroll_to(GTK_LIST_VIEW(conversation->view), count - 1, GTK_LIST_SCROLL_FOCUS, NULL);
	return gtk_widget_grab_focus(conversation->view);
}


/* The list itself moves the keyboard for the other keys. A menu over the messages belongs to the list too */
static gboolean press_in_messages(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state,
	Conversation *conversation) {
	/* A line or two stay in view, so the reader finds the way */
	const double PAGE_SCREENS = 0.9;
	gboolean is_selecting = g_hash_table_size(get_selected_messages(conversation->selection)) > 0;
	guint position = find_focused_position(conversation->view);

	if (position == GTK_INVALID_LIST_POSITION)
		return GDK_EVENT_PROPAGATE;
	/* A click on the text of a message gives the keyboard to the text, and then Escape goes back as always */
	gboolean is_on_row = gtk_widget_is_focus(gtk_widget_get_focus_child(conversation->view));
	if (is_menu_key(key, state))
		return open_focused_row(conversation->view);
	switch (key) {
	case GDK_KEY_Up:
	case GDK_KEY_KP_Up:
		return step_in_messages(conversation, position, -1);
	case GDK_KEY_Down:
	case GDK_KEY_KP_Down:
		return step_in_messages(conversation, position, 1);
	case GDK_KEY_Page_Up:
	case GDK_KEY_KP_Page_Up:
		return scroll_in_message(conversation, -PAGE_SCREENS);
	case GDK_KEY_Page_Down:
	case GDK_KEY_KP_Page_Down:
		return scroll_in_message(conversation, PAGE_SCREENS);
	case GDK_KEY_End:
	case GDK_KEY_KP_End:
		return is_on_row && go_to_newest(conversation);
	case GDK_KEY_Return:
	case GDK_KEY_KP_Enter:
		return open_focused_row(conversation->view);
	case GDK_KEY_Escape:
		return is_on_row && !is_selecting && focus_composer(conversation->composer);
	default:
		return GDK_EVENT_PROPAGATE;
	}
}


/* The messages and the way down make room for the button of the message put aside, which so stays in its corner */
static void follow_aside_button(GtkRevealer *aside, GParamSpec *property, Conversation *conversation) {
	gboolean has_aside = gtk_revealer_get_reveal_child(aside);
	gboolean fades = gtk_revealer_get_transition_duration(aside) > 0;

	set_css_class(conversation->view, "gliding", fades);
	set_css_class(conversation->jump_button, "gliding", fades);
	set_css_class(conversation->mention_button, "gliding", fades);
	set_css_class(conversation->view, "has-aside", has_aside);
	set_css_class(conversation->jump_button, "raised", has_aside);
	set_css_class(conversation->mention_button, "raised", has_aside);
}


/* What the user sent is the newest message, so the view goes there, and who answers has read what is new */
static void follow_sent(gpointer data) {
	Conversation *conversation = data;

	end_return(conversation);
	end_seeking(conversation);
	if (conversation->session->is_apart) {
		show_newest(conversation);
		return;
	}
	conversation->has_answered = TRUE;
	stay_at_end(conversation);
	settle_view_soon(conversation);
}


static void compose_from_row(CrimsonMessage *message, gboolean is_edit, gpointer data) {
	Conversation *conversation = data;

	compose_about(conversation->composer, message, is_edit);
}


static void open_menu_of_selected(GtkWidget *row, double x, double y, gpointer data) {
	open_selection_menu(((Conversation *)data)->selection, row, x, y);
}


static void show_selected(gpointer data) {
	Conversation *conversation = data;
	GHashTable *selected = get_selected_messages(conversation->selection);

	gboolean is_selecting = g_hash_table_size(selected) > 0;

	mark_selected_messages(conversation->rows, selected);
	set_css_class(conversation->view, "selecting", is_selecting);
	gtk_stack_set_visible_child(GTK_STACK(conversation->header_stack), is_selecting
		? get_selection_bar(conversation->selection) : conversation->header);
}


/* The clicked line stays in place, so the view leaves the bottom unless the run ends the chat */
static void follow_run_toggle(gboolean ends_chat, gpointer data) {
	Conversation *conversation = data;

	if (!ends_chat)
		leave_bottom(conversation);
}


static void free_kept_place(gpointer data) {
	KeptPlace *place = data;

	g_free(place->event_id);
	g_free(place);
}


static void free_conversation(gpointer data) {
	Conversation *conversation = data;

	g_clear_handle_id(&conversation->returning_limit, g_source_remove);
	free_chat_place(conversation->place);
	free_message_rows(conversation->rows);
	free_composer(conversation->composer);
	free_message_selection(conversation->selection);
	g_hash_table_destroy(conversation->places);
	g_free(conversation->sought);
	g_free(conversation->new_place.event_id);
	g_free(conversation);
}


GtkWidget *create_conversation(Session *session) {
	Conversation *conversation = g_new0(Conversation, 1);
	static const MessageRowEvents ROW_EVENTS = {compose_from_row, seek_message, follow_run_toggle, open_menu_of_selected};
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	ShownMessages *shown = create_shown_messages(G_LIST_MODEL(session->messages));
	GtkSelectionModel *selection = GTK_SELECTION_MODEL(gtk_no_selection_new(G_LIST_MODEL(shown)));

	conversation->session = session;
	conversation->shown = shown;
	conversation->is_at_bottom = TRUE;
	conversation->places = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_kept_place);
	conversation->media = create_media_cache(session);
	conversation->rows = create_message_rows(session, shown, conversation->media, &ROW_EVENTS, conversation);
	conversation->composer = create_composer(session, conversation->media, follow_sent, conversation);
	conversation->view = gtk_list_view_new(selection, create_message_row_factory(conversation->rows));
	gtk_widget_add_css_class(conversation->view, "conversation");
	/* Tab goes through what is in one message, and then on to the box */
	gtk_list_view_set_tab_behavior(GTK_LIST_VIEW(conversation->view), GTK_LIST_TAB_ITEM);
	GtkEventController *keys = gtk_event_controller_key_new();
	/* A row would keep Enter for itself */
	gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
	g_signal_connect(keys, "key-pressed", G_CALLBACK(press_in_messages), conversation);
	gtk_widget_add_controller(conversation->view, keys);
	g_signal_connect(conversation->view, "realize", G_CALLBACK(start_settling), conversation);
	g_signal_connect(conversation->view, "unrealize", G_CALLBACK(end_settling), conversation);
	conversation->scroller = gtk_scrolled_window_new();
	/* A row that needs more room than there is may never widen the window */
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(conversation->scroller), GTK_POLICY_EXTERNAL,
		GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(conversation->scroller), conversation->view);
	gtk_widget_set_vexpand(conversation->scroller, TRUE);
	add_smooth_scrolling(GTK_SCROLLED_WINDOW(conversation->scroller));
	lengthen_wheel_steps(GTK_SCROLLED_WINDOW(conversation->scroller));
	conversation->adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(conversation->scroller));
	conversation->place = create_chat_place(conversation->view, conversation->adjustment);
	GtkEventController *input = gtk_event_controller_legacy_new();
	gtk_event_controller_set_propagation_phase(input, GTK_PHASE_CAPTURE);
	g_signal_connect(input, "event", G_CALLBACK(follow_input), conversation);
	g_signal_connect(conversation->adjustment, "value-changed", G_CALLBACK(follow_scrolling), conversation);
	g_signal_connect(conversation->adjustment, "changed", G_CALLBACK(follow_size), conversation);
	g_signal_connect(session->messages, "items-changed", G_CALLBACK(follow_messages), conversation);

	GtkWidget *wall = gtk_overlay_new();
	gtk_widget_add_controller(wall, input);
	scroll_from_around(GTK_SCROLLED_WINDOW(conversation->scroller), wall);
	/* Tab would go to the oldest message, which throws the view up there */
	gtk_overlay_set_child(GTK_OVERLAY(wall), crimson_focus_door_new(conversation->scroller, enter_messages, conversation));
	conversation->floating_day = create_floating_day(session, conversation->view);
	gtk_overlay_add_overlay(GTK_OVERLAY(wall), conversation->floating_day);
	conversation->jump_button = create_counting_button("go-down-symbolic", TEXT_JUMP_DOWN, G_CALLBACK(jump_down),
		conversation);
	gtk_overlay_add_overlay(GTK_OVERLAY(wall), conversation->jump_button);
	conversation->mention_button = create_counting_button("crimson-mention-symbolic", TEXT_JUMP_TO_MENTION,
		G_CALLBACK(go_to_mention), conversation);
	gtk_widget_add_css_class(conversation->mention_button, "second");
	gtk_overlay_add_overlay(GTK_OVERLAY(wall), conversation->mention_button);
	GtkWidget *aside = get_aside_button(conversation->composer);
	g_signal_connect(aside, "notify::reveal-child", G_CALLBACK(follow_aside_button), conversation);
	gtk_overlay_add_overlay(GTK_OVERLAY(wall), aside);
	conversation->waiting = create_wall_spinner();
	gtk_widget_set_can_target(conversation->waiting, FALSE);
	gtk_overlay_add_overlay(GTK_OVERLAY(wall), conversation->waiting);
	conversation->typing_faces = crimson_typing_faces_new(MESSAGE_AVATAR_SIZE, fill_typing_face, conversation);
	gtk_widget_set_margin_start(conversation->typing_faces, SPACING_TIGHT);
	gtk_overlay_add_overlay(GTK_OVERLAY(wall), conversation->typing_faces);
	gtk_box_append(GTK_BOX(box), create_pinned_bar(session, seek_pinned, conversation));
	gtk_box_append(GTK_BOX(box), wall);
	conversation->selection = create_message_selection(session, conversation->view, show_selected, conversation);
	gtk_box_append(GTK_BOX(box), get_composer_widget(conversation->composer));
	accept_dropped_files(conversation->composer, box);
	take_typing(conversation->composer, box);
	g_object_set_data_full(G_OBJECT(box), "conversation", conversation, free_conversation);
	return box;
}


static char *describe_open_chat(Session *session) {
	return g_strdup_printf("%s %s", session->open_room_id, session->open_thread_id ? session->open_thread_id : "");
}


static void keep_place(Conversation *conversation) {
	double bottom;

	if (!conversation->session->open_room_id || conversation->returning || !gtk_widget_get_mapped(conversation->view))
		return;
	CrimsonMessage *message = conversation->is_at_bottom ? NULL
		: find_lowest_message(conversation->rows, conversation->view, &bottom);
	g_autofree char *chat = describe_open_chat(conversation->session);
	if (!message) {
		g_hash_table_remove(conversation->places, chat);
		return;
	}
	KeptPlace *place = g_new(KeptPlace, 1);
	*place = (KeptPlace){g_strdup(message->event_id), bottom, FALSE};
	g_hash_table_insert(conversation->places, g_steal_pointer(&chat), place);
}


void put_chat_away(GtkWidget *widget) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");

	/* GTK moves a popover to the corner of the window as its parent hides, where KDE would fade it out */
	close_card_over(conversation->scroller);
	close_composer_offers(conversation->composer);
	keep_place(conversation);
}


void forget_account(GtkWidget *widget) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");

	end_return(conversation);
	end_seeking(conversation);
	g_hash_table_remove_all(conversation->places);
	forget_unsent(conversation->composer);
}


void go_to_message(GtkWidget *widget, const char *event_id, const char *thread_id) {
	seek_in_thread(g_object_get_data(G_OBJECT(widget), "conversation"), event_id, thread_id);
}


/* What stands above a day tells that all of it is loaded */
static guint find_loaded_day(Conversation *conversation, gint64 start) {
	const gint64 SECOND = 1000;
	GListModel *messages = G_LIST_MODEL(conversation->session->messages);
	g_autoptr(GDateTime) day = g_date_time_new_from_unix_local(start / SECOND);
	g_autoptr(GDateTime) next_day = g_date_time_add_days(day, 1);
	gint64 end = g_date_time_to_unix(next_day) * SECOND;
	guint first = conversation->session->has_all_history ? 0 : 1, count = g_list_model_get_n_items(messages);

	for (guint position = count; position-- > first;) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(messages, position);
		if (message->kind == MESSAGE_DAY && message->time >= start && message->time < end)
			return position;
	}
	return GTK_INVALID_LIST_POSITION;
}


void go_to_day(GtkWidget *widget, gint64 start) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");
	guint day = find_loaded_day(conversation, start);

	end_return(conversation);
	end_seeking(conversation);
	if (day != GTK_INVALID_LIST_POSITION) {
		show_row(conversation, day);
		return;
	}
	conversation->is_finding_day = TRUE;
	show_waiting(conversation);
	find_day(conversation->session, start);
}


void show_found_day(GtkWidget *widget, const char *event_id) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");

	end_seeking(conversation);
	if (event_id && event_id[0])
		seek(conversation, event_id, TRUE);
	else if (event_id)
		jump_down(conversation);
}


void go_to_messages(GtkWidget *widget) {
	enter_messages(g_object_get_data(G_OBJECT(widget), "conversation"));
}


void go_to_box(GtkWidget *widget) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");

	focus_composer(conversation->composer);
}


MediaCache *get_conversation_media(GtkWidget *widget) {
	return ((Conversation *)g_object_get_data(G_OBJECT(widget), "conversation"))->media;
}


void show_loaded_media(GtkWidget *widget, const char *request, GBytes *bytes) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");

	receive_media(conversation->media, request, bytes);
}


void load_failed_media(GtkWidget *widget) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");

	load_failed_pictures(conversation->media);
	load_lost_links(conversation->rows);
}


void show_loaded_link(GtkWidget *widget, const char *link) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");

	refresh_links(conversation->rows, link);
}


void show_days_again(GtkWidget *widget) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");

	refresh_message_days(conversation->rows);
}


GtkWidget *add_selection_bar(GtkWidget *widget, GtkWidget *header) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");
	GtkWidget *stack = gtk_stack_new();

	conversation->header = header;
	conversation->header_stack = stack;
	gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
	gtk_stack_add_child(GTK_STACK(stack), header);
	gtk_stack_add_child(GTK_STACK(stack), get_selection_bar(conversation->selection));
	return stack;
}


gboolean end_selection(GtkWidget *widget) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");
	gboolean had_any = g_hash_table_size(get_selected_messages(conversation->selection)) > 0;

	clear_selection(conversation->selection);
	return had_any;
}


void follow_window_activity(GtkWidget *widget) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");
	gboolean is_back = is_looked_at(conversation);

	mark_read_when_seen(conversation);
	/* What comes while the user is away gets a line of its own, but the line they can see stays, so nothing moves */
	if (!is_back && (!gtk_widget_get_mapped(conversation->view)
		|| find_first_new(conversation->rows) == GTK_INVALID_LIST_POSITION))
		move_new_line(conversation->session);
}


void show_typing(GtkWidget *widget) {
	show_typing_faces(g_object_get_data(G_OBJECT(widget), "conversation"));
}


void follow_unread(GtkWidget *widget, CrimsonRoom *room) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");
	guint unread = (guint)room->unread;

	if (conversation->session->is_apart && unread > conversation->unread) {
		conversation->unseen += unread - conversation->unread;
		show_jump_button(conversation);
	}
	conversation->unread = unread;
}


void show_senders(GtkWidget *widget, gboolean names_senders) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");

	name_senders(conversation->rows, names_senders);
}


/* Readies the view for other rows, which are the end of the chat unless it stands apart */
static void start_view(Conversation *conversation) {
	conversation->is_at_bottom = !conversation->session->is_apart;
	conversation->is_heading_down = conversation->is_going_to_end = FALSE;
	conversation->last_value = 0;
	stop_sliding(conversation->place);
	hide_floating_day(conversation->floating_day);
	show_counting_button(conversation->jump_button, FALSE, 0);
	show_counting_button(conversation->mention_button, FALSE, 0);
	set_opening_height(conversation->shown, get_height_to_fill(conversation));
	reset_message_rows(conversation->rows);
}


void show_part_of_chat(GtkWidget *widget, gboolean is_missing) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");

	if (is_missing) {
		if (conversation->is_finding_new)
			conversation->misses_new = TRUE;
		else if (conversation->sought)
			give_up_seeking(conversation);
		return;
	}
	start_view(conversation);
	if (conversation->is_at_bottom && !conversation->sought)
		see_all(conversation);
	/* The part was on its way already when the user went elsewhere */
	if (conversation->session->is_apart && !conversation->sought && !conversation->is_finding_day
		&& !conversation->is_finding_new)
		show_newest(conversation);
	show_waiting(conversation);
	settle_view_soon(conversation);
	mark_read_when_seen(conversation);
}


/* Out of sight until the place that the chat opens at is there */
static void hide_view(Conversation *conversation) {
	conversation->is_at_bottom = FALSE;
	/* The space over a chat shorter than the view would count as part of this one */
	go_to_place(conversation->place, 0);
	gtk_widget_set_opacity(conversation->view, 0);
}


void expect_new_messages(GtkWidget *widget, guint count) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");

	conversation->unread = conversation->unseen = count;
	/* The user goes elsewhere in the chat */
	if (conversation->returning || conversation->sought || conversation->is_finding_day)
		return;
	conversation->is_finding_new = TRUE;
	hide_view(conversation);
}


void show_new_conversation(GtkWidget *widget) {
	const guint LONGEST_WAIT_MS = 500;
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");
	g_autofree char *chat = describe_open_chat(conversation->session);

	end_return(conversation);
	/* What the last chat still looked for ended with it */
	forget_sought(conversation);
	conversation->is_held = conversation->misses_new = FALSE;
	start_view(conversation);
	see_all(conversation);
	conversation->unread = 0;
	conversation->returning = g_hash_table_lookup(conversation->places, chat);
	if (conversation->returning) {
		hide_view(conversation);
		conversation->sought = g_strdup(conversation->returning->event_id);
		conversation->returning_limit = g_timeout_add_once(LONGEST_WAIT_MS, show_early, conversation);
	}
	show_waiting(conversation);
	clear_selection(conversation->selection);
	clear_media_cache(conversation->media);
	reset_composer(conversation->composer);
	crimson_typing_faces_clear(CRIMSON_TYPING_FACES(conversation->typing_faces));
	show_typing_faces(conversation);
}


void show_draft(GtkWidget *widget, const Draft *draft) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");

	show_composer_draft(conversation->composer, draft);
}


void show_history(GtkWidget *widget) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");

	show_waiting(conversation);
	follow_part_end(conversation);
	if (conversation->returning_limit)
		settle_view_soon(conversation);
}


Attachments *get_attachments_of(GtkWidget *widget) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");

	return get_attachments(conversation->composer);
}


void return_words(GtkWidget *widget, const Draft *returned) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");

	take_words_back(conversation->composer, returned);
}


void show_upload(GtkWidget *widget, CrimsonMessage *message) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");

	refresh_upload(conversation->rows, message);
}


void show_readers(GtkWidget *widget, gboolean is_first) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");

	refresh_readers(conversation->rows, conversation->view, is_first);
}


void show_seen_sign(GtkWidget *widget) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");

	refresh_seen_sign(conversation->rows);
}


void show_rights(GtkWidget *widget) {
	Conversation *conversation = g_object_get_data(G_OBJECT(widget), "conversation");

	show_writing_right(conversation->composer);
	refresh_rights(conversation->rows);
}
