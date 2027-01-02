#include "app/fonts.h"
#include "app/preferences.h"
#include "common/app/language.h"
#include "lang/en.h"
#include "widgets/whole-names.h"
#include "window/font-rows.h"

/* The family of each title in the list */
#define FAMILIES "families"


static const char *find_family(AdwComboRow *row, gpointer item) {
	return g_hash_table_lookup(g_object_get_data(G_OBJECT(row), FAMILIES), gtk_string_object_get_string(item));
}


static int compare_families(gconstpointer first, gconstpointer second) {
	return g_utf8_collate(*(const char *const *)first, *(const char *const *)second);
}


/* Most fonts of symbols have no language */
static gboolean can_write(PangoContext *context, const char *family, PangoLanguage *language) {
	/* Any size does, but a font needs one */
	const int SIZE = 12 * PANGO_SCALE;
	g_autoptr(PangoFontDescription) description = pango_font_description_new();
	g_autoptr(PangoFont) font = NULL;
	PangoLanguage **languages;

	pango_font_description_set_family(description, family);
	pango_font_description_set_size(description, SIZE);
	font = pango_context_load_font(context, description);
	languages = font ? pango_font_get_languages(font) : NULL;

	for (guint index = 0; languages && languages[index]; index++)
		if (languages[index] == language)
			return TRUE;
	return FALSE;
}


/* The families on the computer that can write the texts of the app, and the chosen one, by name. The one of the app has a
 * title of its own */
static GPtrArray *list_families(PangoContext *context) {
	GListModel *fonts = G_LIST_MODEL(pango_cairo_font_map_get_default());
	PangoLanguage *language = pango_language_from_string(get_text_language());
	GPtrArray *names = g_ptr_array_new_with_free_func(g_free);

	for (guint index = 0; index < g_list_model_get_n_items(fonts); index++) {
		g_autoptr(PangoFontFamily) family = g_list_model_get_item(fonts, index);
		const char *name = pango_font_family_get_name(family);
		gboolean is_chosen = g_str_equal(name, get_preferences()->font);
		if (!g_str_equal(name, FONT_OF_APP) && (is_chosen || can_write(context, name, language)))
			g_ptr_array_add(names, g_strdup(name));
	}
	g_ptr_array_sort(names, compare_families);
	return names;
}


static void add_font(GtkStringList *titles, GHashTable *families, const char *title, const char *family) {
	gtk_string_list_append(titles, title);
	g_hash_table_insert(families, g_strdup(title), g_strdup(family));
}


/* A font that is gone leaves the one of the app, which is first */
static guint find_chosen(AdwComboRow *row) {
	GListModel *titles = adw_combo_row_get_model(row);

	for (guint index = 0; index < g_list_model_get_n_items(titles); index++) {
		g_autoptr(GtkStringObject) title = g_list_model_get_item(titles, index);
		if (g_str_equal(find_family(row, title), get_preferences()->font))
			return index;
	}
	return 0;
}


static void follow_font(AdwComboRow *row, GParamSpec *spec, gpointer data) {
	Preferences *preferences = get_preferences();

	g_free(preferences->font);
	preferences->font = g_strdup(find_family(row, adw_combo_row_get_selected_item(row)));
	apply_font_choice();
	save_preferences();
}


/* Each font shows its name in its own letters */
static void style_font(GtkSignalListItemFactory *factory, GtkListItem *item, AdwComboRow *row) {
	GtkWidget *name = gtk_widget_get_first_child(gtk_list_item_get_child(item));
	const char *family = find_family(row, gtk_list_item_get_item(item));
	g_autofree char *computer_font = g_str_equal(family, FONT_OF_COMPUTER) ? read_computer_font() : NULL;
	g_autoptr(PangoAttrList) letters = pango_attr_list_new();

	pango_attr_list_insert(letters, pango_attr_family_new(computer_font ? computer_font : family));
	gtk_label_set_attributes(GTK_LABEL(name), letters);
	gtk_widget_add_css_class(name, "font-name");
}


static GtkWidget *create_font_row(void) {
	GtkWidget *row = adw_combo_row_new();
	AdwComboRow *combo = ADW_COMBO_ROW(row);
	g_autoptr(GtkStringList) titles = gtk_string_list_new(NULL);
	GHashTable *families = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	g_autoptr(GPtrArray) names = list_families(gtk_widget_get_pango_context(row));
	g_autoptr(GtkExpression) title = gtk_property_expression_new(GTK_TYPE_STRING_OBJECT, NULL, "string");

	add_font(titles, families, TEXT_APP_FONT, FONT_OF_APP);
	add_font(titles, families, TEXT_SYSTEM_FONT, FONT_OF_COMPUTER);
	for (guint index = 0; index < names->len; index++)
		add_font(titles, families, names->pdata[index], names->pdata[index]);
	g_object_set_data_full(G_OBJECT(row), FAMILIES, families, (GDestroyNotify)g_hash_table_unref);
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), TEXT_FONT);
	adw_combo_row_set_model(combo, G_LIST_MODEL(titles));
	adw_combo_row_set_expression(combo, title);
	g_signal_connect_object(show_whole_names(combo), "bind", G_CALLBACK(style_font), row, 0);
	adw_combo_row_set_search_match_mode(combo, GTK_STRING_FILTER_MATCH_MODE_SUBSTRING);
	adw_combo_row_set_enable_search(combo, TRUE);
	adw_combo_row_set_selected(combo, find_chosen(combo));
	g_signal_connect(row, "notify::selected", G_CALLBACK(follow_font), NULL);
	return row;
}


static GtkWidget *create_font_size_row(void) {
	GtkWidget *row = adw_spin_row_new(get_font_size(), 1, 0);

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), TEXT_FONT_SIZE);
	adw_spin_row_set_numeric(ADW_SPIN_ROW(row), TRUE);
	return row;
}


void add_font_rows(AdwPreferencesGroup *group) {
	adw_preferences_group_add(group, create_font_row());
	adw_preferences_group_add(group, create_font_size_row());
}
