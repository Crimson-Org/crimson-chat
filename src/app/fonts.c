#include "app/fonts.h"
#include "app/preferences.h"
#include "common/app/data-files.h"


static void add_font_files(void) {
	const char *const FILES[] = {"fonts/OpenSans.ttf", "fonts/OpenSans-Italic.ttf"};

	for (guint index = 0; index < G_N_ELEMENTS(FILES); index++) {
		g_autofree char *path = find_data_file(FILES[index]);
		g_autoptr(GError) error = NULL;
		if (!path)
			g_warning("%s is missing", FILES[index]);
		else if (!pango_font_map_add_font_file(pango_cairo_font_map_get_default(), path, &error))
			g_warning("Could not load %s: %s", path, error->message);
	}
}


void load_app_font(void) {
	add_font_files();
	/* GTK reads the fonts of the computer again when they change, and forgets the added ones */
	g_signal_connect(gtk_settings_get_default(), "notify::gtk-fontconfig-timestamp", G_CALLBACK(add_font_files), NULL);
}


/* As CSS writes a name with any letters in it */
static char *quote_family(const char *family) {
	g_autoptr(GString) quoted = g_string_new(family);

	g_string_replace(quoted, "\\", "\\\\", 0);
	g_string_replace(quoted, "\"", "\\\"", 0);
	return g_strdup_printf("\"%s\"", quoted->str);
}


static void show_font_choice(void) {
	static GtkCssProvider *provider;
	const Preferences *preferences = get_preferences();
	/* Another font of the computer would stand in for some that are gone */
	gboolean is_there = pango_font_map_get_family(pango_cairo_font_map_get_default(), preferences->font) != NULL;
	g_autofree char *quoted = quote_family(is_there ? preferences->font : FONT_OF_APP);
	g_autofree char *family = g_str_equal(preferences->font, FONT_OF_COMPUTER) ? g_strdup("") :
		g_strdup_printf("--text-font: %s, \"%s\";", quoted, FONT_OF_APP);
	g_autofree char *style = g_strdup_printf(":root { --text-size: %dpx; %s }", preferences->font_size, family);

	if (!provider) {
		provider = gtk_css_provider_new();
		gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(provider),
			GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
	}
	gtk_css_provider_load_from_string(provider, style);
}


static void follow_font_size(GtkAdjustment *size, gpointer data) {
	get_preferences()->font_size = (int)gtk_adjustment_get_value(size);
	show_font_choice();
	save_preferences();
}


GtkAdjustment *get_font_size(void) {
	static GtkAdjustment *size;

	if (!size) {
		size = g_object_ref_sink(gtk_adjustment_new(get_preferences()->font_size, LEAST_FONT_SIZE, MOST_FONT_SIZE, 1, 1, 0));
		g_signal_connect(size, "value-changed", G_CALLBACK(follow_font_size), NULL);
	}
	return size;
}


void apply_font_choice(void) {
	gtk_adjustment_set_value(get_font_size(), get_preferences()->font_size);
	show_font_choice();
}


char *read_computer_font(void) {
	g_autofree char *name = NULL;

	g_object_get(gtk_settings_get_default(), "gtk-font-name", &name, NULL);
	g_autoptr(PangoFontDescription) font = pango_font_description_from_string(name);
	return g_strdup(pango_font_description_get_family(font));
}
