#include <glib/gstdio.h>

#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "media/avatars.h"
#include "widgets/picture-dialog.h"
#include "widgets/saved-entry.h"
#include "window/identity-editor.h"

struct IdentityEditor {
	const IdentityEvents *events;
	gpointer data;
	GtkWidget *group, *avatar, *badge, *name, *description;
	gboolean has_picture;
	/* What each row last showed, so a row the user changed is known */
	char *shown_name, *shown_description;
};


/* A picture is as wide as it is high, cut from the middle, and no larger than any place shows it */
static GdkPixbuf *make_square(GdkPixbuf *whole) {
	const int LARGEST = 800;
	g_autoptr(GdkPixbuf) turned = gdk_pixbuf_apply_embedded_orientation(whole);
	int width = gdk_pixbuf_get_width(turned), height = gdk_pixbuf_get_height(turned);
	int side = MIN(width, height);
	g_autoptr(GdkPixbuf) square = gdk_pixbuf_new_subpixbuf(turned, (width - side) / 2, (height - side) / 2, side, side);

	return side <= LARGEST ? g_steal_pointer(&square)
		: gdk_pixbuf_scale_simple(square, LARGEST, LARGEST, GDK_INTERP_BILINEAR);
}


/* A large picture takes a while to read and to write again */
static void write_square(GTask *task, gpointer source, gpointer file, GCancellable *cancellable) {
	GError *error = NULL;
	g_autoptr(GFileInputStream) stream = g_file_read(file, NULL, &error);
	g_autoptr(GdkPixbuf) whole = stream ? gdk_pixbuf_new_from_stream(G_INPUT_STREAM(stream), NULL, &error) : NULL;
	g_autoptr(GdkPixbuf) square = whole ? make_square(whole) : NULL;
	g_autofree char *path = NULL;
	int written = square ? g_file_open_tmp("picture-XXXXXX.png", &path, &error) : -1;

	if (written >= 0) {
		g_close(written, NULL);
		gdk_pixbuf_save(square, path, "png", &error, NULL);
	}
	if (error)
		g_task_return_error(task, error);
	else
		g_task_return_pointer(task, g_steal_pointer(&path), g_free);
}


static void use_picture(GObject *source, GAsyncResult *result, gpointer data) {
	g_autoptr(GtkWidget) group = data;
	IdentityEditor *editor = g_object_get_data(G_OBJECT(group), "editor");
	g_autoptr(GError) error = NULL;
	g_autofree char *path = g_task_propagate_pointer(G_TASK(result), &error);

	if (error)
		g_warning("the picture could not be used: %s", error->message);
	/* The dialog closed meanwhile, and what it was about may be gone */
	if (!gtk_widget_get_root(group))
		return;
	if (error)
		gtk_widget_activate_action(group, "win.show-toast", "s", TEXT_PICTURE_UNUSABLE);
	else
		editor->events->change_picture(path, editor->data);
}


static void open_chosen_picture(GObject *dialog, GAsyncResult *result, gpointer data) {
	g_autoptr(GtkWidget) group = data;
	g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(dialog), result, NULL);

	if (!file || !gtk_widget_get_root(group))
		return;
	g_autoptr(GTask) task = g_task_new(NULL, NULL, use_picture, g_object_ref(group));
	g_task_set_task_data(task, g_object_ref(file), g_object_unref);
	g_task_run_in_thread(task, write_square);
}


static void click_choose(GtkButton *button, IdentityEditor *editor) {
	ask_for_picture(editor->group, NULL, open_chosen_picture, g_object_ref(editor->group));
}


static void click_badge(GtkButton *button, IdentityEditor *editor) {
	if (editor->has_picture)
		editor->events->change_picture("", editor->data);
	else
		click_choose(button, editor);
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
	g_free(editor);
}


/* The picture itself is the button that changes it, and the badge in its corner removes it, or adds the first one */
static GtkWidget *create_picture_choice(IdentityEditor *editor) {
	const int AVATAR_SIZE = 112;
	GtkWidget *overlay = gtk_overlay_new();
	GtkWidget *change = gtk_button_new();

	editor->avatar = adw_avatar_new(AVATAR_SIZE, NULL, TRUE);
	gtk_button_set_child(GTK_BUTTON(change), editor->avatar);
	gtk_widget_set_tooltip_text(change, TEXT_CHOOSE_PICTURE);
	gtk_widget_add_css_class(change, "picture-button");
	g_signal_connect(change, "clicked", G_CALLBACK(click_choose), editor);
	editor->badge = gtk_button_new();
	gtk_widget_add_css_class(editor->badge, "osd");
	gtk_widget_add_css_class(editor->badge, "circular");
	gtk_widget_add_css_class(editor->badge, "picture-badge");
	gtk_widget_set_halign(editor->badge, GTK_ALIGN_END);
	gtk_widget_set_valign(editor->badge, GTK_ALIGN_END);
	g_signal_connect(editor->badge, "clicked", G_CALLBACK(click_badge), editor);
	gtk_overlay_set_child(GTK_OVERLAY(overlay), change);
	gtk_overlay_add_overlay(GTK_OVERLAY(overlay), editor->badge);
	gtk_widget_add_css_class(overlay, "picture-choice");
	gtk_widget_set_halign(overlay, GTK_ALIGN_CENTER);
	return overlay;
}


IdentityEditor *add_identity_editor(AdwPreferencesPage *page, const IdentityEvents *events, gpointer data,
	AdwPreferencesGroup **rows) {
	AdwPreferencesGroup *picture = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
	IdentityEditor *editor = g_new0(IdentityEditor, 1);

	editor->events = events;
	editor->data = data;
	editor->group = adw_preferences_group_new();
	editor->shown_name = g_strdup("");
	editor->shown_description = g_strdup("");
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


void show_identity(IdentityEditor *editor, const char *name, const char *description, const char *avatar) {
	show_avatar(ADW_AVATAR(editor->avatar), name, avatar);
	editor->has_picture = avatar[0] != '\0';
	gtk_button_set_icon_name(GTK_BUTTON(editor->badge),
		editor->has_picture ? "user-trash-symbolic" : "image-x-generic-symbolic");
	gtk_widget_set_tooltip_text(editor->badge, editor->has_picture ? TEXT_REMOVE_PICTURE : TEXT_CHOOSE_PICTURE);
	show_entry(editor->name, &editor->shown_name, name);
	if (editor->description)
		show_entry(editor->description, &editor->shown_description, description);
}
