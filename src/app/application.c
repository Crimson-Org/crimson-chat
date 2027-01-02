#include <string.h>

#include <adwaita.h>
#include <gtksourceview/gtksource.h>

#include "app/application.h"
#include "app/fonts.h"
#include "app/preferences.h"
#include "app/sounds.h"
#include "common/app/autostart.h"
#include "common/app/desktop-notices.h"
#include "common/app/desktop-quiet.h"
#include "common/themes/themes.h"
#include "lang/en.h"
#include "media/avatars.h"
#include "session/session.h"
#include "spelling/languages.h"
#include "voice/ring.h"
#include "voice/media-devices.h"
#include "wall/chat-wall.h"
#include "widgets/hand-cursor.h"
#include "window/window.h"

static Session *session;
/* Set by the login entry, so the first start stays in the tray */
static gboolean starts_hidden;
/* Ends the wait for files that are still read when the user quits, or 0 */
static guint quit_limit;


static void follow_session(Session *changed, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_session(window);
}


static void follow_sign_in_failure(Session *changed, const char *reason, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_sign_in_failure(window, reason);
}


static void follow_notice(Session *changed, const char *text, const char *room_id, gpointer data) {
	Window *window = get_main_window();

	if (!window)
		return;
	if (room_id)
		show_sent_toast(window, text, room_id);
	else
		show_toast(window, text);
}


static void follow_membership_failure(Session *changed, const char *room_id, const char *reason, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_membership_failure(window, room_id, reason);
}


static void follow_started_chat(Session *changed, const char *person, const char *room_id, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_started_chat(window, person, room_id);
}


static void follow_recovery(Session *changed, const char *reason, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_recovery_result(window, reason);
}


static void follow_recovery_key(Session *changed, const char *key, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_recovery_key(window, key);
}


static void follow_notify(Session *changed, const Notice *notice, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_notice(window, notice);
}


static void follow_blocked_message(Session *changed, const char *room_id, const char *reason, gpointer data) {
	show_blocked_message(room_id, reason);
}


static void follow_message_link(Session *changed, const char *link, const char *message, gpointer data) {
	Window *window = get_main_window();

	if (window)
		copy_message_link(window, link, message);
}


static void follow_loaded_dictionary(Session *changed, const char *language, gboolean is_loaded, gpointer data) {
	follow_dictionary(language, is_loaded);
}


static void follow_verification(Session *changed, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_verification(window);
}


static void follow_page(Session *changed, const char *uri, gpointer data) {
	Window *window = get_main_window();

	if (window)
		open_web_page(window, uri);
}


static void follow_notification_rules(Session *changed, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_notification_rules(window);
}


static void follow_media(Session *changed, const char *request, GBytes *bytes, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_media_of_chat(window, request, bytes);
}


static void follow_link(Session *changed, const char *link, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_link_of_chat(window, link);
}


static void follow_draft(Session *changed, const Draft *draft, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_draft_of_chat(window, draft);
}


static void follow_access(Session *changed, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_chat_access(window);
}


static void follow_history(Session *changed, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_history_in_chat(window);
}


static void follow_new_messages(Session *changed, guint count, gpointer data) {
	Window *window = get_main_window();

	if (window)
		expect_new_messages_in_chat(window, count);
}


static void follow_part(Session *changed, gboolean is_missing, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_part_in_chat(window, is_missing);
}


static void follow_found_day(Session *changed, const char *event_id, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_day_in_chat(window, event_id);
}


static void follow_upload(Session *changed, CrimsonMessage *message, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_upload_in_chat(window, message);
}


static void follow_readers(Session *changed, gboolean is_first, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_readers_in_chat(window, is_first);
}


static void finish_quitting(gpointer application) {
	quit_limit = 0;
	stop_session(session);
	g_application_quit(application);
}


/* The window and tray icon go first, and the engine stops once the display has seen them leave and the files that the
 * user just sent are read */
static void quit(GApplication *application) {
	const guint LONGEST_WAIT_SECONDS = 30;
	Window *window = get_main_window();

	if (window)
		withdraw_window(window);
	if (window && has_sent_files_left(window))
		quit_limit = g_timeout_add_seconds_once(LONGEST_WAIT_SECONDS, finish_quitting, application);
	else
		g_idle_add_once(finish_quitting, application);
}


static void follow_sent_file(Session *changed, gint64 number, gboolean is_done, gpointer data) {
	Window *window = get_main_window();

	if (!window)
		return;
	let_sent_file_of_chat_go(window, number, is_done);
	if (!quit_limit || has_sent_files_left(window))
		return;
	g_clear_handle_id(&quit_limit, g_source_remove);
	g_idle_add_once(finish_quitting, g_application_get_default());
}


static void follow_returned_words(Session *changed, const Draft *returned, gpointer data) {
	Window *window = get_main_window();

	if (window)
		return_words_to_chat(window, returned);
}


static void follow_rights(Session *changed, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_rights_in_chat(window);
}


static void follow_call(Session *changed, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_call_of_user(window);
}


static void follow_missed_call(Session *changed, CrimsonRoom *caller, gpointer data) {
	tell_missed_call(caller);
}


static void follow_created_room(Session *changed, const char *room_id, const char *space_id, gboolean is_space,
	const char *reason, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_created_room(window, room_id, space_id, is_space, reason);
}


static void follow_lost_chat(Session *changed, const LostChat *lost, gpointer data) {
	Window *window = get_main_window();

	if (window)
		close_lost_chat(window, lost);
}


static void follow_seen_notice(Session *changed, const char *room_id, const char *thread_id, gpointer data) {
	withdraw_thread_notice(room_id, thread_id);
}


static void follow_found_chat(Session *changed, const FoundChat *found, gpointer data) {
	Window *window = get_main_window();

	if (window)
		show_found_chat(window, found);
}


static void follow_failed_preview(Session *changed, gpointer data) {
	Window *window = get_main_window();

	if (window)
		close_preview(window);
}


static void activate(GApplication *application) {
	/* How long a start at login waits for the panel to take the tray icon before the window shows minimized */
	const guint TRAY_WAIT_SECONDS = 60;
	Window *window = get_main_window();
	gboolean stays_hidden = !window && starts_hidden;

	if (!window)
		window = create_window(GTK_APPLICATION(application), session);
	if (stays_hidden) {
		share_presence(session);
		wait_for_window_tray(window, TRAY_WAIT_SECONDS);
	} else {
		present_window(window);
	}
}


static int handle_options(GApplication *application, GVariantDict *options) {
	const int CARRY_ON = -1;

	starts_hidden = g_variant_dict_contains(options, HIDDEN_FLAG);
	return CARRY_ON;
}


/* matrix: and matrix.to links open the room or person they name */
static void open_links(GApplication *application, GFile **files, int count, const char *hint) {
	activate(application);
	for (int index = 0; index < count; index++) {
		g_autofree char *link = g_file_get_uri(files[index]);
		open_matrix_link(get_main_window(), link);
	}
}


static void show_window(GSimpleAction *action, GVariant *parameter, gpointer application) {
	activate(application);
}


static void open_chat(GSimpleAction *action, GVariant *parameter, gpointer application) {
	activate(application);
	open_listed_chat(get_main_window(), g_variant_get_string(parameter, NULL));
}


/* The button of a notification, which leaves the window as it is */
static void mark_read_in_background(GSimpleAction *action, GVariant *parameter, gpointer application) {
	Window *window = get_main_window();

	if (window)
		mark_chat_read(window, g_variant_get_string(parameter, NULL));
}


static void answer_call(GSimpleAction *action, GVariant *parameter, gpointer application) {
	Window *window = get_main_window();

	if (window)
		answer_ring(window);
}


static void decline_call(GSimpleAction *action, GVariant *parameter, gpointer application) {
	decline_ring(session);
}


/* The field of a notification. KDE also sends one that was left empty */
static void reply_in_background(GSimpleAction *action, GVariant *parameter, gpointer application) {
	Window *window = get_main_window();
	g_autoptr(GVariant) message = NULL;
	const char *room_id, *thread_id, *event_id, *text;

	g_variant_get(parameter, "(v&s)", &message, &text);
	if (!window || !g_variant_is_of_type(message, G_VARIANT_TYPE("(sss)")) || !text[strspn(text, " \n\t")])
		return;
	g_variant_get(message, "(&s&s&s)", &room_id, &thread_id, &event_id);
	send_notice_reply(window, room_id, thread_id, event_id, text);
}


static void step_font_size(GSimpleAction *action, GVariant *step, gpointer data) {
	GtkAdjustment *size = get_font_size();

	gtk_adjustment_set_value(size, gtk_adjustment_get_value(size) + g_variant_get_int32(step));
}


static void reset_font_size(GSimpleAction *action, GVariant *parameter, gpointer data) {
	gtk_adjustment_set_value(get_font_size(), FIRST_FONT_SIZE);
}


static void follow_system_accent(AdwStyleManager *manager, GParamSpec *spec, gpointer data) {
	apply_wall_choice();
}


static void follow_theme(gboolean has_read_files, gpointer data) {
	apply_wall_choice();
}


/* A library that makes a basic type of its own takes the next free ID, and two that do so at the same moment take the same
 * one, which ends the app. So GTK makes all of its own before GStreamer and Enchant start in their threads, and Enchant
 * waits for GStreamer */
static void claim_type_ids(void) {
	g_type_ensure(GDK_TYPE_EVENT);
	g_type_ensure(GSK_TYPE_RENDER_NODE);
	g_type_ensure(GTK_TYPE_EXPRESSION);
}


static void start_up(GApplication *application) {
	static const SessionEvents EVENTS = {
		.changed = follow_session,
		.sign_in_failed = follow_sign_in_failure,
		.notice = follow_notice,
		.membership_failed = follow_membership_failure,
		.chat_started = follow_started_chat,
		.chat_lost = follow_lost_chat,
		.notice_seen = follow_seen_notice,
		.recovery_finished = follow_recovery,
		.recovery_key = follow_recovery_key,
		.notify = follow_notify,
		.message_blocked = follow_blocked_message,
		.message_link = follow_message_link,
		.verification_changed = follow_verification,
		.open_page = follow_page,
		.notifications_changed = follow_notification_rules,
		.media_loaded = follow_media,
		.link_loaded = follow_link,
		.draft_loaded = follow_draft,
		.history_loaded = follow_history,
		.new_messages_expected = follow_new_messages,
		.part_shown = follow_part,
		.day_found = follow_found_day,
		.upload_moved = follow_upload,
		.readers_moved = follow_readers,
		.file_left = follow_sent_file,
		.words_returned = follow_returned_words,
		.rights_changed = follow_rights,
		.call_changed = follow_call,
		.call_missed = follow_missed_call,
		.access_changed = follow_access,
		.room_created = follow_created_room,
		.chat_found = follow_found_chat,
		.preview_failed = follow_failed_preview,
		.dictionary_loaded = follow_loaded_dictionary,
	};
	static const GActionEntry ENTRIES[] = {
		{"show", show_window, NULL, NULL, NULL, {0}},
		{"open-chat", open_chat, "s", NULL, NULL, {0}},
		{"mark-chat-read", mark_read_in_background, "s", NULL, NULL, {0}},
		{"answer-call", answer_call, "s", NULL, NULL, {0}},
		{"decline-call", decline_call, "s", NULL, NULL, {0}},
		{"reply-in-chat", reply_in_background, "(vs)", NULL, NULL, {0}},
		{"step-font-size", step_font_size, "i", NULL, NULL, {0}},
		{"reset-font-size", reset_font_size, NULL, NULL, NULL, {0}},
	};

	gtk_source_init();
	load_app_font();
	apply_font_choice();
	watch_themes(follow_theme, NULL);
	g_signal_connect(adw_style_manager_get_default(), "notify::accent-color-rgba", G_CALLBACK(follow_system_accent), NULL);
	apply_app_look(&get_preferences()->look);
	show_hand_over_clickable();
	/* The login entry follows the program wherever it runs from now */
	apply_autostart(get_preferences()->starts_at_login);
	claim_type_ids();
	session = create_session(&EVENTS, NULL);
	start_avatars(session);
	start_spelling(session);
	prepare_sounds();
	prepare_media_devices();
	prepare_desktop_notices();
	watch_desktop_quiet();
	/* A menu that closes gives the focus back to the message, whose text would all be marked */
	g_object_set(gtk_settings_get_default(), "gtk-label-select-on-focus", FALSE, NULL);
	g_action_map_add_action_entries(G_ACTION_MAP(application), ENTRIES, G_N_ELEMENTS(ENTRIES), application);
}


/* The first thing that the app needs of its preferences */
static const char *read_language(void) {
	load_preferences();
	return get_preferences()->language;
}


static const Shortcut SHORTCUTS[] = {
	{"window.close", {"<Control>w", NULL}},
	{"win.go-back", {"<Alt>Left", NULL}},
	{"win.find", {"<Control>f", NULL}},
	{"win.search", {"<Control>k", NULL}},
	{"win.search-messages", {"<Control><Shift>f", NULL}},
	{"win.go-to-messages", {"<Control>Up", NULL}},
	{"win.show-members", {"F9", NULL}},
	{"win.step-chat(-1)", {"<Alt>Up", "<Control>Page_Up", NULL}},
	{"win.step-chat(1)", {"<Alt>Down", "<Control>Page_Down", NULL}},
	{"win.settings", {"<Control>comma", NULL}},
	{"app.step-font-size(1)", {"<Control>plus", "<Control>equal", "<Control>KP_Add", NULL}},
	{"app.step-font-size(-1)", {"<Control>minus", "<Control>KP_Subtract", NULL}},
	{"app.reset-font-size", {"<Control>0", "<Control>KP_0", NULL}},
	{"win.show-shortcuts", {"F1", NULL}},
};

static const GOptionEntry OPTIONS[] = {
	{HIDDEN_FLAG, 0, 0, G_OPTION_ARG_NONE, NULL, TEXT_HIDDEN_OPTION, NULL},
	{NULL, 0, 0, 0, NULL, NULL, NULL},
};

const ApplicationSetup APPLICATION_SETUP = {
	.identity = {"io.github.CrimsonOrg.CrimsonChat", TEXT_APPLICATION_NAME, "crimson-chat", APPLICATION_VERSION},
	.website = "https://crimson-org.github.io/crimson-chat",
	.start_up = start_up,
	.activate = activate,
	.open = open_links,
	.handle_options = handle_options,
	.options = OPTIONS,
	.parameter_summary = TEXT_LINKS_OPTION,
	.quit = quit,
	.read_language = read_language,
	.shortcuts = SHORTCUTS,
	.shortcut_count = G_N_ELEMENTS(SHORTCUTS),
};
