#pragma once

#include <gtk/gtk.h>

typedef enum {
	FORMAT_STYLES,
	FORMAT_WORDS,
	FORMAT_LINES,
	FORMAT_HEADINGS,
} FormatGroup;

/* What a message can have besides plain words, which its menus, buttons and keys all offer */
typedef struct {
	FormatGroup group;
	/* Still to be translated */
	const char *label;
	/* Of the action group "composer", with its target */
	const char *action;
	/* NULL when it is only in a menu */
	const char *icon;
	/* NULL for none */
	const char *key;
} Format;

const Format *list_formats(guint *count);
/* Those of the group, or all of them in sections for -1 */
GMenuModel *create_format_menu(int group);
void add_format_keys(GtkWidget *view);

/* All that the user wrote */
char *read_buffer_text(GtkTextBuffer *buffer);
/* Gives what is selected the format of this name in src/engine/src/formatting.rs, or takes it away when all of it has it.
 * Without a selection that is the word or line at the cursor, or what the user types next */
void apply_format(GtkTextBuffer *buffer, const char *name);
/* Ends the bold and other styles that the user is typing, before the text goes out */
void finish_formatting(GtkTextBuffer *buffer);
/* Goes on with the list or quote at the cursor in a new line, or ends it when the line is empty. Says whether there is one */
gboolean continue_line(GtkTextBuffer *buffer);
/* The words and address of the link at the selection, or what a new one there starts with. Says whether there is one */
gboolean find_link(GtkTextBuffer *buffer, char **words, char **address);
/* Puts a link in place of that. One without an address is only its words */
void replace_link(GtkTextBuffer *buffer, const char *words, const char *address);
/* The table at the selection as (uas): how many columns it has, or 0 without one, and its cells row by row with the
 * headings first */
GVariant *find_table(GtkTextBuffer *buffer);
/* Puts such a table in place of that, or below the selected lines, and takes the reference when it is floating */
void replace_table(GtkTextBuffer *buffer, GVariant *table);
