#include "conversation/delete-messages.h"
#include "lang/en.h"
#include "media/media-menu.h"
#include "media/viewer.h"
#include "widgets/menu-popover.h"

struct MediaMenu {
	GtkWidget *widget;
	Session *session;
	MediaCache *media;
	void (*leave)(gpointer data);
	gpointer data;
	CrimsonMessage *message;
};


static GtkWidget *get_chat_window(MediaMenu *menu) {
	GtkWindow *window = GTK_WINDOW(gtk_widget_get_root(menu->widget)), *chat = gtk_window_get_transient_for(window);

	return GTK_WIDGET(chat ? chat : window);
}


static void leave_for(MediaMenu *menu, const char *action, GVariant *parameter) {
	GtkWidget *window = get_chat_window(menu);

	if (menu->leave)
		menu->leave(menu->data);
	gtk_widget_activate_action_variant(window, action, parameter);
}


static void save_as_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	MediaMenu *menu = data;

	ask_where_to_save(menu->widget, menu->session, menu->message->media_name, menu->message->media_file);
}


static void download_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	MediaMenu *menu = data;
	const char *folder = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD);

	if (folder)
		download_media(menu->session, menu->message->media_file, folder, menu->message->media_name);
	else
		save_as_action(action, parameter, data);
}


/* A picture on its way to the clipboard, which may outlive the menu */
typedef struct {
	GtkWidget *window;
	MediaCache *media;
	char *request;
	GBytes *bytes;
} Copying;


static void free_copying(gpointer data) {
	Copying *copying = data;

	g_object_unref(copying->window);
	g_free(copying->request);
	g_clear_pointer(&copying->bytes, g_bytes_unref);
	g_free(copying);
}


/* The file goes along with what it shows, since only the file still moves where it is pasted, and not every app takes
 * it */
static void put_on_clipboard(GtkPicture *picture, GParamSpec *spec, Copying *copying) {
	GdkPaintable *shown = gtk_picture_get_paintable(picture);
	gsize size;

	if (!shown)
		return;
	const guchar *bytes = g_bytes_get_data(copying->bytes, &size);
	g_autofree char *type = g_content_type_guess(NULL, bytes, size, NULL);
	g_autofree char *mime = g_content_type_get_mime_type(type);
	g_autoptr(GdkPaintable) image = gdk_paintable_get_current_image(shown);
	GdkContentProvider *forms[] = {
		gdk_content_provider_new_for_bytes(mime ? mime : "application/octet-stream", copying->bytes),
		gdk_content_provider_new_typed(GDK_TYPE_TEXTURE, image)};
	g_autoptr(GdkContentProvider) content = gdk_content_provider_new_union(forms, G_N_ELEMENTS(forms));

	gdk_clipboard_set_content(gtk_widget_get_clipboard(copying->window), content);
	gtk_widget_activate_action(copying->window, "win.show-toast", "s", TEXT_COPIED);
}


static void report_copy_failure(GtkWidget *picture, gpointer data) {
	Copying *copying = data;

	gtk_widget_activate_action(copying->window, "win.show-toast", "s", TEXT_CANNOT_SHOW);
}


/* A list shows only previews, so the whole picture may still have to be decoded, which the cache keeps this one for */
static void copy_bytes(GBytes *bytes, gpointer data) {
	Copying *copying = data;
	g_autoptr(GtkWidget) picture = g_object_ref_sink(gtk_picture_new());

	g_object_set_data_full(G_OBJECT(picture), "copying", copying, free_copying);
	if (!bytes) {
		gtk_widget_activate_action(copying->window, "win.show-toast", "s", TEXT_CANNOT_SHOW);
		return;
	}
	copying->bytes = g_bytes_ref(bytes);
	g_signal_connect(picture, "notify::paintable", G_CALLBACK(put_on_clipboard), copying);
	follow_media_failure(picture, report_copy_failure, copying);
	show_cached_media(copying->media, picture, copying->request);
}


static void copy_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	MediaMenu *menu = data;
	Copying *copying = g_new0(Copying, 1);

	*copying = (Copying){g_object_ref(get_chat_window(menu)), menu->media, g_strdup(menu->message->media_file), NULL};
	load_bytes(menu->media, copying->request, copy_bytes, copying);
}


static void go_to_message_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	MediaMenu *menu = data;

	leave_for(menu, "win.go-to-message", g_variant_new("(ss)", menu->message->event_id, menu->message->thread_id));
}


static void forward_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	MediaMenu *menu = data;

	leave_for(menu, "win.forward", g_variant_new_strv((const char *[]){menu->message->event_id}, 1));
}


static void show_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	MediaMenu *menu = data;

	choose_picture(menu->session, menu->message->event_id, TRUE);
}


static void hide_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	MediaMenu *menu = data;

	choose_picture(menu->session, menu->message->event_id, FALSE);
	if (menu->leave)
		menu->leave(menu->data);
}


static void show_all_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	leave_for(data, "win.show-pictures", NULL);
}


static void delete_action(GSimpleAction *action, GVariant *parameter, gpointer data) {
	MediaMenu *menu = data;
	g_autoptr(GPtrArray) messages = g_ptr_array_new_with_free_func(g_object_unref);

	g_ptr_array_add(messages, g_object_ref(menu->message));
	ask_to_delete(menu->widget, menu->session, messages, menu->leave, menu->data);
}


/* A picture that no message holds, such as that of a person, can only be copied and saved */
void open_media_menu(MediaMenu *menu, GtkWidget *widget, double x, double y) {
	g_autoptr(GMenu) items = g_menu_new();
	gboolean is_sent = menu->message->event_id[0] != '\0', is_hidden = has_hidden_media(menu->message);
	gboolean is_video = menu->message->media_kind == MEDIA_VIDEO;
	graphene_point_t point;

	if (is_sent)
		g_menu_append(items, TEXT_GO_TO_MESSAGE, "media.go-to-message");
	if (is_hidden)
		g_menu_append(items, is_video ? TEXT_SHOW_VIDEO : TEXT_SHOW_PICTURE, "media.show");
	else if (menu->message->media_kind == MEDIA_IMAGE)
		g_menu_append(items, TEXT_COPY, "media.copy");
	if (is_sent)
		g_menu_append(items, TEXT_FORWARD, "media.forward");
	if (!is_hidden)
		g_menu_append(items, TEXT_SAVE_AS, "media.save-as");
	if (is_sent && menu->message->media_preview[0])
		g_menu_append(items, is_video ? TEXT_HIDE_VIDEO : TEXT_HIDE_PICTURE, "media.hide");
	if (is_sent && menu->leave)
		g_menu_append(items, TEXT_SHOW_ALL_PICTURES, "media.show-all");
	if (is_sent && can_delete_message(menu->session, menu->message)) {
		g_autoptr(GMenu) apart = g_menu_new();
		g_menu_append(apart, TEXT_DELETE, "media.delete");
		g_menu_append_section(items, NULL, G_MENU_MODEL(apart));
	}
	if (gtk_widget_compute_point(widget, menu->widget, &GRAPHENE_POINT_INIT((float)x, (float)y), &point))
		open_popover_at(create_menu_popover(items), menu->widget, point.x, point.y);
}


void set_media_message(MediaMenu *menu, CrimsonMessage *message) {
	g_set_object(&menu->message, message);
}


static void free_media_menu(gpointer data) {
	MediaMenu *menu = data;

	g_clear_object(&menu->message);
	g_free(menu);
}


MediaMenu *create_media_menu(GtkWidget *widget, Session *session, MediaCache *media, void (*leave)(gpointer data),
	gpointer data) {
	static const GActionEntry ENTRIES[] = {
		{"go-to-message", go_to_message_action, NULL, NULL, NULL, {0}},
		{"copy", copy_action, NULL, NULL, NULL, {0}},
		{"forward", forward_action, NULL, NULL, NULL, {0}},
		{"delete", delete_action, NULL, NULL, NULL, {0}},
		{"save-as", save_as_action, NULL, NULL, NULL, {0}},
		{"download", download_action, NULL, NULL, NULL, {0}},
		{"show", show_action, NULL, NULL, NULL, {0}},
		{"hide", hide_action, NULL, NULL, NULL, {0}},
		{"show-all", show_all_action, NULL, NULL, NULL, {0}},
	};
	MediaMenu *menu = g_new0(MediaMenu, 1);
	g_autoptr(GSimpleActionGroup) actions = g_simple_action_group_new();

	*menu = (MediaMenu){widget, session, media, leave, data, NULL};
	g_action_map_add_action_entries(G_ACTION_MAP(actions), ENTRIES, G_N_ELEMENTS(ENTRIES), menu);
	gtk_widget_insert_action_group(widget, "media", G_ACTION_GROUP(actions));
	g_object_set_data_full(G_OBJECT(widget), "media-menu", menu, free_media_menu);
	return menu;
}
