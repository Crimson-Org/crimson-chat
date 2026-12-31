#include <adwaita.h>

#include "app/chat-look.h"
#include "common/storage/key-store.h"
#include "common/themes/themes.h"

/* A theme file holds each value as metadata, with this before its key */
#define PROPERTY_START "chat-"
/* The settings file has a group for each theme that the user made their own, with the parts that are on in one key */
#define GROUP_START "Theme "
#define OWN_PARTS_KEY "own"

typedef enum {
	VALUE_NUMBER,
	VALUE_TEXT,
	VALUE_COLOR,
} ValueKind;

typedef struct {
	const char *key;
	LookPart part;
	ValueKind kind;
	gsize offset;
	/* What it is on a theme that does not say. A color without this is then the accent color */
	const char *first;
	/* A number lies between these, or has a name in the files, from 0 */
	int least, most;
	const char *const *names;
} LookValue;

static const char *const PART_NAMES[LOOK_PARTS] = {"messages", "background", "background-color", "pattern",
	"pattern-colors"};
static const char *const SWITCH_NAMES[] = {"false", "true", NULL};
static const char *const WALL_NAMES[WALL_KINDS + 1] = {"grain", "solid", "pattern", "image"};
static const LookValue VALUES[] = {
	{"message-blend", LOOK_MESSAGES, VALUE_NUMBER, G_STRUCT_OFFSET(ChatLook, messages.are_blended),
		.first = "true", .names = SWITCH_NAMES},
	{"message-bottom", LOOK_MESSAGES, VALUE_COLOR, G_STRUCT_OFFSET(ChatLook, messages.start), .first = NULL},
	{"message-top", LOOK_MESSAGES, VALUE_COLOR, G_STRUCT_OFFSET(ChatLook, messages.end), .first = NULL},
	{"wall", LOOK_WALL, VALUE_NUMBER, G_STRUCT_OFFSET(ChatLook, wall.kind), .first = "solid", .names = WALL_NAMES},
	{"wall-color", LOOK_WALL_COLOR, VALUE_COLOR, G_STRUCT_OFFSET(ChatLook, wall.color), .first = ""},
	{"pattern", LOOK_PATTERN, VALUE_TEXT, G_STRUCT_OFFSET(ChatLook, wall.pattern), .first = "arcade"},
	{"pattern-size", LOOK_PATTERN, VALUE_NUMBER, G_STRUCT_OFFSET(ChatLook, wall.pattern_size),
		.first = "100", .least = LEAST_PATTERN_SIZE, .most = MOST_PATTERN_SIZE},
	{"pattern-strength", LOOK_PATTERN, VALUE_NUMBER, G_STRUCT_OFFSET(ChatLook, wall.pattern_strength),
		.first = "20", .least = LEAST_PATTERN_STRENGTH, .most = 100},
	{"pattern-blend", LOOK_PATTERN_COLORS, VALUE_NUMBER, G_STRUCT_OFFSET(ChatLook, wall.lines.are_blended),
		.first = "true", .names = SWITCH_NAMES},
	{"pattern-start", LOOK_PATTERN_COLORS, VALUE_COLOR, G_STRUCT_OFFSET(ChatLook, wall.lines.start), .first = NULL},
	{"pattern-end", LOOK_PATTERN_COLORS, VALUE_COLOR, G_STRUCT_OFFSET(ChatLook, wall.lines.end), .first = NULL},
};

/* What the user made their own on one theme */
typedef struct {
	gboolean is_on[LOOK_PARTS];
	/* The user's own value rather than a copy of the theme's */
	gboolean is_kept[G_N_ELEMENTS(VALUES)];
	ChatLook look;
} OwnLook;

/* OwnLook by the ID of its theme */
static GHashTable *own_looks;
static ChatLook shown;


static int *get_number(const ChatLook *look, const LookValue *value) {
	return &G_STRUCT_MEMBER(int, look, value->offset);
}


static char **get_text(const ChatLook *look, const LookValue *value) {
	return &G_STRUCT_MEMBER(char *, look, value->offset);
}


static void copy_value(ChatLook *copy, const ChatLook *source, const LookValue *value) {
	if (value->kind == VALUE_NUMBER)
		*get_number(copy, value) = *get_number(source, value);
	else
		g_set_str(get_text(copy, value), *get_text(source, value));
}


/* Says whether the text is one for the value */
static gboolean read_value(ChatLook *look, const LookValue *value, const char *text) {
	gint64 number = 0;

	if (!text)
		return FALSE;
	if (value->kind != VALUE_NUMBER) {
		g_set_str(get_text(look, value), text);
		return TRUE;
	}
	while (value->names && value->names[number] && !g_str_equal(value->names[number], text))
		number++;
	if (value->names ? !value->names[number]
		: !g_ascii_string_to_signed(text, 10, value->least, value->most, &number, NULL))
		return FALSE;
	*get_number(look, value) = (int)number;
	return TRUE;
}


static char *write_value(const ChatLook *look, const LookValue *value) {
	if (value->kind != VALUE_NUMBER)
		return g_strdup(*get_text(look, value));
	return value->names ? g_strdup(value->names[*get_number(look, value)])
		: g_strdup_printf("%d", *get_number(look, value));
}


/* Of the theme in use, or of the system when the theme has none */
static GdkRGBA get_accent_color(void) {
	GdkRGBA color;

	if (!get_theme_style_colour(get_theme_id(), "crimson:accent", TRUE, &color)) {
		g_autoptr(GdkRGBA) system = adw_style_manager_get_accent_color_rgba(adw_style_manager_get_default());
		color = *system;
	}
	return color;
}


static char *find_theme_text(const LookValue *value) {
	g_autofree char *property = g_strconcat(PROPERTY_START, value->key, NULL);
	GdkRGBA color;

	if (value->kind != VALUE_COLOR)
		return g_strdup(get_theme_property(get_theme_id(), property));
	if (!get_theme_property_colour(get_theme_id(), property, &color)) {
		if (value->first)
			return NULL;
		color = get_accent_color();
	}
	return gdk_rgba_to_string(&color);
}


static void read_theme_value(ChatLook *look, const LookValue *value) {
	g_autofree char *text = find_theme_text(value);

	if (!read_value(look, value, text))
		read_value(look, value, value->first);
}


static void free_own_look(gpointer data) {
	OwnLook *own = data;

	for (guint index = 0; index < G_N_ELEMENTS(VALUES); index++) {
		if (VALUES[index].kind != VALUE_NUMBER)
			g_free(*get_text(&own->look, &VALUES[index]));
	}
	g_free(own);
}


static OwnLook *find_own_look(const char *theme) {
	OwnLook *own = g_hash_table_lookup(own_looks, theme);

	if (!own) {
		own = g_new0(OwnLook, 1);
		g_hash_table_insert(own_looks, g_strdup(theme), own);
	}
	return own;
}


const ChatLook *get_chat_look(void) {
	return &shown;
}


ChatLook *get_own_look(void) {
	return &find_own_look(get_theme_id())->look;
}


gboolean is_own_part(LookPart part) {
	return find_own_look(get_theme_id())->is_on[part];
}


void set_own_part(LookPart part, gboolean is_own) {
	find_own_look(get_theme_id())->is_on[part] = is_own;
}


static void spread_color(LookColors *colors) {
	if (!colors->are_blended)
		g_set_str(&colors->end, colors->start);
}


void update_chat_look(void) {
	OwnLook *own = find_own_look(get_theme_id());

	for (guint index = 0; index < G_N_ELEMENTS(VALUES); index++) {
		const LookValue *value = &VALUES[index];
		read_theme_value(&shown, value);
		if (!own->is_kept[index])
			copy_value(&own->look, &shown, value);
		if (own->is_on[value->part]) {
			own->is_kept[index] = TRUE;
			copy_value(&shown, &own->look, value);
		}
	}
	spread_color(&shown.messages);
	spread_color(&shown.wall.lines);
}


static void read_own_look(GKeyFile *file, const char *group, const char *theme) {
	OwnLook *own = find_own_look(theme);
	g_auto(GStrv) parts = g_key_file_get_string_list(file, group, OWN_PARTS_KEY, NULL, NULL);

	for (guint index = 0; index < G_N_ELEMENTS(VALUES); index++) {
		g_autofree char *text = g_key_file_get_string(file, group, VALUES[index].key, NULL);
		own->is_kept[index] = read_value(&own->look, &VALUES[index], text);
	}
	for (guint part = 0; parts && part < LOOK_PARTS; part++)
		own->is_on[part] = g_strv_contains((const char *const *)parts, PART_NAMES[part]);
}


void read_own_looks(GKeyFile *file) {
	g_auto(GStrv) groups = g_key_file_get_groups(file, NULL);

	g_clear_pointer(&own_looks, g_hash_table_unref);
	own_looks = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_own_look);
	for (guint index = 0; groups[index]; index++) {
		g_autofree char *theme = g_str_has_prefix(groups[index], GROUP_START)
			? g_uri_unescape_string(groups[index] + strlen(GROUP_START), NULL) : NULL;
		if (theme)
			read_own_look(file, groups[index], theme);
	}
}


static void write_own_look(GKeyFile *file, const char *theme, const OwnLook *own) {
	/* The name of a group takes no brackets */
	g_autofree char *id = g_uri_escape_string(theme, NULL, TRUE), *group = g_strconcat(GROUP_START, id, NULL);
	const char *parts[LOOK_PARTS];
	gsize count = 0;

	for (guint index = 0; index < G_N_ELEMENTS(VALUES); index++) {
		g_autofree char *text = own->is_kept[index] ? write_value(&own->look, &VALUES[index]) : NULL;
		if (text)
			g_key_file_set_string(file, group, VALUES[index].key, text);
	}
	for (guint part = 0; part < LOOK_PARTS; part++) {
		if (own->is_on[part])
			parts[count++] = PART_NAMES[part];
	}
	if (count > 0)
		g_key_file_set_string_list(file, group, OWN_PARTS_KEY, parts, count);
}


void write_own_looks(GKeyFile *file) {
	GHashTableIter themes;
	gpointer theme, own;

	g_hash_table_iter_init(&themes, own_looks);
	while (g_hash_table_iter_next(&themes, &theme, &own))
		write_own_look(file, theme, own);
}
