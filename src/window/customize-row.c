#include "app/chat-look.h"
#include "common/themes/themes.h"
#include "lang/en.h"
#include "widgets/setting-rows.h"
#include "window/customize-row.h"
#include "window/look-page.h"

typedef struct {
	AdwNavigationPage *page;
} OpenPage;


static void free_open_page(gpointer data) {
	OpenPage *open = data;

	g_clear_weak_pointer(&open->page);
	g_free(open);
}


static AdwPreferencesDialog *find_dialog(GtkWidget *row) {
	return ADW_PREFERENCES_DIALOG(gtk_widget_get_ancestor(row, ADW_TYPE_PREFERENCES_DIALOG));
}


static void open_page(GtkWidget *row, OpenPage *open) {
	g_set_weak_pointer(&open->page, create_look_page());
	adw_preferences_dialog_push_subpage(find_dialog(row), open->page);
}


static void show_theme(GtkWidget *row) {
	g_autofree char *title = g_strdup_printf(TEXT_CUSTOMIZE_THEME, find_theme(get_theme_id())->name);
	g_autoptr(GStrvBuilder) own = g_strv_builder_new();

	for (guint part = 0; part < LOOK_PARTS; part++) {
		if (is_own_part(part))
			g_strv_builder_add(own, get_look_part_title(part));
	}
	g_auto(GStrv) titles = g_strv_builder_end(own);
	g_autofree char *list = g_strjoinv(", ", titles);
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
	adw_action_row_set_subtitle(ADW_ACTION_ROW(row), list);
}


GtkWidget *create_customize_row(void) {
	GtkWidget *row = create_opening_row("", "go-next-symbolic");
	OpenPage *open = g_new0(OpenPage, 1);

	/* The name of a theme comes from its file */
	adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
	g_object_set_data_full(G_OBJECT(row), "open", open, free_open_page);
	g_signal_connect(row, "activated", G_CALLBACK(open_page), open);
	/* Also when the page that it opens closes */
	g_signal_connect(row, "map", G_CALLBACK(show_theme), NULL);
	show_theme(row);
	return row;
}


void update_customize_row(GtkWidget *row) {
	OpenPage *open = g_object_get_data(G_OBJECT(row), "open");

	show_theme(row);
	if (open->page)
		adw_preferences_dialog_pop_subpage(find_dialog(row));
}
