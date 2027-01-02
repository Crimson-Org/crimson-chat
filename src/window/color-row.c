#include "app/preferences.h"
#include "window/color-row.h"

typedef struct {
	char **color;
	void (*apply)(void);
	GtkColorDialog *dialog;
	GtkWidget *button;
	gulong handler;
} ColorRow;


static void follow_color(GtkColorDialogButton *button, GParamSpec *spec, ColorRow *picked) {
	g_free(*picked->color);
	*picked->color = gdk_rgba_to_string(gtk_color_dialog_button_get_rgba(button));
	picked->apply();
	save_preferences();
}


void show_row_color(GtkWidget *row, const GdkRGBA *color) {
	ColorRow *shown = g_object_get_data(G_OBJECT(row), "color");

	g_signal_handler_block(shown->button, shown->handler);
	gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(shown->button), color);
	g_signal_handler_unblock(shown->button, shown->handler);
}


void name_color_row(GtkWidget *row, const char *title) {
	ColorRow *named = g_object_get_data(G_OBJECT(row), "color");

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
	gtk_widget_set_tooltip_text(named->button, title);
	gtk_color_dialog_set_title(named->dialog, title);
}


GtkWidget *create_color_row(const char *title, char **color, void (*apply)(void)) {
	GtkWidget *row = adw_action_row_new();
	GtkColorDialog *dialog = gtk_color_dialog_new();
	ColorRow *picked = g_new(ColorRow, 1);
	GdkRGBA first;

	gtk_color_dialog_set_with_alpha(dialog, FALSE);
	*picked = (ColorRow){.color = color, .apply = apply, .dialog = dialog, .button = gtk_color_dialog_button_new(dialog)};
	picked->handler = g_signal_connect(picked->button, "notify::rgba", G_CALLBACK(follow_color), picked);
	gtk_widget_set_valign(picked->button, GTK_ALIGN_CENTER);
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), picked->button);
	adw_action_row_set_activatable_widget(ADW_ACTION_ROW(row), picked->button);
	/* The color dialog keeps the button until it closes, also when the row is gone */
	g_object_set_data_full(G_OBJECT(picked->button), "color", picked, g_free);
	g_object_set_data(G_OBJECT(row), "color", picked);
	name_color_row(row, title);
	if (gdk_rgba_parse(&first, *color))
		show_row_color(row, &first);
	return row;
}
