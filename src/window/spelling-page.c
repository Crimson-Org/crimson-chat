#include "app/preferences.h"
#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "spelling/languages.h"
#include "widgets/dialog-search.h"
#include "widgets/setting-rows.h"
#include "window/spelling-page.h"


static void toggle_check(AdwSwitchRow *row, GParamSpec *spec, gpointer data) {
	get_preferences()->checks_spelling = adw_switch_row_get_active(row);
	save_preferences();
	apply_spelling_choice();
}


static void toggle_language(GtkCheckButton *check, CrimsonLanguage *language) {
	choose_language(language, gtk_check_button_get_active(check));
}


static void click_try_again(GtkButton *button, CrimsonLanguage *language) {
	choose_language(language, TRUE);
}


/* What a row shows besides its check takes a while to make, so each row gets it once it is needed */
static void show_dictionary(CrimsonLanguage *language, GtkWidget *row) {
	GtkWidget *sign = g_object_get_data(G_OBJECT(row), "sign");
	gboolean is_lost = language->is_chosen && language->dictionary == DICTIONARY_FAILED;

	if (sign)
		adw_action_row_remove(ADW_ACTION_ROW(row), sign);
	sign = NULL;
	if (is_lost)
		sign = create_suffix_button(TEXT_TRY_AGAIN, G_CALLBACK(click_try_again), language);
	else if (language->is_chosen && language->dictionary == DICTIONARY_LOADING)
		sign = create_loading_spinner();
	if (sign)
		adw_action_row_add_suffix(ADW_ACTION_ROW(row), sign);
	g_object_set_data(G_OBJECT(row), "sign", sign);
	adw_action_row_set_subtitle(ADW_ACTION_ROW(row), is_lost ? TEXT_NOT_DOWNLOADED : NULL);
}


static GtkWidget *create_language_row(CrimsonLanguage *language) {
	GtkWidget *row = adw_action_row_new();
	GtkWidget *check = gtk_check_button_new();

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), language->name);
	gtk_check_button_set_active(GTK_CHECK_BUTTON(check), language->is_chosen);
	gtk_widget_set_valign(check, GTK_ALIGN_CENTER);
	g_signal_connect(check, "toggled", G_CALLBACK(toggle_language), language);
	adw_action_row_add_prefix(ADW_ACTION_ROW(row), check);
	adw_action_row_set_activatable_widget(ADW_ACTION_ROW(row), check);
	g_object_set_data(G_OBJECT(row), "language", language);
	g_signal_connect_object(language, "changed", G_CALLBACK(show_dictionary), row, G_CONNECT_DEFAULT);
	show_dictionary(language, row);
	return row;
}


static gboolean is_named(CrimsonLanguage *language, const char *text) {
	return !text[0] || g_str_match_string(text, language->name, TRUE) || g_str_match_string(text, language->english, TRUE);
}


/* A list box can filter too, but then its round corners stay on rows that the filter hides */
static void find_languages(GtkEditable *search, GtkWidget *list) {
	const char *text = gtk_editable_get_text(search);
	GtkWidget *nothing = g_object_get_data(G_OBJECT(list), "nothing");
	gboolean has_found = FALSE;

	for (GtkWidget *row = gtk_widget_get_first_child(list); row; row = gtk_widget_get_next_sibling(row)) {
		if (row == nothing)
			continue;
		gboolean is_found = is_named(g_object_get_data(G_OBJECT(row), "language"), text);
		gtk_widget_set_visible(row, is_found);
		has_found |= is_found;
	}
	gtk_widget_set_visible(nothing, !has_found);
}


static gboolean is_latin(const CrimsonLanguage *language) {
	return g_unichar_get_script(g_utf8_get_char(language->name)) == G_UNICODE_SCRIPT_LATIN;
}


/* The chosen ones come first, where they stay while the page is open, then those of the computer, and those with other
 * letters than A to Z last */
static int rank_language(const CrimsonLanguage *language) {
	enum { CHOSEN, OF_COMPUTER, LATIN, OTHER };

	return language->is_chosen ? CHOSEN : language->is_of_computer ? OF_COMPUTER : is_latin(language) ? LATIN : OTHER;
}


static int compare_languages(gconstpointer first, gconstpointer second) {
	const CrimsonLanguage *one = *(CrimsonLanguage *const *)first, *other = *(CrimsonLanguage *const *)second;
	int difference = rank_language(one) - rank_language(other);

	return difference ? difference : g_utf8_collate(one->name, other->name);
}


static GtkWidget *create_language_list(GtkWidget *search) {
	GtkWidget *list = gtk_list_box_new();
	GtkWidget *nothing = gtk_label_new(TEXT_NO_LANGUAGE_FOUND);
	g_autoptr(GPtrArray) languages = g_ptr_array_new();

	g_ptr_array_extend(languages, get_languages(), NULL, NULL);
	g_ptr_array_sort(languages, compare_languages);
	for (guint index = 0; index < languages->len; index++)
		gtk_list_box_append(GTK_LIST_BOX(list), create_language_row(g_ptr_array_index(languages, index)));
	gtk_widget_add_css_class(nothing, "dim-label");
	gtk_widget_set_margin_top(nothing, SPACING_LARGE);
	gtk_widget_set_margin_bottom(nothing, SPACING_LARGE);
	gtk_widget_set_visible(nothing, FALSE);
	gtk_list_box_set_placeholder(GTK_LIST_BOX(list), nothing);
	g_object_set_data(G_OBJECT(list), "nothing", nothing);
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(list, "boxed-list");
	gtk_widget_set_margin_top(list, SPACING_NORMAL);
	g_signal_connect_object(search, "search-changed", G_CALLBACK(find_languages), list, G_CONNECT_DEFAULT);
	return list;
}


AdwNavigationPage *create_spelling_page(void) {
	GtkWidget *view = adw_toolbar_view_new();
	GtkWidget *content = adw_preferences_page_new();
	GtkWidget *checking = adw_preferences_group_new(), *languages = adw_preferences_group_new();
	GtkWidget *check = adw_switch_row_new();
	GtkWidget *search = create_dialog_search(TEXT_FIND_LANGUAGE);

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(check), TEXT_SPELL_CHECK);
	adw_switch_row_set_active(ADW_SWITCH_ROW(check), get_preferences()->checks_spelling);
	g_signal_connect(check, "notify::active", G_CALLBACK(toggle_check), NULL);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(checking), check);

	gtk_widget_set_margin_start(search, 0);
	gtk_widget_set_margin_end(search, 0);
	adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(languages), TEXT_LANGUAGES);
	adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(languages), TEXT_LANGUAGES_DETAIL);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(languages), search);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(languages), create_language_list(search));
	g_object_bind_property(check, "active", languages, "sensitive", G_BINDING_SYNC_CREATE);

	adw_preferences_page_add(ADW_PREFERENCES_PAGE(content), ADW_PREFERENCES_GROUP(checking));
	adw_preferences_page_add(ADW_PREFERENCES_PAGE(content), ADW_PREFERENCES_GROUP(languages));
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), content);
	return adw_navigation_page_new_with_tag(view, TEXT_SPELL_CHECK, "spelling");
}
