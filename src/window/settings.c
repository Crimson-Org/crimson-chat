#include <adwaita.h>

#include "app/fonts.h"
#include "app/preferences.h"
#include "app/sounds.h"
#include "common/app/autostart.h"
#include "common/app/language.h"
#include "common/app/startup.h"
#include "common/themes/themes.h"
#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "media/avatars.h"
#include "rooms/room-row.h"
#include "spelling/languages.h"
#include "voice/voice-setup.h"
#include "wall/chat-wall.h"
#include "widgets/copied-text.h"
#include "widgets/listed-group.h"
#include "widgets/questions.h"
#include "widgets/setting-rows.h"
#include "window/change-password.h"
#include "window/customize-row.h"
#include "window/devices.h"
#include "window/font-rows.h"
#include "window/identity-editor.h"
#include "window/overlay-page.h"
#include "window/settings.h"
#include "window/spelling-page.h"
#include "window/wall-sample.h"

struct Settings {
	Session *session;
	RecoveryPrompt *recovery;
	/* The dialog while it is open, or NULL */
	AdwDialog *dialog;
	IdentityEditor *editor;
	/* The dialog has the pages of an account */
	gboolean has_account;
	/* What the page of the theme holds, to fill it anew after a reset */
	AdwPreferencesPage *theme_page;
	GtkWidget *theme_groups[3], *sample, *customize;
	GtkWidget *account, *manage, *password, *old_messages, *unlock_button, *key_button;
	GtkWidget *pictures_group, *previews, *invite_pictures, *invites_group, *takes_invites, *blocked_group;
	/* What notifies on every device, which hides while signed out and follows the server */
	GtkWidget *rules_group, *direct, *groups, *own_mentions, *everyone_mentions, *invites;
	/* The rows made for each keyword and for each chat with its own notifications, which come and go */
	GtkWidget *keywords_group, *chats_group;
	GPtrArray *keyword_rows, *chat_rows;
	/* The rows follow the server rather than the user, so they ask for nothing */
	gboolean is_showing;
};

typedef struct {
	const char *title, *icon;
	void (*fill)(Settings *settings, AdwPreferencesPage *page);
	gboolean needs_account;
} PageKind;


static void click_unlock(GtkButton *button, Settings *settings) {
	open_unlock_guide(settings->recovery, GTK_WIDGET(settings->dialog));
}


static void click_show_key(GtkButton *button, Settings *settings) {
	request_recovery_key(settings->session);
}


/* All of the pages at once would hold up the window, so each is filled when it first shows */
static void fill_page(GtkWidget *page, Settings *settings) {
	g_autofree PageKind *kind = g_object_steal_data(G_OBJECT(page), "kind");

	if (!kind || !settings->dialog)
		return;
	kind->fill(settings, ADW_PREFERENCES_PAGE(page));
	update_settings(settings);
	update_notification_settings(settings);
}


static void add_page(Settings *settings, const PageKind *kind) {
	AdwPreferencesPage *page = ADW_PREFERENCES_PAGE(adw_preferences_page_new());

	adw_preferences_page_set_title(page, kind->title);
	adw_preferences_page_set_icon_name(page, kind->icon);
	g_object_set_data_full(G_OBJECT(page), "kind", g_memdup2(kind, sizeof(PageKind)), g_free);
	g_signal_connect(page, "map", G_CALLBACK(fill_page), settings);
	adw_preferences_dialog_add(ADW_PREFERENCES_DIALOG(settings->dialog), page);
}


static GtkWidget *add_group(AdwPreferencesPage *page, const char *title, const char *description) {
	GtkWidget *group = adw_preferences_group_new();

	if (title)
		adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(group), title);
	adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(group), description);
	adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(group));
	return group;
}


static GtkWidget *add_switch(GtkWidget *group, const char *title, const char *subtitle, gboolean is_on) {
	GtkWidget *row = create_switch_row(title, subtitle, is_on);

	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
	return row;
}


/* A switch for a choice of this computer, which is kept at once */
static GtkWidget *add_choice(GtkWidget *group, const char *title, const char *subtitle, gboolean *choice) {
	GtkWidget *row = create_kept_switch_row(title, subtitle, choice, NULL);

	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
	return row;
}


static void save_look(gpointer data) {
	apply_app_look(&get_preferences()->look);
	save_preferences();
}


static void refresh_window(GtkWidget *row) {
	gtk_widget_activate_action(row, "win.refresh", NULL);
}


static void follow_tray_dot(AdwComboRow *row, GParamSpec *spec, Settings *settings) {
	get_preferences()->tray_dot = (TrayDot)adw_combo_row_get_selected(row);
	save_preferences();
	refresh_window(GTK_WIDGET(row));
}


static void follow_seen_sign(AdwComboRow *row, GParamSpec *spec, Settings *settings) {
	get_preferences()->seen_sign = (SeenSign)adw_combo_row_get_selected(row);
	save_preferences();
	refresh_window(GTK_WIDGET(row));
}


static void follow_login(AdwSwitchRow *row, GParamSpec *spec, gpointer data) {
	apply_autostart(get_preferences()->starts_at_login);
}


static void follow_skin_color(AdwComboRow *row, GParamSpec *spec, Settings *settings) {
	get_preferences()->skin_tone = (int)adw_combo_row_get_selected(row);
	save_preferences();
	show_sample_emoji(settings->sample);
}


static void add_skin_color(GtkWidget *group, Settings *settings) {
	/* In the order of the skin tones of every emoji */
	static const char *const COLORS[] = {"👋", "👋🏻", "👋🏼", "👋🏽", "👋🏾", "👋🏿", NULL};
	int chosen = get_preferences()->skin_tone;
	GtkWidget *row = create_combo_row(TEXT_SKIN_COLOR, COLORS, chosen == NO_SKIN_TONE ? 0 : (guint)chosen);

	g_signal_connect(row, "notify::selected", G_CALLBACK(follow_skin_color), settings);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
}


static void fill_theme_page(Settings *settings, AdwPreferencesPage *page);


static void use_first_theme(const char *text, gpointer data) {
	Settings *settings = data;

	reset_theme();
	forget_wall_pictures();
	apply_font_choice();
	apply_app_look(&get_preferences()->look);
	if (!settings->theme_page)
		return;
	for (guint index = 0; index < G_N_ELEMENTS(settings->theme_groups); index++)
		adw_preferences_page_remove(settings->theme_page, ADW_PREFERENCES_GROUP(settings->theme_groups[index]));
	fill_theme_page(settings, settings->theme_page);
}


static void click_reset_theme(AdwButtonRow *row, Settings *settings) {
	const Question question = {.title = TEXT_RESET_THEME_TITLE, .description = TEXT_RESET_THEME_DESCRIPTION,
		.accept = TEXT_RESET};

	ask_question(GTK_WIDGET(settings->dialog), &question, use_first_theme, settings, NULL);
}


static GtkWidget *create_reset_group(Settings *settings) {
	GtkWidget *group = adw_preferences_group_new();
	GtkWidget *row = adw_button_row_new();

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), TEXT_RESET_THEME);
	g_signal_connect(row, "activated", G_CALLBACK(click_reset_theme), settings);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
	return group;
}


static GtkWidget *create_sample_group(Settings *settings) {
	GtkWidget *group = adw_preferences_group_new();

	settings->sample = create_wall_sample();
	add_wall_sample(ADW_PREFERENCES_GROUP(group), settings->sample);
	return group;
}


static GtkWidget *create_look_group(Settings *settings) {
	const AppLookTexts TEXTS = {TEXT_STYLE, TEXT_FOLLOW_SYSTEM, TEXT_LIGHT, TEXT_DARK, TEXT_LIGHT_THEME,
		TEXT_DARK_THEME};
	GtkWidget *group = adw_preferences_group_new();

	add_app_look_rows(group, &get_preferences()->look, &TEXTS, save_look, NULL);
	settings->customize = create_customize_row();
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), settings->customize);
	add_font_rows(ADW_PREFERENCES_GROUP(group));
	add_skin_color(group, settings);
	return group;
}


static void follow_theme(gboolean has_read_files, gpointer data) {
	Settings *settings = data;

	if (settings->theme_page)
		update_customize_row(settings->customize);
}


static void fill_theme_page(Settings *settings, AdwPreferencesPage *page) {
	GtkWidget *groups[] = {create_sample_group(settings), create_look_group(settings), create_reset_group(settings)};

	settings->theme_page = page;
	for (guint index = 0; index < G_N_ELEMENTS(groups); index++) {
		settings->theme_groups[index] = groups[index];
		adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(groups[index]));
	}
}


/* A row that opens something, as its icon shows */
static GtkWidget *add_opening_row(AdwPreferencesGroup *group, const char *title, const char *icon, GCallback activated,
	Settings *settings) {
	GtkWidget *row = create_opening_row(title, icon);

	g_signal_connect(row, "activated", activated, settings);
	adw_preferences_group_add(group, row);
	return row;
}


static void show_spelling(GtkWidget *row) {
	g_autofree char *spelling = describe_spelling();

	adw_action_row_set_subtitle(ADW_ACTION_ROW(row), spelling);
}


/* The row says what the languages do while the settings are open, and also when the page that it opens closes */
static void follow_spelling(GtkWidget *row) {
	GPtrArray *languages = get_languages();

	for (guint index = 0; index < languages->len; index++)
		g_signal_connect_object(g_ptr_array_index(languages, index), "changed", G_CALLBACK(show_spelling), row,
			G_CONNECT_SWAPPED);
	g_signal_connect(row, "map", G_CALLBACK(show_spelling), NULL);
	show_spelling(row);
}


static void open_spelling(AdwActionRow *row, Settings *settings) {
	adw_preferences_dialog_push_subpage(ADW_PREFERENCES_DIALOG(settings->dialog), create_spelling_page());
}


/* The texts of the windows are written as they open, so another language needs a new start */
static void offer_restart(GtkWidget *restart) {
	gtk_widget_set_visible(restart, !g_str_equal(get_preferences()->language, get_started_language()));
}


static void click_restart(AdwButtonRow *row, gpointer data) {
	restart_application();
}


static void follow_language(AdwComboRow *row, GParamSpec *spec, GtkWidget *restart) {
	Preferences *preferences = get_preferences();
	GStrv codes = g_object_get_data(G_OBJECT(row), "codes");

	g_free(preferences->language);
	preferences->language = g_strdup(codes[adw_combo_row_get_selected(row)]);
	save_preferences();
	offer_restart(restart);
}


/* Each language by its own name, so its speakers find it in any other */
static void add_language(AdwPreferencesPage *page) {
	g_auto(GStrv) languages = list_program_languages(get_application_identity()->slug);
	g_autoptr(GStrvBuilder) codes = g_strv_builder_new(), names = g_strv_builder_new();
	guint chosen = 0;

	g_strv_builder_add(codes, LANGUAGE_OF_COMPUTER);
	g_strv_builder_add(names, TEXT_FOLLOW_SYSTEM);
	for (guint index = 0; languages[index]; index++) {
		g_strv_builder_add(codes, languages[index]);
		g_strv_builder_take(names, name_language(languages[index]));
		if (g_str_equal(languages[index], get_preferences()->language))
			chosen = index + 1;
	}
	g_auto(GStrv) titles = g_strv_builder_end(names);
	GtkWidget *row = create_combo_row(TEXT_LANGUAGE, (const char *const *)titles, chosen);
	GtkWidget *restart = adw_button_row_new(), *group = add_group(page, NULL, NULL);
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(restart), TEXT_RESTART_FOR_LANGUAGE);
	g_signal_connect(restart, "activated", G_CALLBACK(click_restart), NULL);
	offer_restart(restart);
	g_object_set_data_full(G_OBJECT(row), "codes", g_strv_builder_end(codes), (GDestroyNotify)g_strfreev);
	g_signal_connect(row, "notify::selected", G_CALLBACK(follow_language), restart);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), restart);
}


static void fill_general_page(Settings *settings, AdwPreferencesPage *page) {
	const char *const TRAY_DOTS[] = {TEXT_TRAY_DOT_NOTHING, TEXT_TRAY_DOT_WANTED, TEXT_TRAY_DOT_ANY, NULL};
	const char *const SEEN_SIGNS[] = {TEXT_SEEN_CHECKS, TEXT_SEEN_PICTURES, TEXT_SEEN_PICTURES_IN_ROOMS, NULL};
	const struct {
		const char *title, *detail;
	} CHANGES[CHANGE_KINDS] = {
		[CHANGE_MEMBERS] = {TEXT_SHOWN_MEMBERS, NULL},
		[CHANGE_NAMES] = {TEXT_SHOWN_NAMES, NULL},
		[CHANGE_PICTURES] = {TEXT_SHOWN_PICTURES, NULL},
		[CHANGE_CHAT] = {TEXT_SHOWN_ROOM, NULL},
		[CHANGE_PINS] = {TEXT_SHOWN_PINS, NULL},
		[CHANGE_SETTINGS] = {TEXT_SHOWN_SETTINGS, NULL},
		[CHANGE_DELETED] = {TEXT_SHOWN_DELETED, TEXT_SHOWN_DELETED_DETAIL},
	};
	Preferences *preferences = get_preferences();

	add_language(page);
	GtkWidget *chats = add_group(page, TEXT_CHATS_GROUP, NULL);
	add_choice(chats, TEXT_ENTER_SENDS, TEXT_ENTER_SENDS_DETAIL, &preferences->enter_sends);
	GtkWidget *seen = create_combo_row(TEXT_SEEN_SIGN, SEEN_SIGNS, preferences->seen_sign);
	g_signal_connect(seen, "notify::selected", G_CALLBACK(follow_seen_sign), settings);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(chats), seen);
	GtkWidget *spelling = add_opening_row(ADW_PREFERENCES_GROUP(chats), TEXT_SPELL_CHECK, "go-next-symbolic",
		G_CALLBACK(open_spelling), settings);
	follow_spelling(spelling);
	GtkWidget *low_priority = add_choice(chats, TEXT_LOW_PRIORITY_ROW, NULL, &preferences->shows_low_priority_row);
	g_signal_connect(low_priority, "notify::active", G_CALLBACK(refresh_window), NULL);
	GtkWidget *more_rooms = add_choice(chats, TEXT_HIDE_MORE_ROOMS, TEXT_HIDE_MORE_ROOMS_DETAIL, &preferences->hides_more_rooms);
	g_signal_connect(more_rooms, "notify::active", G_CALLBACK(refresh_window), NULL);
	GtkWidget *tray = add_group(page, TEXT_TRAY, NULL);
	add_choice(tray, TEXT_CLOSE_TO_TRAY, NULL, &preferences->closes_to_tray);
	GtkWidget *login = add_choice(tray, TEXT_START_AT_LOGIN, NULL, &preferences->starts_at_login);
	g_signal_connect(login, "notify::active", G_CALLBACK(follow_login), NULL);
	GtkWidget *dot = create_combo_row(TEXT_TRAY_DOT, TRAY_DOTS, preferences->tray_dot);
	g_signal_connect(dot, "notify::selected", G_CALLBACK(follow_tray_dot), settings);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(tray), dot);
	GtkWidget *changes = add_group(page, TEXT_SHOWN_CHANGES, NULL);
	for (guint kind = 0; kind < CHANGE_KINDS; kind++) {
		GtkWidget *row = add_choice(changes, CHANGES[kind].title, CHANGES[kind].detail,
			&preferences->shows_changes[kind]);
		g_signal_connect_swapped(row, "notify::active", G_CALLBACK(show_chosen_changes), settings->session);
	}
}


/* The sounds one row lists: silence, those of the app and the files the user chose, and after them the way to choose
 * a file */
typedef struct {
	char **choice;
	GPtrArray *sounds;
} SoundRow;


/* A sound in the app's resources, by the name of its file */
typedef struct {
	const char *name, *title;
} AppSound;


static void free_sound_row(gpointer data) {
	SoundRow *listed = data;

	g_ptr_array_unref(listed->sounds);
	g_free(listed);
}


/* Selects the chosen sound, and lists it first when it is a file that is not there yet. The list never changes at the
 * selected line or while a line is being picked, since GTK then loops forever */
static void show_sound(AdwComboRow *row, SoundRow *listed) {
	const char *chosen = *listed->choice;
	guint index;

	if (!g_ptr_array_find_with_equal_func(listed->sounds, chosen, g_str_equal, &index)) {
		g_autofree char *name = g_path_get_basename(chosen);
		const char *const titles[] = {name, NULL};
		index = listed->sounds->len;
		gtk_string_list_splice(GTK_STRING_LIST(adw_combo_row_get_model(row)), index, 0, titles);
		g_ptr_array_add(listed->sounds, g_strdup(chosen));
	}
	adw_combo_row_set_selected(row, index);
}


static void use_sound(SoundRow *listed, const char *sound) {
	g_free(*listed->choice);
	*listed->choice = g_strdup(sound);
	save_preferences();
	play_sound(*listed->choice);
}


static void use_own_sound(GObject *dialog, GAsyncResult *result, gpointer data) {
	g_autoptr(AdwComboRow) row = data;
	SoundRow *listed = g_object_get_data(G_OBJECT(row), "sounds");
	g_autoptr(GError) error = NULL;
	g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(dialog), result, &error);
	g_autofree char *path = file ? g_file_get_path(file) : NULL;

	if (error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
		g_warning("the file dialog failed: %s", error->message);
	/* Leaves the line that opened the dialog, so the file can be listed above it */
	show_sound(row, listed);
	if (path) {
		use_sound(listed, path);
		show_sound(row, listed);
	}
}


static void ask_for_sound(AdwComboRow *row) {
	g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
	g_autoptr(GtkFileFilter) filter = gtk_file_filter_new();
	GtkRoot *window = gtk_widget_get_root(GTK_WIDGET(row));

	gtk_file_filter_add_mime_type(filter, "audio/*");
	gtk_file_dialog_set_default_filter(dialog, filter);
	gtk_file_dialog_set_title(dialog, TEXT_SOUND_CHOOSE_TITLE);
	gtk_file_dialog_open(dialog, GTK_IS_WINDOW(window) ? GTK_WINDOW(window) : NULL, NULL, use_own_sound,
		g_object_ref(row));
}


/* A picked sound plays at once, so the user hears what they pick */
static void follow_sound(AdwComboRow *row, GParamSpec *spec, SoundRow *listed) {
	guint selected = adw_combo_row_get_selected(row);

	if (selected == listed->sounds->len)
		ask_for_sound(row);
	else if (!g_str_equal(listed->sounds->pdata[selected], *listed->choice))
		use_sound(listed, listed->sounds->pdata[selected]);
}


static void click_play(GtkButton *button, SoundRow *listed) {
	play_sound(*listed->choice);
}


/* The app's sounds end with one that has no name */
static GtkWidget *add_sound_row(GtkWidget *group, const char *title, char **choice, const AppSound *sounds) {
	g_autoptr(GStrvBuilder) builder = g_strv_builder_new();
	SoundRow *listed = g_new0(SoundRow, 1);

	listed->choice = choice;
	listed->sounds = g_ptr_array_new_with_free_func(g_free);
	g_ptr_array_add(listed->sounds, g_strdup(""));
	g_strv_builder_add(builder, TEXT_SOUND_NONE);
	for (; sounds->name; sounds++) {
		g_ptr_array_add(listed->sounds, g_strdup(sounds->name));
		g_strv_builder_add(builder, sounds->title);
	}
	g_strv_builder_add(builder, TEXT_SOUND_CHOOSE);
	g_auto(GStrv) titles = g_strv_builder_end(builder);
	GtkWidget *row = create_combo_row(title, (const char *const *)titles, 0);
	g_object_set_data_full(G_OBJECT(row), "sounds", listed, free_sound_row);
	show_sound(ADW_COMBO_ROW(row), listed);
	g_signal_connect(row, "notify::selected", G_CALLBACK(follow_sound), listed);
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), create_icon_button("media-playback-start-symbolic", TEXT_SOUND_PLAY,
		G_CALLBACK(click_play), listed));
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
	return row;
}


static void follow_kind(AdwSwitchRow *row, GParamSpec *spec, Settings *settings) {
	if (!settings->is_showing)
		set_kind_notifies(settings->session, GTK_WIDGET(row) == settings->direct, adw_switch_row_get_active(row));
}


static void follow_occasion(AdwSwitchRow *row, GParamSpec *spec, Settings *settings) {
	if (!settings->is_showing)
		set_occasion_notifies(settings->session, g_object_get_data(G_OBJECT(row), "occasion"),
			adw_switch_row_get_active(row));
}


static GtkWidget *add_occasion(Settings *settings, const char *title, const char *subtitle, const char *occasion) {
	GtkWidget *row = add_switch(settings->rules_group, title, subtitle, FALSE);

	g_object_set_data(G_OBJECT(row), "occasion", (gpointer)occasion);
	g_signal_connect(row, "notify::active", G_CALLBACK(follow_occasion), settings);
	return row;
}


static void add_typed_keyword(AdwEntryRow *row, Settings *settings) {
	g_autofree char *word = g_strstrip(g_strdup(gtk_editable_get_text(GTK_EDITABLE(row))));

	if (word[0])
		set_keyword(settings->session, word, TRUE);
	gtk_editable_set_text(GTK_EDITABLE(row), "");
}


static void click_remove_keyword(GtkButton *button, Settings *settings) {
	set_keyword(settings->session, g_object_get_data(G_OBJECT(button), "word"), FALSE);
}


static void click_reset_chat(GtkButton *button, Settings *settings) {
	set_notification_mode(settings->session, g_object_get_data(G_OBJECT(button), "room"), NOTIFY_USUAL);
}


static void clear_rows(GtkWidget *group, GPtrArray *rows) {
	for (guint index = 0; index < rows->len; index++)
		adw_preferences_group_remove(ADW_PREFERENCES_GROUP(group), g_ptr_array_index(rows, index));
	g_ptr_array_set_size(rows, 0);
}


static void add_removable_row(GtkWidget *group, GPtrArray *rows, const char *title, const char *subtitle,
	GtkWidget *button) {
	GtkWidget *row = adw_action_row_new();

	adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
	adw_action_row_set_title_lines(ADW_ACTION_ROW(row), 1);
	if (subtitle)
		adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), button);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
	g_ptr_array_add(rows, row);
}


static void show_keywords(Settings *settings) {
	char **keywords = settings->session->notifications.keywords;

	clear_rows(settings->keywords_group, settings->keyword_rows);
	for (guint index = 0; keywords[index]; index++) {
		GtkWidget *remove = create_icon_button("user-trash-symbolic", TEXT_REMOVE, G_CALLBACK(click_remove_keyword),
			settings);
		g_object_set_data_full(G_OBJECT(remove), "word", g_strdup(keywords[index]), g_free);
		add_removable_row(settings->keywords_group, settings->keyword_rows, keywords[index], NULL, remove);
	}
}


static int compare_chats(gconstpointer first, gconstpointer second) {
	return g_utf8_collate((*(ChatNotifications *const *)first)->name, (*(ChatNotifications *const *)second)->name);
}


static void show_chats(Settings *settings) {
	g_autoptr(GPtrArray) chats = g_hash_table_get_values_as_ptr_array(settings->session->notifications.chats);

	g_ptr_array_sort(chats, compare_chats);
	clear_rows(settings->chats_group, settings->chat_rows);
	for (guint index = 0; index < chats->len; index++) {
		ChatNotifications *chat = g_ptr_array_index(chats, index);
		GtkWidget *reset = create_icon_button("edit-undo-symbolic", TEXT_NOTIFY_RESET, G_CALLBACK(click_reset_chat),
			settings);
		g_object_set_data_full(G_OBJECT(reset), "room", g_strdup(chat->id), g_free);
		add_removable_row(settings->chats_group, settings->chat_rows, chat->name, describe_notification_mode(chat->mode),
			reset);
	}
	gtk_widget_set_visible(settings->chats_group, chats->len > 0);
}


static void fill_notifications_page(Settings *settings, AdwPreferencesPage *page) {
	const AppSound NOTICES[] = {{"drop", TEXT_SOUND_DROP}, {"bell", TEXT_SOUND_BELL}, {"chirp", TEXT_SOUND_CHIRP},
		{"pluck", TEXT_SOUND_PLUCK}, {"knock", TEXT_SOUND_KNOCK}, {"glass", TEXT_SOUND_GLASS}, {NULL, NULL}};
	/* They last for seconds, so nobody takes a call for a message */
	const AppSound CALLS[] = {{"telephone", TEXT_SOUND_TELEPHONE}, {"kalimba", TEXT_SOUND_KALIMBA},
		{"guitar", TEXT_SOUND_GUITAR}, {"chimes", TEXT_SOUND_CHIMES}, {NULL, NULL}};
	Preferences *preferences = get_preferences();
	GtkWidget *here = add_group(page, TEXT_THIS_COMPUTER, NULL);
	GtkWidget *shows = add_choice(here, TEXT_SHOW_NOTIFICATIONS, NULL, &preferences->shows_notifications);
	GtkWidget *text = add_choice(here, TEXT_SHOW_MESSAGE_TEXT, NULL, &preferences->shows_message_text);

	g_object_bind_property(shows, "active", text, "sensitive", G_BINDING_SYNC_CREATE);
	GtkWidget *sounds = add_group(page, TEXT_SOUNDS, NULL);
	GtkWidget *plays = add_choice(sounds, TEXT_PLAY_SOUNDS, NULL, &preferences->plays_sounds);
	GtkWidget *volume = create_percent_row(TEXT_VOLUME, 0, 100, &preferences->volume, NULL);
	GtkWidget *rows[] = {
		add_sound_row(sounds, TEXT_MESSAGE_SOUND, &preferences->message_sound, NOTICES),
		add_sound_row(sounds, TEXT_MENTION_SOUND, &preferences->mention_sound, NOTICES),
		add_sound_row(sounds, TEXT_CALL_SOUND, &preferences->call_sound, CALLS),
		add_choice(sounds, TEXT_PLAY_IN_OPEN_CHAT, NULL, &preferences->plays_in_open_chat),
		volume,
	};
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(sounds), volume);
	for (guint index = 0; index < G_N_ELEMENTS(rows); index++)
		g_object_bind_property(plays, "active", rows[index], "sensitive", G_BINDING_SYNC_CREATE);

	settings->rules_group = add_group(page, TEXT_NOTIFY_ABOUT, TEXT_NOTIFY_ABOUT_DETAIL);
	settings->direct = add_switch(settings->rules_group, TEXT_NOTIFY_DIRECT, NULL, FALSE);
	settings->groups = add_switch(settings->rules_group, TEXT_NOTIFY_ROOMS, NULL, FALSE);
	g_signal_connect(settings->direct, "notify::active", G_CALLBACK(follow_kind), settings);
	g_signal_connect(settings->groups, "notify::active", G_CALLBACK(follow_kind), settings);
	settings->own_mentions = add_occasion(settings, TEXT_NOTIFY_OWN_MENTIONS, NULL, "own-mention");
	settings->everyone_mentions = add_occasion(settings, TEXT_NOTIFY_EVERYONE_MENTIONS, NULL, "everyone-mention");
	settings->invites = add_occasion(settings, TEXT_NOTIFY_INVITES, NULL, "invite");

	settings->keywords_group = add_group(page, TEXT_KEYWORDS, TEXT_KEYWORDS_DETAIL);
	GtkWidget *keyword = adw_entry_row_new();
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(keyword), TEXT_ADD_KEYWORD);
	adw_entry_row_set_show_apply_button(ADW_ENTRY_ROW(keyword), TRUE);
	g_signal_connect(keyword, "apply", G_CALLBACK(add_typed_keyword), settings);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(settings->keywords_group), keyword);
	settings->chats_group = add_group(page, TEXT_NOTIFY_CHATS, NULL);
}


static void fill_voice_page(Settings *settings, AdwPreferencesPage *page) {
	add_voice_groups(page, settings->session);
	adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(create_overlay_group(settings->session)));
}


static void click_unblock(GtkButton *button, Settings *settings) {
	change_person(settings->session, "", g_object_get_data(G_OBJECT(button), "person"), "unblock", NULL);
}


static GtkWidget *create_blocked_row(gpointer item, gpointer data) {
	CrimsonRoom *person = item;
	GtkWidget *row = create_person_row(person);
	GtkWidget *unblock = create_suffix_button(TEXT_UNBLOCK, G_CALLBACK(click_unblock), data);

	g_object_set_data_full(G_OBJECT(unblock), "person", g_strdup(person->id), g_free);
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), unblock);
	return row;
}


static void follow_takes_invites(AdwSwitchRow *row, GParamSpec *spec, Settings *settings) {
	if (!settings->is_showing)
		set_takes_invites(settings->session, adw_switch_row_get_active(row));
}


static void follow_previews(AdwComboRow *row, GParamSpec *spec, Settings *settings) {
	if (!settings->is_showing)
		set_picture_previews(settings->session, (PicturePreviews)adw_combo_row_get_selected(row));
}


static void follow_invite_pictures(AdwSwitchRow *row, GParamSpec *spec, Settings *settings) {
	if (!settings->is_showing)
		set_invite_pictures(settings->session, adw_switch_row_get_active(row));
}


static void add_pictures(Settings *settings, AdwPreferencesPage *page) {
	const char *const PREVIEWS[] = {TEXT_PICTURES_ALWAYS, TEXT_PICTURES_PRIVATE, TEXT_PICTURES_NEVER, NULL};
	GtkWidget *group = settings->pictures_group = add_group(page, TEXT_PICTURES_OF_OTHERS, NULL);

	settings->previews = create_combo_row(TEXT_PICTURES_SHOW, PREVIEWS, settings->session->picture_previews);
	g_signal_connect(settings->previews, "notify::selected", G_CALLBACK(follow_previews), settings);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), settings->previews);
	settings->invite_pictures = add_switch(group, TEXT_INVITE_PICTURES, NULL, FALSE);
	g_signal_connect(settings->invite_pictures, "notify::active", G_CALLBACK(follow_invite_pictures), settings);
}


static void fill_privacy_page(Settings *settings, AdwPreferencesPage *page) {
	Preferences *preferences = get_preferences();
	GtkWidget *group = add_group(page, TEXT_OTHERS_SEE, NULL);

	GtkWidget *online = add_choice(group, TEXT_SHOW_ONLINE, NULL, &preferences->shows_online);
	g_signal_connect_swapped(online, "notify::active", G_CALLBACK(share_presence), settings->session);
	add_choice(group, TEXT_SEND_RECEIPTS, NULL, &preferences->sends_receipts);
	add_choice(group, TEXT_SEND_TYPING, NULL, &preferences->sends_typing);
	add_pictures(settings, page);
	GtkWidget *links = add_group(page, TEXT_LINKS, NULL);
	GtkWidget *previews = add_choice(links, TEXT_PREVIEW_LINKS, TEXT_PREVIEW_LINKS_DETAIL, &preferences->previews_links);
	GtkWidget *encrypted = add_choice(links, TEXT_PREVIEW_ENCRYPTED, TEXT_PREVIEW_ENCRYPTED_DETAIL,
		&preferences->previews_encrypted_links);
	GtkWidget *services = add_group(page, TEXT_OTHER_SERVICES, NULL);
	add_choice(services, TEXT_SEARCH_EVERYWHERE, TEXT_SEARCH_EVERYWHERE_DETAIL, &preferences->searches_everywhere);
	GtkWidget *gifs = add_choice(services, TEXT_SHOW_GIFS, TEXT_SHOW_GIFS_DETAIL, &preferences->shows_gifs);
	GtkWidget *maps = add_choice(services, TEXT_SHOW_MAPS, TEXT_SHOW_MAPS_DETAIL, &preferences->shows_maps);
	g_object_bind_property(previews, "active", encrypted, "sensitive", G_BINDING_SYNC_CREATE);
	g_signal_connect_swapped(previews, "notify::active", G_CALLBACK(preview_chosen_links), settings->session);
	g_signal_connect_swapped(encrypted, "notify::active", G_CALLBACK(preview_chosen_links), settings->session);
	g_signal_connect_swapped(gifs, "notify::active", G_CALLBACK(preview_chosen_links), settings->session);
	g_signal_connect_swapped(maps, "notify::active", G_CALLBACK(preview_chosen_links), settings->session);
	settings->invites_group = add_group(page, TEXT_OTHERS_CAN, NULL);
	settings->takes_invites = add_switch(settings->invites_group, TEXT_TAKES_INVITES, NULL, FALSE);
	g_signal_connect(settings->takes_invites, "notify::active", G_CALLBACK(follow_takes_invites), settings);
	settings->blocked_group = add_group(page, TEXT_BLOCKED_PEOPLE, NULL);
	list_in_group(settings->blocked_group, settings->session->blocked, create_blocked_row, settings);
	hide_while_empty(settings->blocked_group, settings->session->blocked);
}


static void rename_account(const char *name, gpointer data) {
	set_shown_name(((Settings *)data)->session, NULL, name);
}


static void change_own_picture(const char *path, gpointer data) {
	set_shown_picture(((Settings *)data)->session, NULL, path);
}


static void click_copy_id(GtkButton *button, Settings *settings) {
	copy_with_toast(GTK_WIDGET(button), settings->session->user_id);
}


static void open_manage(AdwActionRow *row, Settings *settings) {
	open_account_page(settings->session);
}


static void open_password(AdwActionRow *row, Settings *settings) {
	ask_new_password(GTK_WIDGET(settings->dialog), settings->session);
}


static void fill_account_page(Settings *settings, AdwPreferencesPage *page) {
	static const IdentityEvents EVENTS = {rename_account, NULL, change_own_picture};
	AdwPreferencesGroup *account_group;
	settings->editor = add_identity_editor(page, FALSE, &EVENTS, settings, &account_group);
	GtkWidget *messages_group = add_group(page, NULL, NULL);
	GtkWidget *sign_out = adw_button_row_new();
	GtkWidget *copy_id = create_icon_button("edit-copy-symbolic", TEXT_COPY, G_CALLBACK(click_copy_id), settings);

	settings->account = adw_action_row_new();
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(settings->account), TEXT_USER_ID);
	gtk_widget_add_css_class(settings->account, "property");
	adw_action_row_add_suffix(ADW_ACTION_ROW(settings->account), copy_id);
	adw_action_row_set_activatable_widget(ADW_ACTION_ROW(settings->account), copy_id);
	adw_preferences_group_add(account_group, settings->account);

	settings->manage = add_opening_row(account_group, TEXT_MANAGE_ACCOUNT, "adw-external-link-symbolic",
		G_CALLBACK(open_manage), settings);
	adw_action_row_set_subtitle(ADW_ACTION_ROW(settings->manage), TEXT_MANAGE_ACCOUNT_DETAIL);
	settings->password = add_opening_row(account_group, TEXT_CHANGE_PASSWORD, "go-next-symbolic",
		G_CALLBACK(open_password), settings);

	settings->old_messages = adw_action_row_new();
	settings->unlock_button = create_suffix_button(TEXT_UNLOCK, G_CALLBACK(click_unlock), settings);
	gtk_widget_add_css_class(settings->unlock_button, "suggested-action");
	settings->key_button = create_suffix_button(TEXT_SHOW_KEY, G_CALLBACK(click_show_key), settings);
	adw_action_row_add_suffix(ADW_ACTION_ROW(settings->old_messages), settings->unlock_button);
	adw_action_row_add_suffix(ADW_ACTION_ROW(settings->old_messages), settings->key_button);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(messages_group), settings->old_messages);

	GtkWidget *leaving = add_group(page, NULL, NULL);
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(sign_out), TEXT_SIGN_OUT);
	gtk_widget_add_css_class(sign_out, "destructive-action");
	gtk_actionable_set_action_name(GTK_ACTIONABLE(sign_out), "win.sign-out");
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(leaving), sign_out);
	adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(create_devices_group(settings->session)));
}


Settings *create_settings(Session *session, RecoveryPrompt *recovery) {
	Settings *settings = g_new0(Settings, 1);

	settings->session = session;
	settings->recovery = recovery;
	settings->keyword_rows = g_ptr_array_new();
	settings->chat_rows = g_ptr_array_new();
	watch_themes(follow_theme, settings);
	return settings;
}


static void forget_dialog(AdwDialog *dialog, Settings *settings) {
	settings->dialog = NULL;
	settings->theme_page = NULL;
	settings->rules_group = settings->pictures_group = NULL;
	settings->editor = NULL;
	g_ptr_array_set_size(settings->keyword_rows, 0);
	g_ptr_array_set_size(settings->chat_rows, 0);
}


void present_settings(Settings *settings, GtkWidget *parent) {
	const PageKind PAGES[] = {
		{TEXT_GENERAL, "preferences-system-symbolic", fill_general_page, FALSE},
		{TEXT_THEME_PAGE, "applications-graphics-symbolic", fill_theme_page, FALSE},
		{TEXT_ALERTS_PAGE, "preferences-system-notifications-symbolic", fill_notifications_page, FALSE},
		{TEXT_VOICE, "audio-input-microphone-symbolic", fill_voice_page, TRUE},
		{TEXT_PRIVACY, "security-high-symbolic", fill_privacy_page, TRUE},
		{TEXT_ACCOUNT, "avatar-default-symbolic", fill_account_page, TRUE},
	};
	const int WIDTH = 820, HEIGHT = 640;

	if (settings->dialog)
		return;
	settings->dialog = adw_preferences_dialog_new();
	adw_dialog_set_title(settings->dialog, TEXT_SETTINGS);
	adw_dialog_set_content_width(settings->dialog, WIDTH);
	adw_dialog_set_content_height(settings->dialog, HEIGHT);
	settings->has_account = is_signed_in(settings->session);
	for (guint index = 0; index < G_N_ELEMENTS(PAGES); index++) {
		if (settings->has_account || !PAGES[index].needs_account)
			add_page(settings, &PAGES[index]);
	}
	g_signal_connect(settings->dialog, "closed", G_CALLBACK(forget_dialog), settings);
	adw_dialog_present(settings->dialog, parent);
}


void update_notification_settings(Settings *settings) {
	NotificationRules *rules = &settings->session->notifications;
	gboolean has_account = is_signed_in(settings->session);

	if (!settings->rules_group)
		return;
	settings->is_showing = TRUE;
	adw_switch_row_set_active(ADW_SWITCH_ROW(settings->direct), rules->direct);
	adw_switch_row_set_active(ADW_SWITCH_ROW(settings->groups), rules->groups);
	adw_switch_row_set_active(ADW_SWITCH_ROW(settings->own_mentions), rules->own_mentions);
	adw_switch_row_set_active(ADW_SWITCH_ROW(settings->everyone_mentions), rules->everyone_mentions);
	adw_switch_row_set_active(ADW_SWITCH_ROW(settings->invites), rules->invites);
	settings->is_showing = FALSE;
	show_keywords(settings);
	show_chats(settings);
	gtk_widget_set_visible(settings->rules_group, has_account);
	gtk_widget_set_visible(settings->keywords_group, has_account);
}


static void show_privacy(Settings *settings) {
	Session *session = settings->session;

	gtk_widget_set_visible(settings->invites_group, session->can_refuse_invites);
	settings->is_showing = TRUE;
	adw_switch_row_set_active(ADW_SWITCH_ROW(settings->takes_invites), session->takes_invites);
	gtk_widget_set_sensitive(settings->pictures_group, session->knows_picture_rules);
	adw_combo_row_set_selected(ADW_COMBO_ROW(settings->previews), session->picture_previews);
	adw_switch_row_set_active(ADW_SWITCH_ROW(settings->invite_pictures), session->shows_invite_pictures);
	settings->is_showing = FALSE;
}


static void show_account(Settings *settings) {
	Session *session = settings->session;
	gboolean is_locked = session->needs_recovery;
	const char *name = session->display_name[0] ? session->display_name : session->user_id;
	/* A hyphen where a long ID breaks would look like a part of it */
	g_autofree char *id = g_markup_printf_escaped("<span insert_hyphens=\"false\">%s</span>", session->user_id);

	if (session->is_profile_refused)
		refuse_picture(settings->editor);
	show_identity(settings->editor, session->user_id, name, "", session->avatar);
	adw_action_row_set_subtitle(ADW_ACTION_ROW(settings->account), id);
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(settings->old_messages),
		is_locked ? TEXT_OLD_MESSAGES : TEXT_RECOVERY_KEY_TITLE);
	adw_action_row_set_subtitle(ADW_ACTION_ROW(settings->old_messages),
		is_locked ? TEXT_LOCKED : TEXT_RECOVERY_KEY_PURPOSE);
	gtk_widget_set_visible(settings->manage, session->has_account_page);
	gtk_widget_set_visible(settings->password, session->can_change_password);
	gtk_widget_set_visible(settings->unlock_button, is_locked);
	gtk_widget_set_visible(settings->key_button, !is_locked);
}


void update_settings(Settings *settings) {
	if (!settings->dialog)
		return;
	/* The pages of an account come and go with it, so the dialog is opened anew for them */
	if (settings->has_account != is_signed_in(settings->session)) {
		adw_dialog_force_close(settings->dialog);
		return;
	}
	if (settings->pictures_group)
		show_privacy(settings);
	if (settings->editor)
		show_account(settings);
}
