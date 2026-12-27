#include <string.h>

#include "conversation/message-table.h"
#include "widgets/css-class.h"

struct _CrimsonMessageTable {
	GtkGrid parent_instance;
};

G_DEFINE_FINAL_TYPE(CrimsonMessageTable, crimson_message_table, GTK_TYPE_GRID)


static gboolean has_link(GtkWidget *cell) {
	return strstr(gtk_label_get_label(GTK_LABEL(gtk_widget_get_first_child(cell))), "<a ") != NULL;
}


/* The words of each cell can be selected, so Tab would stop at every one of them */
static gboolean crimson_message_table_focus(GtkWidget *table, GtkDirectionType direction) {
	gboolean goes_back = direction == GTK_DIR_TAB_BACKWARD || direction == GTK_DIR_UP || direction == GTK_DIR_LEFT;
	GtkWidget *cell = gtk_widget_get_focus_child(table);

	if (!cell)
		cell = goes_back ? gtk_widget_get_last_child(table) : gtk_widget_get_first_child(table);
	for (; cell; cell = goes_back ? gtk_widget_get_prev_sibling(cell) : gtk_widget_get_next_sibling(cell))
		if (has_link(cell) && gtk_widget_child_focus(cell, direction))
			return TRUE;
	return FALSE;
}


static void crimson_message_table_class_init(CrimsonMessageTableClass *class) {
	GTK_WIDGET_CLASS(class)->focus = crimson_message_table_focus;
}


static void crimson_message_table_init(CrimsonMessageTable *table) {
	gtk_widget_add_css_class(GTK_WIDGET(table), "message-table");
}


GtkWidget *create_message_table(void) {
	return g_object_new(crimson_message_table_get_type(), NULL);
}


/* A cell wraps before the table has to scroll, though never down to a few letters */
void add_table_cell(CrimsonMessageTable *table, GtkWidget *cell, CellPlace place) {
	const int FEWEST_LETTERS = 12, MOST_LETTERS = 30;
	GtkLabel *label = GTK_LABEL(gtk_widget_get_first_child(cell));

	gtk_label_set_yalign(label, 0);
	gtk_label_set_max_width_chars(label, MOST_LETTERS);
	if (g_utf8_strlen(gtk_label_get_text(label), -1) > FEWEST_LETTERS)
		gtk_label_set_width_chars(label, FEWEST_LETTERS);
	else
		gtk_label_set_wrap(label, FALSE);
	gtk_widget_add_css_class(cell, "message-cell");
	set_css_class(cell, "below", place.row > 0);
	set_css_class(cell, "beside", place.column > 0);
	set_css_class(cell, "table-heading", place.is_heading);
	gtk_grid_attach(GTK_GRID(table), cell, place.column, place.row, 1, 1);
}
