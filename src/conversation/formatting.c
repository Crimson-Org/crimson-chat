#include "conversation/formatting.h"
#include "lang/en.h"
#include "session/engine.h"


const Format *list_formats(guint *count) {
	static const Format FORMATS[] = {
		{FORMAT_STYLES, TEXT_BOLD, "composer.format::bold", "crimson-bold-symbolic", "<Control>b"},
		{FORMAT_STYLES, TEXT_ITALIC, "composer.format::italic", "crimson-italic-symbolic", "<Control>i"},
		{FORMAT_STYLES, TEXT_STRIKETHROUGH, "composer.format::strikethrough", "crimson-strikethrough-symbolic",
			"<Control><Shift>x"},
		{FORMAT_STYLES, TEXT_SPOILER, "composer.format::spoiler", "view-conceal-symbolic", "<Control><Shift>p"},
		{FORMAT_WORDS, TEXT_CODE, "composer.format::code", "crimson-code-symbolic", "<Control><Shift>c"},
		{FORMAT_WORDS, TEXT_LINK, "composer.write-link", "crimson-link-symbolic", "<Control><Shift>l"},
		{FORMAT_LINES, TEXT_BULLETS, "composer.format::bullets", "view-list-bullet-symbolic", NULL},
		{FORMAT_LINES, TEXT_NUMBERS, "composer.format::numbers", "view-list-ordered-symbolic", NULL},
		{FORMAT_LINES, TEXT_QUOTE, "composer.format::quote", "crimson-quote-symbolic", NULL},
		{FORMAT_LINES, TEXT_TABLE, "composer.write-table", "crimson-table-symbolic", NULL},
		{FORMAT_HEADINGS, TEXT_NORMAL_TEXT, "composer.format::text", NULL, NULL},
		{FORMAT_HEADINGS, TEXT_HEADING_1, "composer.format::title", NULL, NULL},
		{FORMAT_HEADINGS, TEXT_HEADING_2, "composer.format::heading", NULL, NULL},
		{FORMAT_HEADINGS, TEXT_HEADING_3, "composer.format::subheading", NULL, NULL},
	};

	*count = G_N_ELEMENTS(FORMATS);
	return FORMATS;
}


GMenuModel *create_format_menu(int group) {
	guint count;
	const Format *formats = list_formats(&count);
	GMenu *menu = g_menu_new();

	for (guint index = 0; index < count;) {
		g_autoptr(GMenu) section = g_menu_new();
		FormatGroup listed = formats[index].group;
		for (; index < count && formats[index].group == listed; index++)
			g_menu_append(section, _(formats[index].label), formats[index].action);
		if (group < 0 || listed == (FormatGroup)group)
			g_menu_append_section(menu, NULL, G_MENU_MODEL(section));
	}
	return G_MENU_MODEL(menu);
}


void add_format_keys(GtkWidget *view) {
	GtkEventController *keys = gtk_shortcut_controller_new();
	guint count;
	const Format *formats = list_formats(&count);

	for (guint index = 0; index < count; index++) {
		g_autofree char *action = NULL;
		g_autoptr(GVariant) target = NULL;
		if (!formats[index].key || !g_action_parse_detailed_name(formats[index].action, &action, &target, NULL))
			continue;
		GtkShortcut *shortcut = gtk_shortcut_new(gtk_shortcut_trigger_parse_string(formats[index].key),
			gtk_named_action_new(action));
		gtk_shortcut_set_arguments(shortcut, target);
		gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys), shortcut);
	}
	gtk_widget_add_controller(view, keys);
}


char *read_buffer_text(GtkTextBuffer *buffer) {
	GtkTextIter start, end;

	gtk_text_buffer_get_bounds(buffer, &start, &end);
	return gtk_text_buffer_get_slice(buffer, &start, &end, TRUE);
}


static void read_selection(GtkTextBuffer *buffer, guint *start, guint *end) {
	GtkTextIter first, last;

	gtk_text_buffer_get_selection_bounds(buffer, &first, &last);
	*start = (guint)gtk_text_iter_get_offset(&first);
	*end = (guint)gtk_text_iter_get_offset(&last);
}


/* Puts the words in place of a part of the text, and selects what lies between the first and the last place */
static void change_text(GtkTextBuffer *buffer, guint place, guint removed, const char *words, guint first, guint last) {
	GtkTextIter start, end;

	gtk_text_buffer_begin_user_action(buffer);
	gtk_text_buffer_get_iter_at_offset(buffer, &start, (int)place);
	gtk_text_buffer_get_iter_at_offset(buffer, &end, (int)(place + removed));
	gtk_text_buffer_delete(buffer, &start, &end);
	gtk_text_buffer_insert(buffer, &start, words, -1);
	gtk_text_buffer_get_iter_at_offset(buffer, &start, (int)first);
	gtk_text_buffer_get_iter_at_offset(buffer, &end, (int)last);
	gtk_text_buffer_select_range(buffer, &end, &start);
	gtk_text_buffer_end_user_action(buffer);
}


/* Writes what the engine answered, which is nothing when no words can change */
static void apply_change(GtkTextBuffer *buffer, GVariant *change) {
	guint place, removed, first, last;
	const char *words;

	if (!change)
		return;
	g_variant_get(change, "(uu&suu)", &place, &removed, &words, &first, &last);
	change_text(buffer, place, removed, words, first, last);
}


void apply_format(GtkTextBuffer *buffer, const char *name) {
	g_autofree char *text = read_buffer_text(buffer);
	guint start, end;

	read_selection(buffer, &start, &end);
	g_autoptr(GVariant) change = format_apply(text, start, end, name);
	apply_change(buffer, change);
}


static guint find_cursor(GtkTextBuffer *buffer) {
	GtkTextIter cursor;

	gtk_text_buffer_get_iter_at_mark(buffer, &cursor, gtk_text_buffer_get_insert(buffer));
	return (guint)gtk_text_iter_get_offset(&cursor);
}


void finish_formatting(GtkTextBuffer *buffer) {
	g_autofree char *text = read_buffer_text(buffer);
	g_autoptr(GVariant) change = format_finish(text, find_cursor(buffer));

	apply_change(buffer, change);
}


gboolean continue_line(GtkTextBuffer *buffer) {
	if (gtk_text_buffer_get_has_selection(buffer))
		return FALSE;
	g_autofree char *text = read_buffer_text(buffer);
	g_autoptr(GVariant) change = format_continue_line(text, find_cursor(buffer));

	apply_change(buffer, change);
	return change != NULL;
}


gboolean find_link(GtkTextBuffer *buffer, char **words, char **address) {
	g_autofree char *text = read_buffer_text(buffer);
	guint start, end, place, length;

	read_selection(buffer, &start, &end);
	g_autoptr(GVariant) link = link_find(text, start, end);
	g_variant_get(link, "(uuss)", &place, &length, words, address);
	return (*address)[0] != 0;
}


void replace_link(GtkTextBuffer *buffer, const char *words, const char *address) {
	g_autofree char *text = read_buffer_text(buffer), *link = link_write(words, address);
	guint start, end, place, length;

	read_selection(buffer, &start, &end);
	g_autoptr(GVariant) old = link_find(text, start, end);
	g_variant_get(old, "(uuss)", &place, &length, NULL, NULL);
	guint after = place + (guint)g_utf8_strlen(link, -1);
	change_text(buffer, place, length, link, after, after);
}


GVariant *find_table(GtkTextBuffer *buffer) {
	g_autofree char *text = read_buffer_text(buffer);
	guint start, end;

	read_selection(buffer, &start, &end);
	return table_find(text, start, end);
}


void replace_table(GtkTextBuffer *buffer, GVariant *table) {
	g_autofree char *text = read_buffer_text(buffer);
	guint start, end;

	read_selection(buffer, &start, &end);
	g_autoptr(GVariant) change = table_write(text, start, end, table);
	apply_change(buffer, change);
}
