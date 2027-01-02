#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "media/avatars.h"
#include "widgets/picture-dialog.h"
#include "widgets/saved-entry.h"
#include "window/identity-editor.h"
#include "window/picture-cropper.h"

struct IdentityEditor {
	const IdentityEvents *events;
	gpointer data;
	GtkWidget *group, *picture, *remove, *name, *description;
	/* What each row last showed, so a row the user changed is known */
	char *shown_name, *shown_description, *shown_avatar;
	char *id;
	/* The picture that the user chose, or NULL when they took it away, until the server has it */
	gboolean is_changing;
	GdkTexture *chosen;
	gboolean is_space;
};


/* Shows at once, and the server's own takes its place once it has loaded */
static void change_picture(const char *path, GdkTexture *picture, gpointer data) {
	IdentityEditor *editor = data;

	editor->is_changing = TRUE;
	g_set_object(&editor->chosen, picture);
	/* Only the server's own can be opened */
	show_avatar_button(editor->picture, editor->id, editor->shown_name, "");
	show_avatar_over(editor->picture, GDK_PAINTABLE(picture));
	gtk_widget_set_visible(editor->remove, picture != NULL);
	editor->events->change_picture(path, editor->data);
}


static void open_chosen_picture(GObject *dialog, GAsyncResult *result, gpointer data) {
	g_autoptr(GtkWidget) group = data;
	IdentityEditor *editor = g_object_get_data(G_OBJECT(group), "editor");
	g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(dialog), result, NULL);

	/* The dialog may have closed meanwhile */
	if (file && gtk_widget_get_root(group))
		open_picture_cropper(group, file, editor->is_space, change_picture, editor);
}


static void click_choose(GtkButton *button, IdentityEditor *editor) {
	ask_for_picture(editor->group, NULL, open_chosen_picture, g_object_ref(editor->group));
}


static void click_remove(GtkButton *button, IdentityEditor *editor) {
	change_picture("", NULL, editor);
}


static void apply_name(AdwEntryRow *row, IdentityEditor *editor) {
	g_autofree char *name = g_strstrip(g_strdup(gtk_editable_get_text(GTK_EDITABLE(row))));

	/* Everyone and every chat has a name, so an empty one goes back to the last */
	if (!name[0]) {
		gtk_editable_set_text(GTK_EDITABLE(row), editor->shown_name);
		return;
	}
	g_free(editor->shown_name);
	editor->shown_name = g_strdup(gtk_editable_get_text(GTK_EDITABLE(row)));
	editor->events->rename(name, editor->data);
}


static void apply_description(AdwEntryRow *row, IdentityEditor *editor) {
	g_free(editor->shown_description);
	editor->shown_description = g_strdup(gtk_editable_get_text(GTK_EDITABLE(row)));
	editor->events->describe(editor->shown_description, editor->data);
}


static GtkWidget *add_entry(IdentityEditor *editor, const char *title, GCallback applied) {
	GtkWidget *row = create_saved_entry();

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
	g_signal_connect(row, "apply", applied, editor);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(editor->group), row);
	return row;
}


static void free_editor(gpointer data) {
	IdentityEditor *editor = data;

	g_free(editor->shown_name);
	g_free(editor->shown_description);
	g_free(editor->shown_avatar);
	g_free(editor->id);
	g_clear_object(&editor->chosen);
	g_free(editor);
}


static GtkWidget *create_badge(IdentityEditor *editor, const char *icon, const char *tooltip, GtkAlign side, GCallback clicked) {
	GtkWidget *badge = gtk_button_new_from_icon_name(icon);

	gtk_widget_set_tooltip_text(badge, tooltip);
	gtk_widget_add_css_class(badge, "osd");
	gtk_widget_add_css_class(badge, "circular");
	gtk_widget_add_css_class(badge, "picture-badge");
	gtk_widget_set_halign(badge, side);
	gtk_widget_set_valign(badge, GTK_ALIGN_END);
	g_signal_connect(badge, "clicked", clicked, editor);
	return badge;
}


/* A click on the picture opens it, and the badges in its corners change it and take it away */
static GtkWidget *create_picture_choice(IdentityEditor *editor) {
	const int AVATAR_SIZE = 112;
	GtkWidget *overlay = gtk_overlay_new();
	GtkWidget *choose = create_badge(editor, "camera-photo-symbolic", TEXT_CHOOSE_PICTURE, GTK_ALIGN_END,
		G_CALLBACK(click_choose));

	editor->picture = create_avatar_button(AVATAR_SIZE);
	editor->remove = create_badge(editor, "user-trash-symbolic", TEXT_REMOVE_PICTURE, GTK_ALIGN_START,
		G_CALLBACK(click_remove));
	gtk_overlay_set_child(GTK_OVERLAY(overlay), editor->picture);
	gtk_overlay_add_overlay(GTK_OVERLAY(overlay), editor->remove);
	gtk_overlay_add_overlay(GTK_OVERLAY(overlay), choose);
	gtk_widget_add_css_class(overlay, "picture-choice");
	if (editor->is_space)
		gtk_widget_add_css_class(overlay, "space");
	gtk_widget_set_halign(overlay, GTK_ALIGN_CENTER);
	return overlay;
}


IdentityEditor *add_identity_editor(AdwPreferencesPage *page, gboolean is_space, const IdentityEvents *events,
	gpointer data, AdwPreferencesGroup **rows) {
	AdwPreferencesGroup *picture = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
	IdentityEditor *editor = g_new0(IdentityEditor, 1);

	editor->events = events;
	editor->data = data;
	editor->is_space = is_space;
	editor->group = adw_preferences_group_new();
	editor->shown_name = g_strdup("");
	editor->shown_description = g_strdup("");
	editor->shown_avatar = g_strdup("");
	g_object_set_data_full(G_OBJECT(editor->group), "editor", editor, free_editor);
	adw_preferences_group_add(picture, create_picture_choice(editor));
	adw_preferences_page_add(page, picture);
	adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(editor->group));
	editor->name = add_entry(editor, TEXT_NAME, G_CALLBACK(apply_name));
	if (events->describe)
		editor->description = add_entry(editor, TEXT_DESCRIPTION, G_CALLBACK(apply_description));
	if (rows)
		*rows = ADW_PREFERENCES_GROUP(editor->group);
	return editor;
}


static void show_entry(GtkWidget *row, char **shown, const char *text) {
	gboolean is_typing = !g_str_equal(gtk_editable_get_text(GTK_EDITABLE(row)), *shown);

	if (is_typing || g_str_equal(*shown, text))
		return;
	g_free(*shown);
	*shown = g_strdup(text);
	gtk_editable_set_text(GTK_EDITABLE(row), text);
}


/* A chosen picture stays until the server has another one than before, and then until that one has loaded */
static void show_picture(IdentityEditor *editor, const char *id, const char *name, const char *avatar) {
	gboolean is_new = g_set_str(&editor->shown_avatar, avatar);

	if (editor->is_changing && !is_new)
		return;
	show_avatar_button(editor->picture, id, name, avatar);
	gtk_widget_set_visible(editor->remove, avatar[0] != '\0');
	if (editor->chosen)
		show_avatar_over(editor->picture, GDK_PAINTABLE(editor->chosen));
	g_clear_object(&editor->chosen);
	editor->is_changing = FALSE;
}


void refuse_picture(IdentityEditor *editor) {
	g_clear_object(&editor->chosen);
	editor->is_changing = FALSE;
}


void show_identity(IdentityEditor *editor, const char *id, const char *name, const char *description, const char *avatar) {
	g_set_str(&editor->id, id);
	show_picture(editor, id, name, avatar);
	show_entry(editor->name, &editor->shown_name, name);
	if (editor->description)
		show_entry(editor->description, &editor->shown_description, description);
}
