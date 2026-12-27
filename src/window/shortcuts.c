#include <adwaita.h>

#include "conversation/composer.h"
#include "conversation/formatting.h"
#include "lang/en.h"
#include "spelling/spell-check.h"
#include "window/shortcuts.h"

typedef struct {
	const char *title, *action;
} ListedShortcut;


static void add_shortcut(GtkWidget *group, const char *title, const char *keys) {
	GtkWidget *row = adw_action_row_new();
	guint key;
	GdkModifierType modifiers;

	if (!gtk_accelerator_parse(keys, &key, &modifiers))
		return;
	g_autofree char *name = gtk_accelerator_get_label(key, modifiers);
	g_autoptr(GString) shown = g_string_new(name);
	/* GTK calls the key by the name it has on few keyboards */
	g_autofree char *enter = gtk_accelerator_get_label(GDK_KEY_Return, 0);
	g_string_replace(shown, enter, "Enter", 0);
	GtkWidget *label = gtk_label_new(shown->str);
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), label);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
}


/* The keys come from the application, so the list always tells what they do */
void present_shortcuts(GtkWidget *parent) {
	const ListedShortcut SHORTCUTS[] = {
		{TEXT_SHORTCUT_SEARCH, "win.search"},
		{TEXT_SEARCH_MESSAGES, "win.search-messages"},
		{TEXT_SHORTCUT_PREVIOUS, "win.step-chat(-1)"},
		{TEXT_SHORTCUT_NEXT, "win.step-chat(1)"},
		{TEXT_SHORTCUT_MESSAGES, "win.go-to-messages"},
		{TEXT_SHORTCUT_MEMBERS, "win.show-members"},
		{TEXT_BACK, "win.go-back"},
		{TEXT_SHORTCUT_LARGER, "app.step-font-size(1)"},
		{TEXT_SHORTCUT_SMALLER, "app.step-font-size(-1)"},
		{TEXT_SHORTCUT_NORMAL_SIZE, "app.reset-font-size"},
		{TEXT_SETTINGS, "win.settings"},
		{TEXT_SHORTCUTS, "win.show-shortcuts"},
		{TEXT_SHORTCUT_CLOSE, "window.close"},
		{TEXT_QUIT_APPLICATION, "app.quit"},
	};
	const int WIDTH = 460;
	guint count;
	const Format *formats = list_formats(&count);
	GtkApplication *application = gtk_window_get_application(GTK_WINDOW(gtk_widget_get_root(parent)));
	AdwDialog *dialog = adw_dialog_new();
	GtkWidget *view = adw_toolbar_view_new();
	GtkWidget *page = adw_preferences_page_new();
	GtkWidget *general = adw_preferences_group_new(), *writing = adw_preferences_group_new();

	for (guint index = 0; index < G_N_ELEMENTS(SHORTCUTS); index++) {
		g_auto(GStrv) keys = gtk_application_get_accels_for_action(application, SHORTCUTS[index].action);
		if (keys[0])
			add_shortcut(general, SHORTCUTS[index].title, keys[0]);
	}
	add_shortcut(writing, TEXT_SHORTCUT_SEND, "<Control>Return");
	add_shortcut(writing, TEXT_SHORTCUT_ASIDE, ASIDE_KEY);
	add_shortcut(writing, TEXT_LONGER_MESSAGE, LONG_EDITOR_KEY);
	add_shortcut(writing, TEXT_SHORTCUT_FIX, SPELLING_FIX_KEY);
	for (guint index = 0; index < count; index++) {
		if (formats[index].key)
			add_shortcut(writing, _(formats[index].label), formats[index].key);
	}
	adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(general), TEXT_GENERAL);
	adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(writing), TEXT_WRITING);
	adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(general));
	adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(writing));
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), page);
	adw_dialog_set_title(dialog, TEXT_SHORTCUTS);
	adw_dialog_set_content_width(dialog, WIDTH);
	adw_dialog_set_child(dialog, view);
	adw_dialog_present(dialog, parent);
}
