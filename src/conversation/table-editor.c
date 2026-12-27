#include <adwaita.h>

#include "common/widgets/spacing.h"
#include "conversation/formatting.h"
#include "conversation/table-editor.h"
#include "lang/en.h"
#include "widgets/css-class.h"
#include "widgets/dialog-toasts.h"
#include "widgets/over-chat.h"

typedef struct {
	GtkTextBuffer *buffer;
	AdwDialog *dialog;
	/* Ends in an empty row and an empty column, so writing in the last one makes room for the next */
	GtkGrid *grid;
	int columns, rows;
	GtkWidget *write;
	gboolean is_new;
} TableEditor;


static void add_cell(TableEditor *editor, int column, int row, const char *text);


static const char *read_cell(TableEditor *editor, int column, int row) {
	return gtk_editable_get_text(GTK_EDITABLE(gtk_grid_get_child_at(editor->grid, column, row)));
}


static void add_row(TableEditor *editor) {
	for (int column = 0; column < editor->columns; column++)
		add_cell(editor, column, editor->rows, "");
	editor->rows++;
}


static void add_column(TableEditor *editor) {
	for (int row = 0; row < editor->rows; row++)
		add_cell(editor, editor->columns, row, "");
	editor->columns++;
}


/* An old table can be emptied, which takes it away. The row and the column that wait for more are faint, since they are
 * not sent */
static void show_state(TableEditor *editor) {
	gboolean has_text = FALSE;

	for (int row = 0; row < editor->rows; row++)
		for (int column = 0; column < editor->columns; column++) {
			has_text |= read_cell(editor, column, row)[0] != '\0';
			set_css_class(gtk_grid_get_child_at(editor->grid, column, row), "spare",
				row == editor->rows - 1 || column == editor->columns - 1);
		}
	gtk_widget_set_sensitive(editor->write, has_text || !editor->is_new);
}


static void follow_typing(GtkEditable *cell, TableEditor *editor) {
	int column, row;

	gtk_grid_query_child(editor->grid, GTK_WIDGET(cell), &column, &row, NULL, NULL);
	if (gtk_editable_get_text(cell)[0]) {
		if (row == editor->rows - 1)
			add_row(editor);
		if (column == editor->columns - 1)
			add_column(editor);
	}
	show_state(editor);
}


/* Enter goes on to the next row, as Tab does to the next cell */
static void press_enter(GtkEntry *cell, TableEditor *editor) {
	int row;

	gtk_grid_query_child(editor->grid, GTK_WIDGET(cell), NULL, &row, NULL, NULL);
	if (row < editor->rows - 1)
		gtk_widget_grab_focus(gtk_grid_get_child_at(editor->grid, 0, row + 1));
}


static void add_cell(TableEditor *editor, int column, int row, const char *text) {
	const int LETTERS = 9;
	GtkWidget *cell = gtk_entry_new();

	gtk_editable_set_text(GTK_EDITABLE(cell), text);
	gtk_editable_set_width_chars(GTK_EDITABLE(cell), LETTERS);
	gtk_widget_set_hexpand(cell, TRUE);
	if (row == 0) {
		gtk_entry_set_placeholder_text(GTK_ENTRY(cell), TEXT_TABLE_HEADING);
		gtk_widget_add_css_class(cell, "table-heading");
	}
	g_signal_connect(cell, "changed", G_CALLBACK(follow_typing), editor);
	g_signal_connect(cell, "activate", G_CALLBACK(press_enter), editor);
	gtk_grid_attach(editor->grid, cell, column, row, 1, 1);
}


static void fill_grid(TableEditor *editor) {
	const int FIRST_COLUMNS = 3, FIRST_ROWS = 3;
	g_autoptr(GVariant) table = find_table(editor->buffer);
	g_autoptr(GVariant) cells = g_variant_get_child_value(table, 1);
	guint columns;

	g_variant_get_child(table, 0, "u", &columns);
	editor->is_new = columns == 0;
	for (gsize index = 0; index < g_variant_n_children(cells); index++) {
		const char *text;
		g_variant_get_child(cells, index, "&s", &text);
		add_cell(editor, (int)(index % columns), (int)(index / columns), text);
	}
	editor->columns = editor->is_new ? FIRST_COLUMNS : (int)columns;
	editor->rows = editor->is_new ? 0 : (int)(g_variant_n_children(cells) / columns);
	while (editor->rows < FIRST_ROWS && editor->is_new)
		add_row(editor);
	if (!editor->is_new) {
		add_row(editor);
		add_column(editor);
	}
}


static void write_cells(TableEditor *editor) {
	g_auto(GVariantBuilder) cells = G_VARIANT_BUILDER_INIT(G_VARIANT_TYPE_STRING_ARRAY);

	for (int row = 0; row < editor->rows; row++)
		for (int column = 0; column < editor->columns; column++)
			g_variant_builder_add(&cells, "s", read_cell(editor, column, row));
	/* It still hears the keys while it closes */
	gtk_widget_set_sensitive(editor->write, FALSE);
	replace_table(editor->buffer, g_variant_new("(uas)", (guint)editor->columns, &cells));
	adw_dialog_close(editor->dialog);
}


static void click_write(GtkButton *button, TableEditor *editor) {
	write_cells(editor);
}


static gboolean press_write(GtkWidget *grid, GVariant *arguments, gpointer data) {
	TableEditor *editor = data;

	if (gtk_widget_get_sensitive(editor->write))
		write_cells(editor);
	return GDK_EVENT_STOP;
}


/* As in the window for a longer message, since Enter alone stays in the text */
static void add_keys(TableEditor *editor) {
	GtkEventController *keys = gtk_shortcut_controller_new();

	gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
	gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys), gtk_shortcut_new(
		gtk_shortcut_trigger_parse_string("<Control>Return|<Control>KP_Enter"),
		gtk_callback_action_new(press_write, editor, NULL)));
	gtk_widget_add_controller(GTK_WIDGET(editor->grid), keys);
}


static void free_editor(gpointer data) {
	TableEditor *editor = data;

	g_object_unref(editor->buffer);
	g_free(editor);
}


void open_table_editor(GtkWidget *parent, GtkTextBuffer *buffer) {
	const int DIALOG_WIDTH = 560, DIALOG_HEIGHT = 300;
	TableEditor *editor = g_new0(TableEditor, 1);
	GtkWidget *view = adw_toolbar_view_new(), *bar = adw_header_bar_new(), *scroller = gtk_scrolled_window_new();
	GtkWidget *grid = gtk_grid_new();

	editor->buffer = g_object_ref(buffer);
	editor->grid = GTK_GRID(grid);
	gtk_grid_set_column_spacing(editor->grid, SPACING_SMALL);
	gtk_grid_set_row_spacing(editor->grid, SPACING_SMALL);
	gtk_widget_add_css_class(grid, "table-editor");
	fill_grid(editor);
	add_keys(editor);
	editor->write = gtk_button_new_with_label(editor->is_new ? TEXT_ADD : TEXT_SAVE);
	gtk_widget_add_css_class(editor->write, "suggested-action");
	g_signal_connect(editor->write, "clicked", G_CALLBACK(click_write), editor);
	show_state(editor);
	adw_header_bar_pack_start(ADW_HEADER_BAR(bar), editor->write);
	gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(scroller), FALSE);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), grid);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), bar);
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), scroller);
	editor->dialog = adw_dialog_new();
	adw_dialog_set_title(editor->dialog, editor->is_new ? TEXT_ADD_TABLE : TEXT_CHANGE_TABLE);
	adw_dialog_set_content_width(editor->dialog, DIALOG_WIDTH);
	adw_dialog_set_content_height(editor->dialog, DIALOG_HEIGHT);
	set_dialog_content(editor->dialog, view);
	adw_dialog_set_focus(editor->dialog, gtk_grid_get_child_at(editor->grid, 0, 0));
	g_object_set_data_full(G_OBJECT(editor->dialog), "table-editor", editor, free_editor);
	/* What it writes belongs in this chat */
	keep_over_chat(editor->dialog);
	adw_dialog_present(editor->dialog, parent);
}
