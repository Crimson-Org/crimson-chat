#include "app/preferences.h"
#include "lang/en.h"
#include "wall/chat-wall.h"
#include "widgets/setting-rows.h"
#include "window/color-pair-row.h"

typedef struct {
	ColorPair pair;
	GtkWidget *start_button, *end_button, *reset;
} ColorPairRow;


GtkWidget *create_color_button(const char *tooltip) {
	GtkColorDialog *dialog = gtk_color_dialog_new();
	GtkWidget *button = gtk_color_dialog_button_new(dialog);

	gtk_color_dialog_set_with_alpha(dialog, FALSE);
	gtk_color_dialog_set_title(dialog, tooltip);
	gtk_widget_set_tooltip_text(button, tooltip);
	gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
	return button;
}


static void show_reset(ColorPairRow *colors) {
	const ColorPair *pair = &colors->pair;

	gtk_widget_set_visible(colors->reset, is_own_theme_text(pair->start) || is_own_theme_text(pair->end));
}


static void follow_pair_color(GtkWidget *button, GParamSpec *spec, ColorPairRow *colors) {
	char **color = button == colors->start_button ? colors->pair.start : colors->pair.end;

	g_free(*color);
	*color = gdk_rgba_to_string(gtk_color_dialog_button_get_rgba(GTK_COLOR_DIALOG_BUTTON(button)));
	apply_wall_choice();
	save_preferences();
	show_reset(colors);
}


static void show_pair_color(GtkWidget *button, const char *text) {
	GdkRGBA color;

	if (gdk_rgba_parse(&color, text))
		gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(button), &color);
}


static void click_reset(GtkButton *button, ColorPairRow *colors) {
	show_pair_color(colors->start_button, get_first_theme_text(colors->pair.start));
	show_pair_color(colors->end_button, get_first_theme_text(colors->pair.end));
}


static GtkWidget *add_pair_color(GtkWidget *row, ColorPairRow *colors, const char *name, const char *color) {
	GtkWidget *button = create_color_button(name);

	show_pair_color(button, color);
	g_signal_connect(button, "notify::rgba", G_CALLBACK(follow_pair_color), colors);
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), button);
	return button;
}


GtkWidget *create_color_pair_row(const ColorPair *pair) {
	GtkWidget *row = adw_action_row_new();
	ColorPairRow *colors = g_new0(ColorPairRow, 1);

	colors->pair = *pair;
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), pair->title);
	adw_action_row_set_subtitle(ADW_ACTION_ROW(row), pair->detail);
	colors->reset = create_icon_button("edit-undo-symbolic", TEXT_COLORS_RESET, G_CALLBACK(click_reset), colors);
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), colors->reset);
	colors->start_button = add_pair_color(row, colors, pair->start_name, *pair->start);
	colors->end_button = add_pair_color(row, colors, pair->end_name, *pair->end);
	g_object_set_data_full(G_OBJECT(row), "colors", colors, g_free);
	show_reset(colors);
	return row;
}
