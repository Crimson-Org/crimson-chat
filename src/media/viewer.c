#include <adwaita.h>

#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "common/widgets/toasts.h"
#include "lang/en.h"
#include "media/media-menu.h"
#include "media/media-stream.h"
#include "media/player.h"
#include "media/viewer.h"
#include "widgets/menu-popover.h"
#include "widgets/window-focus.h"
#include "widgets/zoom-view.h"

typedef struct {
	Session *session;
	MediaCache *media;
	GtkWindow *window;
	/* What fades with the window, the pages that slide past, one for each picture, and what lies over them */
	GtkWidget *frame, *pages, *older, *newer, *bar;
	GtkLabel *title, *time;
	MediaMenu *menu;
	CrimsonMessage *message;
	/* The pictures and videos of the chat that loaded so far, or the ones that wait to be sent, the newest first */
	GListModel *pictures;
	/* What waits to be sent is only there to look at */
	gboolean is_waiting;
	/* The pictures beside the shown one load before the user goes to them */
	GtkWidget *ahead[2];
	/* The viewer asked for the pictures itself, so it also stops them loading */
	gboolean is_browsing;
	gboolean is_closing;
} Viewer;

/* The open viewer and its toasts, or NULL */
static GtkWindow *open_window;
static AdwToastOverlay *open_toasts;


static void save_chosen_file(GObject *dialog, GAsyncResult *result, gpointer data) {
	g_autofree char *request = data;
	Session *session = g_object_get_data(dialog, "session");
	g_autoptr(GError) error = NULL;
	g_autoptr(GFile) file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(dialog), result, &error);
	g_autofree char *path = file ? g_file_get_path(file) : NULL;

	if (error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
		g_warning("the save dialog failed: %s", error->message);
	if (path)
		save_media(session, request, path);
}


void ask_where_to_save(GtkWidget *parent, Session *session, const char *name, const char *request) {
	g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
	GtkRoot *window = gtk_widget_get_root(parent);
	/* The sender names the file, and a name is no path */
	g_autofree char *file_name = g_strdelimit(g_strdup(name), G_DIR_SEPARATOR_S, '_');

	gtk_file_dialog_set_initial_name(dialog, file_name);
	g_object_set_data(G_OBJECT(dialog), "session", session);
	gtk_file_dialog_save(dialog, GTK_IS_WINDOW(window) ? GTK_WINDOW(window) : NULL, NULL, save_chosen_file,
		g_strdup(request));
}


/* A video that loads for the viewer, which may close before it is there */
typedef struct {
	MediaCache *media;
	GtkWidget *stack;
} VideoLoad;


static void show_video(GBytes *bytes, gpointer data) {
	VideoLoad *load = data;
	g_autoptr(GtkMediaStream) stream = bytes ? open_media_stream(bytes) : NULL;

	if (!stream) {
		gtk_stack_set_visible_child_name(GTK_STACK(load->stack), "failed");
		return;
	}
	GtkWidget *video = gtk_video_new_for_media_stream(stream);
	gtk_video_set_autoplay(GTK_VIDEO(video), TRUE);
	gtk_stack_add_named(GTK_STACK(load->stack), video, "video");
	gtk_stack_set_visible_child_name(GTK_STACK(load->stack), "video");
}


static void end_video(GtkWidget *stack, VideoLoad *load) {
	cancel_bytes(load->media, load);
	g_free(load);
}


static GtkWidget *create_video(MediaCache *media, const char *request) {
	GtkWidget *stack = gtk_stack_new();
	VideoLoad *load = g_new(VideoLoad, 1);

	stop_sound();
	*load = (VideoLoad){media, stack};
	gtk_stack_add_named(GTK_STACK(stack), create_loading_spinner(), "loading");
	gtk_stack_add_named(GTK_STACK(stack), gtk_label_new(TEXT_CANNOT_PLAY), "failed");
	g_signal_connect(stack, "destroy", G_CALLBACK(end_video), load);
	load_bytes(media, request, show_video, load);
	return stack;
}


static Viewer *read_viewer(gpointer window) {
	return g_object_get_data(G_OBJECT(window), "viewer");
}


static void show_picture_failure(GtkWidget *picture, gpointer waiting) {
	if (gtk_widget_get_root(picture))
		adw_bin_set_child(ADW_BIN(waiting), gtk_label_new(TEXT_CANNOT_SHOW));
}


/* What the sender said about its size may be wrong */
static void follow_whole_picture(GtkPicture *picture, GParamSpec *spec, CrimsonZoomView *view) {
	crimson_zoom_view_trust_child(view);
}


static gboolean hide_for_paintable(GBinding *binding, const GValue *from, GValue *to, gpointer data) {
	g_value_set_boolean(to, g_value_get_object(from) == NULL);
	return TRUE;
}


/* The picture under a spinner, or under what went wrong, until there is something to see */
static GtkWidget *create_picture_page(Viewer *viewer, CrimsonMessage *message) {
	GtkWidget *picture = gtk_picture_new();
	GtkWidget *page = gtk_overlay_new();
	GtkWidget *waiting = adw_bin_new();

	GtkWidget *view = crimson_zoom_view_new(picture, (int)message->media_width, (int)message->media_height);
	gtk_picture_set_alternative_text(GTK_PICTURE(picture), message->media_name);
	gtk_overlay_set_child(GTK_OVERLAY(page), view);
	adw_bin_set_child(ADW_BIN(waiting), create_loading_spinner());
	gtk_widget_set_can_target(waiting, FALSE);
	gtk_overlay_add_overlay(GTK_OVERLAY(page), waiting);
	g_object_bind_property_full(picture, "paintable", waiting, "visible", G_BINDING_SYNC_CREATE, hide_for_paintable,
		NULL, NULL, NULL);
	follow_media_failure(picture, show_picture_failure, waiting);
	if (show_media_over(viewer->media, picture, message->media_file, message->media_preview))
		crimson_zoom_view_trust_child(CRIMSON_ZOOM_VIEW(view));
	/* Only the whole picture still takes the place of what shows now */
	g_signal_connect_object(picture, "notify::paintable", G_CALLBACK(follow_whole_picture), view, G_CONNECT_DEFAULT);
	return page;
}


static GtkWidget *create_page(Viewer *viewer, CrimsonMessage *message) {
	if (message->media_kind != MEDIA_VIDEO)
		return create_picture_page(viewer, message);
	GtkWidget *page = crimson_zoom_view_new(create_video(viewer->media, message->media_file), (int)message->media_width,
		(int)message->media_height);
	/* The controls at the bottom of the video stay above the bar */
	int bar_height;
	gtk_widget_measure(viewer->bar, GTK_ORIENTATION_VERTICAL, -1, &bar_height, NULL, NULL, NULL);
	gtk_widget_set_margin_bottom(page, bar_height);
	return page;
}


static CrimsonZoomView *get_zoom_view(Viewer *viewer) {
	GtkWidget *page = gtk_stack_get_visible_child(GTK_STACK(viewer->pages));

	return CRIMSON_ZOOM_VIEW(GTK_IS_OVERLAY(page) ? gtk_overlay_get_child(GTK_OVERLAY(page)) : page);
}


/* A page that slid away goes, so its video stops */
static void remove_passed_pages(Viewer *viewer) {
	GtkWidget *shown = gtk_stack_get_visible_child(GTK_STACK(viewer->pages)), *next;

	if (gtk_stack_get_transition_running(GTK_STACK(viewer->pages)))
		return;
	for (GtkWidget *page = gtk_widget_get_first_child(viewer->pages); page; page = next) {
		next = gtk_widget_get_next_sibling(page);
		if (page != shown)
			gtk_stack_remove(GTK_STACK(viewer->pages), page);
	}
}


static void follow_transition(GtkStack *pages, GParamSpec *spec, Viewer *viewer) {
	remove_passed_pages(viewer);
}


static gboolean is_same_message(CrimsonMessage *one, CrimsonMessage *other) {
	return one == other || (one->event_id[0] && g_str_equal(one->event_id, other->event_id));
}


/* Whether the pictures that loaded hold the shown one, which the server may not have yet */
static gboolean find_shown(Viewer *viewer, guint *position) {
	guint count = g_list_model_get_n_items(viewer->pictures);

	for (*position = 0; *position < count; (*position)++) {
		g_autoptr(CrimsonMessage) message = g_list_model_get_item(viewer->pictures, *position);
		if (is_same_message(message, viewer->message))
			return TRUE;
	}
	return FALSE;
}


/* Some messages with a picture, such as stickers, are in no list of the chat's files, and then it ends here */
static gboolean may_come(Viewer *viewer, guint count) {
	g_autoptr(CrimsonMessage) oldest = count > 0 ? g_list_model_get_item(viewer->pictures, count - 1) : NULL;

	return !oldest || oldest->time >= viewer->message->time;
}


static void load_ahead(Viewer *viewer, GtkWidget *picture, guint position) {
	g_autoptr(CrimsonMessage) message = g_list_model_get_item(viewer->pictures, position);

	if (message && message->media_kind == MEDIA_IMAGE)
		show_cached_media(viewer->media, picture, message->media_file);
}


static void show_neighbours(Viewer *viewer) {
	const guint LEAST_AHEAD = 10;
	guint position, count = g_list_model_get_n_items(viewer->pictures);
	gboolean is_known = find_shown(viewer, &position);

	gtk_widget_set_visible(viewer->older, is_known && position + 1 < count);
	gtk_widget_set_visible(viewer->newer, is_known && position > 0);
	if (is_known) {
		load_ahead(viewer, viewer->ahead[0], position + 1);
		load_ahead(viewer, viewer->ahead[1], position - 1);
	}
	if (viewer->message->event_id[0] && !viewer->session->has_all_browsed
		&& (is_known ? position + LEAST_AHEAD >= count : may_come(viewer, count)))
		browse_more(viewer->session);
}


static void follow_pictures(GListModel *browsed, guint position, guint removed, guint added, GtkWindow *window) {
	Viewer *viewer = read_viewer(window);

	if (!viewer->is_closing)
		show_neighbours(viewer);
}


static void show_message(Viewer *viewer, CrimsonMessage *message, GtkStackTransitionType transition) {
	GtkWidget *page = create_page(viewer, message);
	g_autofree char *time = message->time ? describe_time(message->time) : g_strdup("");

	g_set_object(&viewer->message, message);
	set_media_message(viewer->menu, message);
	gtk_stack_add_child(GTK_STACK(viewer->pages), page);
	gtk_stack_set_transition_type(GTK_STACK(viewer->pages), transition);
	gtk_stack_set_visible_child(GTK_STACK(viewer->pages), page);
	remove_passed_pages(viewer);
	gtk_label_set_text(viewer->title, message->sender[0] ? message->sender : message->media_name);
	gtk_label_set_text(viewer->time, time);
	gtk_widget_set_visible(GTK_WIDGET(viewer->time), message->time > 0);
	gtk_window_set_title(viewer->window, message->media_name);
	gtk_window_set_focus(viewer->window, GTK_WIDGET(get_zoom_view(viewer)));
	show_neighbours(viewer);
}


/* A newer picture comes in from the right, as time runs in a chat */
static void step(Viewer *viewer, gboolean is_older) {
	guint position;

	if (!find_shown(viewer, &position) || (!is_older && position == 0))
		return;
	g_autoptr(CrimsonMessage) message = g_list_model_get_item(viewer->pictures, is_older ? position + 1 : position - 1);
	if (message)
		show_message(viewer, message, is_older ? GTK_STACK_TRANSITION_TYPE_SLIDE_RIGHT
			: GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT);
}


static void click_older(GtkButton *button, Viewer *viewer) {
	step(viewer, TRUE);
}


static void click_newer(GtkButton *button, Viewer *viewer) {
	step(viewer, FALSE);
}


static void end_browsing(Viewer *viewer) {
	if (viewer->is_browsing)
		forget_browsed(viewer->session);
	viewer->is_browsing = FALSE;
}


static void close_viewer(Viewer *viewer) {
	const guint FADE_MILLISECONDS = 150;

	if (viewer->is_closing)
		return;
	viewer->is_closing = TRUE;
	end_browsing(viewer);
	gtk_widget_set_can_target(viewer->frame, FALSE);
	g_autoptr(AdwAnimation) fade = adw_timed_animation_new(viewer->frame, gtk_widget_get_opacity(viewer->frame), 0,
		FADE_MILLISECONDS, adw_property_animation_target_new(G_OBJECT(viewer->frame), "opacity"));
	g_signal_connect_object(fade, "done", G_CALLBACK(gtk_window_destroy), viewer->window, G_CONNECT_SWAPPED);
	adw_animation_play(fade);
}


static void click_close(GtkButton *button, Viewer *viewer) {
	close_viewer(viewer);
}


static void click_beside(GtkGestureClick *gesture, int presses, double x, double y, Viewer *viewer) {
	close_viewer(viewer);
}


static void click_turn(GtkButton *button, Viewer *viewer) {
	crimson_zoom_view_turn(get_zoom_view(viewer));
}


static void click_more(GtkButton *button, Viewer *viewer) {
	open_media_menu(viewer->menu, GTK_WIDGET(button), 0, 0);
}


static void open_menu(GtkWidget *frame, double x, double y, gpointer data) {
	Viewer *viewer = data;

	if (!viewer->is_waiting)
		open_media_menu(viewer->menu, frame, x, y);
}


static void make_way(gpointer viewer) {
	close_viewer(viewer);
}


static gboolean press_key(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType modifiers,
	Viewer *viewer) {
	gboolean is_control = (modifiers & GDK_CONTROL_MASK) != 0;

	if (key == GDK_KEY_Escape)
		close_viewer(viewer);
	else if (key == GDK_KEY_Left || key == GDK_KEY_Right)
		step(viewer, key == GDK_KEY_Left);
	else if (key == GDK_KEY_Up || key == GDK_KEY_Down)
		crimson_zoom_view_zoom(get_zoom_view(viewer), key == GDK_KEY_Up ? 1 : -1);
	else if (is_control && !viewer->is_waiting && gdk_keyval_to_lower(key) == GDK_KEY_c)
		gtk_widget_activate_action(viewer->frame, "media.copy", NULL);
	else if (is_control && !viewer->is_waiting && gdk_keyval_to_lower(key) == GDK_KEY_s)
		gtk_widget_activate_action(viewer->frame, "media.save-as", NULL);
	else
		return GDK_EVENT_PROPAGATE;
	return GDK_EVENT_STOP;
}


static GtkWidget *create_button(const char *icon, const char *tooltip) {
	GtkWidget *button = gtk_button_new_from_icon_name(icon);

	gtk_widget_set_tooltip_text(button, tooltip);
	gtk_widget_set_focus_on_click(button, FALSE);
	gtk_widget_add_css_class(button, "circular");
	gtk_widget_add_css_class(button, "flat");
	return button;
}


static GtkWidget *add_side_button(Viewer *viewer, const char *icon, const char *tooltip, GCallback clicked,
	GtkAlign across, GtkAlign down) {
	GtkWidget *button = create_button(icon, tooltip);

	gtk_widget_set_halign(button, across);
	gtk_widget_set_valign(button, down);
	gtk_widget_add_css_class(button, "viewer-button");
	g_signal_connect(button, "clicked", clicked, viewer);
	gtk_overlay_add_overlay(GTK_OVERLAY(viewer->frame), button);
	return button;
}


static GtkLabel *add_line(GtkWidget *lines, const char *css_class) {
	GtkWidget *label = gtk_label_new(NULL);

	gtk_label_set_xalign(GTK_LABEL(label), 0);
	gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
	gtk_widget_add_css_class(label, css_class);
	gtk_box_append(GTK_BOX(lines), label);
	return GTK_LABEL(label);
}


/* Whose picture it is on the left, and what to do with it on the right */
static void add_bottom_bar(Viewer *viewer) {
	GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_NORMAL);
	GtkWidget *lines = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	GtkWidget *download = create_button("folder-download-symbolic", TEXT_DOWNLOAD);
	GtkWidget *turn = create_button("object-rotate-left-symbolic", TEXT_ROTATE);
	GtkWidget *more = create_button("view-more-symbolic", TEXT_MORE);

	gtk_widget_set_visible(download, !viewer->is_waiting);
	gtk_widget_set_visible(more, !viewer->is_waiting);
	viewer->title = add_line(lines, "heading");
	viewer->time = add_line(lines, "caption");
	gtk_widget_set_hexpand(lines, TRUE);
	gtk_widget_set_valign(lines, GTK_ALIGN_CENTER);
	gtk_actionable_set_action_name(GTK_ACTIONABLE(download), "media.download");
	g_signal_connect(turn, "clicked", G_CALLBACK(click_turn), viewer);
	g_signal_connect(more, "clicked", G_CALLBACK(click_more), viewer);
	gtk_box_append(GTK_BOX(bar), lines);
	gtk_box_append(GTK_BOX(bar), download);
	gtk_box_append(GTK_BOX(bar), turn);
	gtk_box_append(GTK_BOX(bar), more);
	gtk_widget_set_valign(bar, GTK_ALIGN_END);
	gtk_widget_add_css_class(bar, "viewer-bar");
	gtk_overlay_add_overlay(GTK_OVERLAY(viewer->frame), bar);
	viewer->bar = bar;
}


/* A click anywhere but on a button closes the viewer */
static void add_input(Viewer *viewer) {
	GtkGesture *click = gtk_gesture_click_new();
	GtkEventController *keys = gtk_event_controller_key_new();

	g_signal_connect(click, "released", G_CALLBACK(click_beside), viewer);
	gtk_widget_add_controller(viewer->frame, GTK_EVENT_CONTROLLER(click));
	follow_menu_presses(viewer->frame, open_menu, viewer);
	g_signal_connect(keys, "key-pressed", G_CALLBACK(press_key), viewer);
	gtk_widget_add_controller(viewer->frame, keys);
}


static gboolean is_viewable(gpointer item, gpointer data) {
	CrimsonMessage *message = item;

	return (message->media_kind == MEDIA_IMAGE || message->media_kind == MEDIA_VIDEO) && !message->hides_pictures;
}


static void free_viewer(gpointer data) {
	Viewer *viewer = data;

	end_browsing(viewer);
	for (guint index = 0; index < G_N_ELEMENTS(viewer->ahead); index++)
		g_object_unref(viewer->ahead[index]);
	g_object_unref(viewer->pictures);
	g_object_unref(viewer->message);
	g_free(viewer);
}


static void create_frame(Viewer *viewer) {
	const guint SLIDE_MILLISECONDS = 200;

	viewer->frame = gtk_overlay_new();
	viewer->menu = create_media_menu(viewer->frame, viewer->session, viewer->media, make_way, viewer);
	viewer->pages = gtk_stack_new();
	gtk_stack_set_transition_duration(GTK_STACK(viewer->pages), SLIDE_MILLISECONDS);
	g_signal_connect(viewer->pages, "notify::transition-running", G_CALLBACK(follow_transition), viewer);
	gtk_overlay_set_child(GTK_OVERLAY(viewer->frame), viewer->pages);
	gtk_widget_add_css_class(viewer->frame, "viewer-frame");
	add_bottom_bar(viewer);
	viewer->older = add_side_button(viewer, "go-previous-symbolic", TEXT_PREVIOUS, G_CALLBACK(click_older),
		GTK_ALIGN_START, GTK_ALIGN_CENTER);
	viewer->newer = add_side_button(viewer, "go-next-symbolic", TEXT_NEXT, G_CALLBACK(click_newer), GTK_ALIGN_END,
		GTK_ALIGN_CENTER);
	add_side_button(viewer, "window-close-symbolic", TEXT_CLOSE, G_CALLBACK(click_close), GTK_ALIGN_END, GTK_ALIGN_START);
	add_input(viewer);
}


/* The chat info lists the same pictures while it is open, and then the viewer goes on with that list */
static void start_browsing(Viewer *viewer) {
	Session *session = viewer->session;

	if (g_strcmp0(session->browsed_room_id, session->open_room_id) == 0
		&& g_strcmp0(session->browsed_collection, "files") == 0)
		return;
	browse_chat(session, session->open_room_id, "files");
	viewer->is_browsing = TRUE;
}


static void open_viewer(GtkWidget *parent, Session *session, MediaCache *media, CrimsonMessage *message,
	GListModel *waiting) {
	Viewer *viewer = g_new0(Viewer, 1);
	GtkWidget *toasts = adw_toast_overlay_new();

	viewer->session = session;
	viewer->media = media;
	viewer->is_waiting = waiting != NULL;
	viewer->window = GTK_WINDOW(adw_window_new());
	g_object_set_data_full(G_OBJECT(viewer->window), "viewer", viewer, free_viewer);
	for (guint index = 0; index < G_N_ELEMENTS(viewer->ahead); index++)
		viewer->ahead[index] = g_object_ref_sink(gtk_picture_new());
	if (message->event_id[0])
		start_browsing(viewer);
	viewer->pictures = G_LIST_MODEL(gtk_filter_list_model_new(
		g_object_ref(waiting ? waiting : G_LIST_MODEL(session->browsed)),
		GTK_FILTER(gtk_custom_filter_new(is_viewable, NULL, NULL))));
	create_frame(viewer);
	adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(toasts), viewer->frame);
	adw_window_set_content(ADW_WINDOW(viewer->window), toasts);
	g_set_weak_pointer(&open_window, viewer->window);
	g_set_weak_pointer(&open_toasts, ADW_TOAST_OVERLAY(toasts));
	gtk_widget_add_css_class(GTK_WIDGET(viewer->window), "viewer");
	tidy_focus_ring(viewer->window);
	gtk_window_set_transient_for(viewer->window, GTK_WINDOW(gtk_widget_get_root(parent)));
	gtk_window_set_destroy_with_parent(viewer->window, TRUE);
	gtk_window_set_modal(viewer->window, TRUE);
	gtk_window_fullscreen(viewer->window);
	show_message(viewer, message, GTK_STACK_TRANSITION_TYPE_NONE);
	/* After the filter, which follows the same list */
	g_signal_connect_object(session->browsed, "items-changed", G_CALLBACK(follow_pictures), viewer->window,
		G_CONNECT_AFTER);
	fade_in_widget(viewer->frame);
	gtk_window_present(viewer->window);
}


/* Who opens a video that waits has asked for it */
void view_message(GtkWidget *parent, Session *session, MediaCache *media, CrimsonMessage *message) {
	if (message->hides_pictures)
		choose_picture(session, message->event_id, TRUE);
	open_viewer(parent, session, media, message, NULL);
}


void view_waiting(GtkWidget *parent, Session *session, MediaCache *media, GListModel *files, CrimsonMessage *shown) {
	open_viewer(parent, session, media, shown, files);
}


void view_picture(GtkWidget *parent, Session *session, MediaCache *media, const char *name, const char *request) {
	g_autoptr(GVariant) fields = g_variant_ref_sink(g_variant_new_parsed("{'media-kind': <'image'>, 'media-name': <%s>, "
		"'media-file': <%s>}", name, request));
	g_autoptr(CrimsonMessage) message = crimson_message_new(fields);

	view_message(parent, session, media, message);
}


void close_open_viewer(void) {
	if (open_window)
		close_viewer(read_viewer(open_window));
}


gboolean show_viewer_toast(const char *text) {
	if (!open_toasts)
		return FALSE;
	adw_toast_overlay_add_toast(open_toasts, create_message_toast(text));
	return TRUE;
}
