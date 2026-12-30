#include <adwaita.h>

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
	{"start-at-login", G_STRUCT_OFFSET(Preferences, starts_at_login), FALSE},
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
};
static const NumberChoice NUMBERS[] = {
	{"tray-dot", G_STRUCT_OFFSET(Preferences, tray_dot), TRAY_DOT_WANTED, TRAY_DOT_NOTHING, TRAY_DOT_ANY},
	{"seen-sign", G_STRUCT_OFFSET(Preferences, seen_sign), SEEN_CHECKS, SEEN_CHECKS, SEEN_PICTURES},
	{"volume", G_STRUCT_OFFSET(Preferences, volume), 50, 0, 100},
	{"skin-tone", G_STRUCT_OFFSET(Preferences, skin_tone), NO_SKIN_TONE, NO_SKIN_TONE, SKIN_TONES - 1},
	{"chats-place", G_STRUCT_OFFSET(Preferences, chats_place), 0, 0, G_MAXINT},
	{"low-priority-place", G_STRUCT_OFFSET(Preferences, low_priority_place), 1, 0, G_MAXINT},
};
/* The choices that make up the theme */
static const SwitchChoice THEME_SWITCHES[] = {
	{"blend-messages", G_STRUCT_OFFSET(Preferences, messages.are_blended), TRUE},
};
static const NumberChoice THEME_NUMBERS[] = {
	{"font-size", G_STRUCT_OFFSET(Preferences, font_size), FIRST_FONT_SIZE, LEAST_FONT_SIZE, MOST_FONT_SIZE},
	{"wall", G_STRUCT_OFFSET(Preferences, wall.kind), WALL_PATTERN, WALL_GRAIN, WALL_KINDS - 1},
	{"wall-pattern-size", G_STRUCT_OFFSET(Preferences, wall.pattern_size), 100, LEAST_PATTERN_SIZE, MOST_PATTERN_SIZE},
	{"wall-pattern-strength", G_STRUCT_OFFSET(Preferences, wall.pattern_strength), 35, LEAST_PATTERN_STRENGTH, 100},
};
static const TextChoice THEME_TEXTS[] = {
	{"font", G_STRUCT_OFFSET(Preferences, font), FONT_OF_APP},
	{"wall-color", G_STRUCT_OFFSET(Preferences, wall.color), ""},
	{"wall-pattern", G_STRUCT_OFFSET(Preferences, wall.pattern), "arcade"},
	{"wall-start-color", G_STRUCT_OFFSET(Preferences, wall.start_color), "rgb(214,96,52)"},
	{"wall-end-color", G_STRUCT_OFFSET(Preferences, wall.end_color), "rgb(128,76,224)"},
	{"message-bottom-color", G_STRUCT_OFFSET(Preferences, messages.start_color), "rgb(146,62,86)"},
	{"message-top-color", G_STRUCT_OFFSET(Preferences, messages.end_color), "rgb(92,72,142)"},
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
	read_switches(file, THEME_SWITCHES, G_N_ELEMENTS(THEME_SWITCHES));
	read_numbers(file, THEME_NUMBERS, G_N_ELEMENTS(THEME_NUMBERS));
	read_texts(file, THEME_TEXTS, G_N_ELEMENTS(THEME_TEXTS));
}


void load_preferences(void) {
	g_autofree char *path = get_config_file_path(PREFERENCES_FILE);
	g_autoptr(GKeyFile) file = load_key_file(path, G_KEY_FILE_NONE);

	read_theme(file);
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
	write_switches(file, THEME_SWITCHES, G_N_ELEMENTS(THEME_SWITCHES));
	write_numbers(file, THEME_NUMBERS, G_N_ELEMENTS(THEME_NUMBERS));
	write_texts(file, THEME_TEXTS, G_N_ELEMENTS(THEME_TEXTS));
	write_switches(file, SWITCHES, G_N_ELEMENTS(SWITCHES));
	write_numbers(file, NUMBERS, G_N_ELEMENTS(NUMBERS));
	write_texts(file, TEXTS, G_N_ELEMENTS(TEXTS));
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


const char *get_first_theme_text(char *const *choice) {
	for (guint index = 0; index < G_N_ELEMENTS(THEME_TEXTS); index++) {
		if (&G_STRUCT_MEMBER(char *, &preferences, THEME_TEXTS[index].offset) == choice)
			return THEME_TEXTS[index].fallback;
	}
	g_return_val_if_reached("");
}


gboolean is_own_theme_text(char *const *choice) {
	return !g_str_equal(*choice, get_first_theme_text(choice));
}


void reset_theme(void) {
	g_autoptr(GKeyFile) nothing = g_key_file_new();

	read_theme(nothing);
	save_preferences();
}
