#include <adwaita.h>

#include "app/chat-look.h"
#include "app/preferences.h"
#include "app/sounds.h"
#include "common/storage/key-store.h"
#include "emoji/emoji-list.h"

#define PREFERENCES_FILE "settings.ini"
#define LOOK_GROUP "Look"
#define CHOICES_GROUP "Choices"

/* One choice in the file, with its place in Preferences and what it is until the user changes it */
typedef struct {
	const char *key;
	gsize offset;
	gboolean fallback;
} SwitchChoice;

typedef struct {
	const char *key;
	gsize offset;
	const char *fallback;
} TextChoice;

/* Also one of the names in an enum */
typedef struct {
	const char *key;
	gsize offset;
	int fallback, least, most;
} NumberChoice;

static const SwitchChoice SWITCHES[] = {
	{"close-to-tray", G_STRUCT_OFFSET(Preferences, closes_to_tray), TRUE},
	{"start-at-login", G_STRUCT_OFFSET(Preferences, starts_at_login), TRUE},
	{"show-member-changes", G_STRUCT_OFFSET(Preferences, shows_changes[CHANGE_MEMBERS]), TRUE},
	{"show-name-changes", G_STRUCT_OFFSET(Preferences, shows_changes[CHANGE_NAMES]), TRUE},
	{"show-picture-changes", G_STRUCT_OFFSET(Preferences, shows_changes[CHANGE_PICTURES]), FALSE},
	{"show-chat-changes", G_STRUCT_OFFSET(Preferences, shows_changes[CHANGE_CHAT]), TRUE},
	{"show-pin-changes", G_STRUCT_OFFSET(Preferences, shows_changes[CHANGE_PINS]), FALSE},
	{"show-setting-changes", G_STRUCT_OFFSET(Preferences, shows_changes[CHANGE_SETTINGS]), FALSE},
	{"show-deleted-messages", G_STRUCT_OFFSET(Preferences, shows_changes[CHANGE_DELETED]), FALSE},
	{"enter-sends", G_STRUCT_OFFSET(Preferences, enter_sends), TRUE},
	{"send-full-quality", G_STRUCT_OFFSET(Preferences, sends_full_quality), FALSE},
	{"check-spelling", G_STRUCT_OFFSET(Preferences, checks_spelling), TRUE},
	{"show-low-priority-row", G_STRUCT_OFFSET(Preferences, shows_low_priority_row), FALSE},
	{"hide-more-rooms", G_STRUCT_OFFSET(Preferences, hides_more_rooms), FALSE},
	{"show-notifications", G_STRUCT_OFFSET(Preferences, shows_notifications), TRUE},
	{"show-message-text", G_STRUCT_OFFSET(Preferences, shows_message_text), TRUE},
	{"play-sounds", G_STRUCT_OFFSET(Preferences, plays_sounds), TRUE},
	{"play-in-open-chat", G_STRUCT_OFFSET(Preferences, plays_in_open_chat), TRUE},
	{"remove-noise", G_STRUCT_OFFSET(Preferences, removes_noise), TRUE},
	{"even-voice", G_STRUCT_OFFSET(Preferences, evens_voice), TRUE},
	{"show-overlay", G_STRUCT_OFFSET(Preferences, shows_overlay), TRUE},
	{"show-online", G_STRUCT_OFFSET(Preferences, shows_online), TRUE},
	{"send-receipts", G_STRUCT_OFFSET(Preferences, sends_receipts), TRUE},
	{"send-typing", G_STRUCT_OFFSET(Preferences, sends_typing), TRUE},
	{"preview-links", G_STRUCT_OFFSET(Preferences, previews_links), TRUE},
	{"preview-encrypted-links", G_STRUCT_OFFSET(Preferences, previews_encrypted_links), FALSE},
	{"show-gifs", G_STRUCT_OFFSET(Preferences, shows_gifs), TRUE},
	{"show-maps", G_STRUCT_OFFSET(Preferences, shows_maps), TRUE},
	{"search-everywhere", G_STRUCT_OFFSET(Preferences, searches_everywhere), TRUE},
};
static const TextChoice TEXTS[] = {
	{"language", G_STRUCT_OFFSET(Preferences, language), LANGUAGE_OF_COMPUTER},
	{"spelling-languages", G_STRUCT_OFFSET(Preferences, spelling_languages), SPELLING_OF_COMPUTER},
	{"folded-spaces", G_STRUCT_OFFSET(Preferences, folded_spaces), ""},
	{"message-sound", G_STRUCT_OFFSET(Preferences, message_sound), SOUND_DEFAULT_MESSAGE},
	{"mention-sound", G_STRUCT_OFFSET(Preferences, mention_sound), SOUND_DEFAULT_MENTION},
	{"call-sound", G_STRUCT_OFFSET(Preferences, call_sound), SOUND_DEFAULT_CALL},
	{"camera", G_STRUCT_OFFSET(Preferences, media_devices[MEDIA_CAMERA]), MEDIA_NOT_PICKED},
	{"microphone", G_STRUCT_OFFSET(Preferences, media_devices[MEDIA_MICROPHONE]), MEDIA_NOT_PICKED},
	{"person-volumes", G_STRUCT_OFFSET(Preferences, person_volumes), ""},
	{"speakers", G_STRUCT_OFFSET(Preferences, media_devices[MEDIA_SPEAKERS]), MEDIA_OF_COMPUTER},
};
static const NumberChoice NUMBERS[] = {
	{"tray-dot", G_STRUCT_OFFSET(Preferences, tray_dot), TRAY_DOT_WANTED, TRAY_DOT_NOTHING, TRAY_DOT_ANY},
	{"seen-sign", G_STRUCT_OFFSET(Preferences, seen_sign), SEEN_PICTURES_IN_ROOMS, SEEN_CHECKS,
		SEEN_PICTURES_IN_ROOMS},
	{"volume", G_STRUCT_OFFSET(Preferences, volume), 50, 0, 100},
	{"talk-way", G_STRUCT_OFFSET(Preferences, talk_way), TALK_WITH_VOICE, TALK_WITH_VOICE, TALK_UNLESS_HELD},
	{"talk-limit", G_STRUCT_OFFSET(Preferences, talk_limit), FIRST_TALK_LIMIT, LEAST_TALK_LIMIT, MOST_TALK_LIMIT},
	{"skin-tone", G_STRUCT_OFFSET(Preferences, skin_tone), NO_SKIN_TONE, NO_SKIN_TONE, SKIN_TONES - 1},
	{"chats-place", G_STRUCT_OFFSET(Preferences, chats_place), 0, 0, G_MAXINT},
	{"low-priority-place", G_STRUCT_OFFSET(Preferences, low_priority_place), 1, 0, G_MAXINT},
};
/* The choices that make up the theme */
static const NumberChoice THEME_NUMBERS[] = {
	{"font-size", G_STRUCT_OFFSET(Preferences, font_size), FIRST_FONT_SIZE, LEAST_FONT_SIZE, MOST_FONT_SIZE},
};
static const TextChoice THEME_TEXTS[] = {
	{"font", G_STRUCT_OFFSET(Preferences, font), FONT_OF_APP},
};
static const SwitchChoice OVERLAY_SWITCHES[] = {
	{"overlay-own", G_STRUCT_OFFSET(Preferences, overlay.shows_own), TRUE},
	{"overlay-across", G_STRUCT_OFFSET(Preferences, overlay.runs_across), FALSE},
	{"overlay-names-below", G_STRUCT_OFFSET(Preferences, overlay.has_names_below), FALSE},
	{"overlay-last-first", G_STRUCT_OFFSET(Preferences, overlay.shows_last_first), FALSE},
	{"overlay-own-colors", G_STRUCT_OFFSET(Preferences, overlay.has_own_colors), FALSE},
};
static const NumberChoice OVERLAY_NUMBERS[] = {
	{"overlay-place", G_STRUCT_OFFSET(Preferences, overlay.place), OVERLAY_MIDDLE_LEFT, 0, OVERLAY_PLACES - 1},
	{"overlay-distance", G_STRUCT_OFFSET(Preferences, overlay.distance), 10, 0, 100},
	{"overlay-people", G_STRUCT_OFFSET(Preferences, overlay.most_people), 8, 1, MOST_OVERLAY_PEOPLE},
	{"overlay-stay", G_STRUCT_OFFSET(Preferences, overlay.stay), 1, 0, MOST_OVERLAY_STAY},
	{"overlay-names", G_STRUCT_OFFSET(Preferences, overlay.names), OVERLAY_NAMES_ALWAYS, OVERLAY_NAMES_ALWAYS,
		OVERLAY_NAMES_NEVER},
	{"overlay-quiet", G_STRUCT_OFFSET(Preferences, overlay.quiet), OVERLAY_QUIET_DIMMED, OVERLAY_QUIET_BOTH,
		OVERLAY_QUIET_HIDDEN},
	{"overlay-size", G_STRUCT_OFFSET(Preferences, overlay.size), 100, LEAST_OVERLAY_SIZE, MOST_OVERLAY_SIZE},
	{"overlay-background-strength", G_STRUCT_OFFSET(Preferences, overlay.background_strength), 85, 0, 100},
	{"overlay-strength", G_STRUCT_OFFSET(Preferences, overlay.strength), 100, LEAST_OVERLAY_STRENGTH, 100},
};
static const TextChoice OVERLAY_TEXTS[] = {
	{"overlay-screen", G_STRUCT_OFFSET(Preferences, overlay.screen), OVERLAY_ANY_SCREEN},
	{"overlay-ring", G_STRUCT_OFFSET(Preferences, overlay.ring), "rgb(46,194,126)"},
	{"overlay-background", G_STRUCT_OFFSET(Preferences, overlay.background), "rgb(0,0,0)"},
	{"overlay-text", G_STRUCT_OFFSET(Preferences, overlay.text), "rgb(255,255,255)"},
};
static Preferences preferences;
static char *started_language;


Preferences *get_preferences(void) {
	return &preferences;
}


static void read_switches(GKeyFile *file, const SwitchChoice *choices, guint count) {
	for (guint index = 0; index < count; index++)
		G_STRUCT_MEMBER(gboolean, &preferences, choices[index].offset) = read_key_boolean(file, CHOICES_GROUP,
			choices[index].key, choices[index].fallback);
}


/* Only what the user changed goes into the file, so the rest follows the app when a new version starts out better */
static void write_switches(GKeyFile *file, const SwitchChoice *choices, guint count) {
	for (guint index = 0; index < count; index++) {
		gboolean choice = G_STRUCT_MEMBER(gboolean, &preferences, choices[index].offset);
		if (choice != choices[index].fallback)
			g_key_file_set_boolean(file, CHOICES_GROUP, choices[index].key, choice);
	}
}


static void read_numbers(GKeyFile *file, const NumberChoice *choices, guint count) {
	for (guint index = 0; index < count; index++) {
		const NumberChoice *choice = &choices[index];
		G_STRUCT_MEMBER(int, &preferences, choice->offset) = read_key_integer(file, CHOICES_GROUP, choice->key,
			choice->fallback, choice->least, choice->most);
	}
}


static void write_numbers(GKeyFile *file, const NumberChoice *choices, guint count) {
	for (guint index = 0; index < count; index++) {
		int choice = G_STRUCT_MEMBER(int, &preferences, choices[index].offset);
		if (choice != choices[index].fallback)
			g_key_file_set_integer(file, CHOICES_GROUP, choices[index].key, choice);
	}
}


static void read_texts(GKeyFile *file, const TextChoice *choices, guint count) {
	for (guint index = 0; index < count; index++) {
		char **choice = &G_STRUCT_MEMBER(char *, &preferences, choices[index].offset);
		char *text = g_key_file_get_string(file, CHOICES_GROUP, choices[index].key, NULL);
		g_free(*choice);
		*choice = text ? text : g_strdup(choices[index].fallback);
	}
}


static void write_texts(GKeyFile *file, const TextChoice *choices, guint count) {
	for (guint index = 0; index < count; index++) {
		const char *choice = G_STRUCT_MEMBER(char *, &preferences, choices[index].offset);
		if (!g_str_equal(choice, choices[index].fallback))
			g_key_file_set_string(file, CHOICES_GROUP, choices[index].key, choice);
	}
}


static void read_theme(GKeyFile *file) {
	read_app_look(&preferences.look, file, LOOK_GROUP);
	read_numbers(file, THEME_NUMBERS, G_N_ELEMENTS(THEME_NUMBERS));
	read_texts(file, THEME_TEXTS, G_N_ELEMENTS(THEME_TEXTS));
	read_own_looks(file);
}


static void read_overlay(GKeyFile *file) {
	read_switches(file, OVERLAY_SWITCHES, G_N_ELEMENTS(OVERLAY_SWITCHES));
	read_numbers(file, OVERLAY_NUMBERS, G_N_ELEMENTS(OVERLAY_NUMBERS));
	read_texts(file, OVERLAY_TEXTS, G_N_ELEMENTS(OVERLAY_TEXTS));
}


void load_preferences(void) {
	g_autofree char *path = get_config_file_path(PREFERENCES_FILE);
	g_autoptr(GKeyFile) file = load_key_file(path, G_KEY_FILE_NONE);

	read_theme(file);
	read_overlay(file);
	read_switches(file, SWITCHES, G_N_ELEMENTS(SWITCHES));
	read_numbers(file, NUMBERS, G_N_ELEMENTS(NUMBERS));
	read_texts(file, TEXTS, G_N_ELEMENTS(TEXTS));
	started_language = g_strdup(preferences.language);
}


const char *get_started_language(void) {
	return started_language;
}


void save_preferences(void) {
	g_autofree char *path = get_config_file_path(PREFERENCES_FILE);
	g_autoptr(GKeyFile) file = g_key_file_new();

	write_app_look(&preferences.look, file, LOOK_GROUP);
	write_numbers(file, THEME_NUMBERS, G_N_ELEMENTS(THEME_NUMBERS));
	write_texts(file, THEME_TEXTS, G_N_ELEMENTS(THEME_TEXTS));
	write_own_looks(file);
	write_switches(file, SWITCHES, G_N_ELEMENTS(SWITCHES));
	write_numbers(file, NUMBERS, G_N_ELEMENTS(NUMBERS));
	write_texts(file, TEXTS, G_N_ELEMENTS(TEXTS));
	write_switches(file, OVERLAY_SWITCHES, G_N_ELEMENTS(OVERLAY_SWITCHES));
	write_numbers(file, OVERLAY_NUMBERS, G_N_ELEMENTS(OVERLAY_NUMBERS));
	write_texts(file, OVERLAY_TEXTS, G_N_ELEMENTS(OVERLAY_TEXTS));
	save_key_file(file, path);
}


gboolean is_space_folded(const char *space_id) {
	g_auto(GStrv) folded = g_strsplit(preferences.folded_spaces, ",", -1);

	return space_id && g_strv_contains((const char *const *)folded, space_id);
}


void set_space_folded(const char *space_id, gboolean is_folded) {
	g_auto(GStrv) known = g_strsplit(preferences.folded_spaces, ",", -1);
	g_autoptr(GStrvBuilder) folded = g_strv_builder_new();

	for (guint index = 0; known[index]; index++) {
		if (known[index][0] && !g_str_equal(known[index], space_id))
			g_strv_builder_add(folded, known[index]);
	}
	if (is_folded)
		g_strv_builder_add(folded, space_id);
	g_auto(GStrv) spaces = g_strv_builder_end(folded);
	g_free(preferences.folded_spaces);
	preferences.folded_spaces = g_strjoinv(",", spaces);
	save_preferences();
}


void reset_theme(void) {
	g_autoptr(GKeyFile) nothing = g_key_file_new();

	read_theme(nothing);
	save_preferences();
}


void reset_overlay(void) {
	g_autoptr(GKeyFile) nothing = g_key_file_new();

	read_overlay(nothing);
	save_preferences();
}
