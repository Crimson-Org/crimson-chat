#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "media/media-menu.h"
#include "media/viewer.h"
#include "rooms/room.h"
#include "widgets/menu-popover.h"
#include "window/browsed-view.h"
#include "window/chat-history.h"

typedef struct {
	Session *session;
	MediaCache *media;
	MediaMenu *menu;
	char *room_id;
	const char *collection;
	MessagePicked picked;
	gpointer data;
} History;

/* The pages of a chat share one list of what loaded, which holds the collection of one of them at a time */
static gboolean belongs_here(gpointer item, gpointer data) {
	History *history = data;

	return g_strcmp0(history->session->browsed_collection, history->collection) == 0;
}


static gboolean has_picture(CrimsonMessage *message) {
	return (message->media_preview[0] || has_hidden_media(message))
		&& (message->media_kind == MEDIA_IMAGE || message->media_kind == MEDIA_VIDEO);
}


static gboolean is_picture(gpointer item, gpointer data) {
	return belongs_here(item, data) && has_picture(item);
}


static gboolean is_other_file(gpointer item, gpointer data) {
	return belongs_here(item, data) && !has_picture(item) && ((CrimsonMessage *)item)->media_kind != MEDIA_NONE;
}


static GListModel *filter_browsed(History *history, GtkCustomFilterFunc is_shown) {
	return G_LIST_MODEL(gtk_filter_list_model_new(g_object_ref(G_LIST_MODEL(history->session->browsed)),
		GTK_FILTER(gtk_custom_filter_new(is_shown, history, NULL))));
}


static void open_menu_of(History *history, CrimsonMessage *message, GtkWidget *widget, double x, double y) {
	set_media_message(history->menu, message);
	open_media_menu(history->menu, widget, x, y);
}


static void open_tile_menu(GtkWidget *tile, double x, double y, gpointer item) {
	open_menu_of(g_object_get_data(G_OBJECT(item), "history"), gtk_list_item_get_item(item), tile, x, y);
}


static void open_row_menu(GtkWidget *row, double x, double y, gpointer history) {
	open_menu_of(history, g_object_get_data(G_OBJECT(row), "message"), row, x, y);
}


static void show_tile_icon(GtkListItem *item, const char *icon) {
	GtkWidget *image = g_object_get_data(G_OBJECT(item), "icon");

	gtk_image_set_from_icon_name(GTK_IMAGE(image), icon);
	gtk_widget_set_visible(image, icon != NULL);
}


static void show_tile_failure(GtkWidget *picture, gpointer item) {
	if (gtk_widget_get_root(picture))
		show_tile_icon(item, "image-missing-symbolic");
}


static void set_up_tile(GtkSignalListItemFactory *factory, GtkListItem *item, History *history) {
	const int HEIGHT = 120;
	GtkWidget *tile = gtk_overlay_new();
	GtkWidget *picture = gtk_picture_new();
	GtkWidget *icon = gtk_image_new();

	gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_COVER);
	gtk_widget_set_size_request(picture, -1, HEIGHT);
	gtk_widget_set_overflow(picture, GTK_OVERFLOW_HIDDEN);
	gtk_widget_add_css_class(picture, "message-picture");
	gtk_widget_add_css_class(icon, "osd");
	gtk_widget_add_css_class(icon, "video-badge");
	gtk_widget_set_halign(icon, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(icon, GTK_ALIGN_CENTER);
	gtk_overlay_set_child(GTK_OVERLAY(tile), picture);
	gtk_overlay_add_overlay(GTK_OVERLAY(tile), icon);
	follow_media_failure(picture, show_tile_failure, item);
	g_object_set_data(G_OBJECT(item), "history", history);
	follow_menu_presses(tile, open_tile_menu, item);
	g_object_set_data(G_OBJECT(item), "picture", picture);
	g_object_set_data(G_OBJECT(item), "icon", icon);
	gtk_list_item_set_child(item, tile);
}


static void bind_tile(GtkSignalListItemFactory *factory, GtkListItem *item, History *history) {
	CrimsonMessage *message = gtk_list_item_get_item(item);

	gboolean is_hidden = has_hidden_media(message), is_video = message->media_kind == MEDIA_VIDEO;

	show_tile_icon(item, is_hidden ? "view-conceal-symbolic" : is_video ? "media-playback-start-symbolic" : NULL);
	show_cached_media(history->media, g_object_get_data(G_OBJECT(item), "picture"), message->media_preview);
	const char *showing = is_video ? TEXT_SHOW_VIDEO : TEXT_SHOW_PICTURE;
	gtk_widget_set_tooltip_text(gtk_list_item_get_child(item), is_hidden ? showing : NULL);
	gtk_list_item_set_accessible_label(item, is_hidden ? showing : message->media_name);
}


static void unbind_tile(GtkSignalListItemFactory *factory, GtkListItem *item, History *history) {
	show_cached_media(history->media, g_object_get_data(G_OBJECT(item), "picture"), "");
}


static void open_tile(GtkGridView *grid, guint position, History *history) {
	g_autoptr(CrimsonMessage) message = g_list_model_get_item(G_LIST_MODEL(gtk_grid_view_get_model(grid)), position);

	if (has_hidden_media(message))
		choose_picture(history->session, message->event_id, TRUE);
	else
		view_message(GTK_WIDGET(grid), history->session, history->media, message);
}


static GtkWidget *create_pictures(History *history) {
	const guint COLUMNS = 3;
	g_autoptr(GListModel) pictures = filter_browsed(history, is_picture);
	GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
	GtkWidget *scroller = gtk_scrolled_window_new();
	GtkWidget *grid = gtk_grid_view_new(GTK_SELECTION_MODEL(gtk_no_selection_new(g_object_ref(pictures))), factory);

	g_signal_connect(factory, "setup", G_CALLBACK(set_up_tile), history);
	g_signal_connect(factory, "bind", G_CALLBACK(bind_tile), history);
	g_signal_connect(factory, "unbind", G_CALLBACK(unbind_tile), history);
	gtk_grid_view_set_min_columns(GTK_GRID_VIEW(grid), COLUMNS);
	gtk_grid_view_set_max_columns(GTK_GRID_VIEW(grid), COLUMNS);
	gtk_grid_view_set_single_click_activate(GTK_GRID_VIEW(grid), TRUE);
	gtk_widget_add_css_class(grid, "picture-grid");
	g_signal_connect(grid, "activate", G_CALLBACK(open_tile), history);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), grid);
	return create_browsed_view(history->session, pictures, scroller, TEXT_NO_PICTURES);
}


static void click_save(GtkButton *button, History *history) {
	CrimsonMessage *message = g_object_get_data(G_OBJECT(button), "message");

	ask_where_to_save(GTK_WIDGET(button), history->session, message->media_name, message->media_file);
}


static GtkWidget *create_file_row(gpointer item, gpointer data) {
	CrimsonMessage *message = item;
	GtkWidget *row = adw_action_row_new();
	GtkWidget *save = gtk_button_new_from_icon_name("document-save-symbolic");
	g_autofree char *time = describe_time(message->time);
	g_autofree char *size = g_format_size(message->media_size);
	g_autofree char *about = message->media_size > 0 ? g_strdup_printf("%s - %s - %s", message->sender, size, time)
		: g_strdup_printf("%s - %s", message->sender, time);

	adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), message->is_voice ? TEXT_VOICE_MESSAGE : message->media_name);
	adw_action_row_set_title_lines(ADW_ACTION_ROW(row), 1);
	adw_action_row_set_subtitle(ADW_ACTION_ROW(row), about);
	gtk_widget_set_tooltip_text(save, TEXT_SAVE);
	gtk_widget_set_valign(save, GTK_ALIGN_CENTER);
	gtk_widget_add_css_class(save, "flat");
	g_object_set_data_full(G_OBJECT(save), "message", g_object_ref(message), g_object_unref);
	g_object_set_data_full(G_OBJECT(row), "message", g_object_ref(message), g_object_unref);
	follow_menu_presses(row, open_row_menu, data);
	g_signal_connect(save, "clicked", G_CALLBACK(click_save), data);
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), save);
	gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
	return row;
}


static void pick_from_history(CrimsonMessage *message, gpointer data) {
	History *history = data;

	history->picked(message, history->data);
}


static GtkWidget *create_files(History *history) {
	g_autoptr(GListModel) files = filter_browsed(history, is_other_file);

	return create_browsed_view(history->session, files, create_message_list(files, create_file_row, pick_from_history, history),
		TEXT_NO_FILES);
}


static void load_history(AdwNavigationPage *page, History *history) {
	browse_chat(history->session, history->room_id, history->collection);
}


static void free_history(gpointer data) {
	History *history = data;

	g_free(history->room_id);
	g_free(history);
}


static AdwNavigationPage *create_page(History *history, GtkWidget *view, const char *title) {
	AdwNavigationPage *page = adw_navigation_page_new_with_tag(view, title, history->collection);

	g_object_set_data_full(G_OBJECT(page), "history", history, free_history);
	g_signal_connect(page, "showing", G_CALLBACK(load_history), history);
	return page;
}


static History *create_history(Session *session, const char *room_id, const char *collection, MessagePicked picked,
	gpointer data) {
	History *history = g_new0(History, 1);

	*history = (History){.session = session, .room_id = g_strdup(room_id), .collection = collection, .picked = picked,
		.data = data};
	return history;
}


static void add_kind(AdwToggleGroup *kinds, GtkStack *stack, GtkWidget *view, const char *name, const char *title) {
	AdwToggle *toggle = adw_toggle_new();

	adw_toggle_set_name(toggle, name);
	adw_toggle_set_label(toggle, title);
	adw_toggle_group_add(kinds, toggle);
	gtk_stack_add_named(stack, view, name);
}


AdwNavigationPage *create_files_page(Session *session, MediaCache *media, const char *room_id, MessagePicked picked,
	gpointer data) {
	History *history = create_history(session, room_id, "files", picked, data);
	GtkWidget *view = adw_toolbar_view_new();
	GtkWidget *kinds = adw_toggle_group_new();
	GtkWidget *stack = gtk_stack_new();

	history->media = media;
	history->menu = create_media_menu(view, session, media, NULL, NULL);
	add_kind(ADW_TOGGLE_GROUP(kinds), GTK_STACK(stack), create_pictures(history), "pictures", TEXT_PICTURES);
	add_kind(ADW_TOGGLE_GROUP(kinds), GTK_STACK(stack), create_files(history), "files", TEXT_FILES);
	g_object_bind_property(kinds, "active-name", stack, "visible-child-name", G_BINDING_SYNC_CREATE);
	gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT_RIGHT);
	gtk_widget_set_margin_start(kinds, SPACING_NORMAL);
	gtk_widget_set_margin_end(kinds, SPACING_NORMAL);
	gtk_widget_set_margin_bottom(kinds, SPACING_NORMAL);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), kinds);
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), stack);
	return create_page(history, view, TEXT_PICTURES_AND_FILES);
}


AdwNavigationPage *create_threads_page(Session *session, const char *room_id, MessagePicked picked, gpointer data) {
	History *history = create_history(session, room_id, "threads", picked, data);
	GtkWidget *view = adw_toolbar_view_new();
	g_autoptr(GListModel) threads = filter_browsed(history, belongs_here);

	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), create_browsed_view(session, threads,
		create_message_list(threads, create_summary_row, pick_from_history, history), TEXT_NO_THREADS));
	return create_page(history, view, TEXT_THREADS);
}
