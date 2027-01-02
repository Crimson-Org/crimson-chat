#include <math.h>

#include <adwaita.h>
#include <glib/gstdio.h>

#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "media/media-probe.h"
#include "widgets/pill-button.h"
#include "widgets/setting-rows.h"
#include "widgets/wrapped-label.h"
#include "widgets/zoom-view.h"
#include "window/picture-cropper.h"

typedef struct {
	GtkWidget *parent;
	PictureCropped cropped;
	gpointer data;
	AdwDialog *dialog;
	/* What waits lies over the picture until there is one, and the controls wake up with it */
	GtkWidget *view, *picture, *waiting, *controls;
	GdkPixbuf *whole;
} Cropper;

/* The part of a picture to cut out, which outlives the dialog, and what comes of it */
typedef struct {
	PictureCropped cropped;
	gpointer data;
	GdkPixbuf *whole;
	graphene_rect_t part;
	char *path;
	GdkTexture *picture;
} Crop;


static void free_cropper(gpointer data) {
	Cropper *cropper = data;

	g_object_unref(cropper->parent);
	g_clear_object(&cropper->whole);
	g_free(cropper);
}


static void free_crop(gpointer data) {
	Crop *crop = data;

	g_object_unref(crop->whole);
	g_clear_object(&crop->picture);
	g_free(crop->path);
	g_free(crop);
}


/* No smaller than the frame showed it and no larger than any place shows it, and see-through where the picture does not
 * reach */
static GdkPixbuf *cut_out(GdkPixbuf *whole, const graphene_rect_t *part) {
	const int SMALLEST = 320, LARGEST = 800, BITS = 8;
	int side = (int)ceil(CLAMP(part->size.width, SMALLEST, LARGEST));
	double scale = side / part->size.width, x = -part->origin.x * scale, y = -part->origin.y * scale;
	GdkPixbuf *square = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, BITS, side, side);
	int left = MAX((int)floor(x), 0), top = MAX((int)floor(y), 0);
	int right = MIN((int)ceil(x + gdk_pixbuf_get_width(whole) * scale), side);
	int bottom = MIN((int)ceil(y + gdk_pixbuf_get_height(whole) * scale), side);

	gdk_pixbuf_fill(square, 0);
	gdk_pixbuf_scale(whole, square, left, top, right - left, bottom - top, x, y, scale, scale, GDK_INTERP_BILINEAR);
	return square;
}


static void write_crop(GTask *task, gpointer source, gpointer data, GCancellable *cancellable) {
	Crop *crop = data;
	GError *error = NULL;
	g_autoptr(GdkPixbuf) square = cut_out(crop->whole, &crop->part);
	int file = g_file_open_tmp("picture-XXXXXX.png", &crop->path, &error);

	if (file >= 0) {
		g_close(file, NULL);
		/* Ten times as fast as the usual compression, and only a tenth larger */
		gdk_pixbuf_save(square, crop->path, "png", &error, "compression", "1", NULL);
	}
	if (error) {
		g_task_return_error(task, error);
		return;
	}
	crop->picture = make_texture(square);
	g_task_return_boolean(task, TRUE);
}


static void hand_over_crop(GObject *source, GAsyncResult *result, gpointer data) {
	g_autoptr(GtkWidget) parent = data;
	Crop *crop = g_task_get_task_data(G_TASK(result));
	g_autoptr(GError) error = NULL;
	gboolean is_written = g_task_propagate_boolean(G_TASK(result), &error);
	gboolean is_wanted = gtk_widget_get_root(parent) != NULL;

	if (error)
		g_warning("the cropped picture could not be written: %s", error->message);
	if (is_written && is_wanted)
		crop->cropped(crop->path, crop->picture, crop->data);
	else if (crop->path)
		g_unlink(crop->path);
	if (!is_written && is_wanted)
		gtk_widget_activate_action(parent, "win.show-toast", "s", TEXT_PICTURE_UNUSABLE);
}


static void click_save(GtkButton *button, Cropper *cropper) {
	g_autoptr(GTask) task = g_task_new(NULL, NULL, hand_over_crop, g_object_ref(cropper->parent));
	Crop *crop = g_new0(Crop, 1);

	crop->cropped = cropper->cropped;
	crop->data = cropper->data;
	crop->whole = g_object_ref(cropper->whole);
	crimson_zoom_view_read_framed(CRIMSON_ZOOM_VIEW(cropper->view), &crop->part);
	g_task_set_task_data(task, crop, free_crop);
	g_task_run_in_thread(task, write_crop);
	adw_dialog_close(cropper->dialog);
}


/* A photo of any camera stays sharp when it is zoomed in all the way, and one that is larger still opens fast */
static void read_picture(GTask *task, gpointer source, gpointer file, GCancellable *cancellable) {
	const int LARGEST = 4096;
	g_autofree char *path = g_file_get_path(file);
	GError *error = NULL;
	GdkPixbuf *picture = path ? read_upright_picture(path, LARGEST, LARGEST, &error) : NULL;

	if (picture)
		g_task_return_pointer(task, picture, g_object_unref);
	else if (error)
		g_task_return_error(task, error);
	else
		g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "the file has no path");
}


static void show_picture(GObject *source, GAsyncResult *result, gpointer data) {
	g_autoptr(AdwDialog) dialog = data;
	Cropper *cropper = g_object_get_data(G_OBJECT(dialog), "cropper");
	g_autoptr(GError) error = NULL;

	cropper->whole = g_task_propagate_pointer(G_TASK(result), &error);
	if (error) {
		g_message("a picture to crop could not be read: %s", error->message);
		adw_bin_set_child(ADW_BIN(cropper->waiting), create_wrapped_label(TEXT_PICTURE_UNUSABLE));
		return;
	}
	g_autoptr(GdkTexture) texture = make_texture(cropper->whole);
	gtk_picture_set_paintable(GTK_PICTURE(cropper->picture), GDK_PAINTABLE(texture));
	gtk_widget_set_visible(cropper->waiting, FALSE);
	gtk_widget_set_sensitive(cropper->controls, TRUE);
	fade_in_widget(cropper->picture);
	gtk_widget_grab_focus(cropper->view);
}


static GtkWidget *create_view(Cropper *cropper, gboolean is_space) {
	const int FRAME_SIDE = 320;
	GtkWidget *overlay = gtk_overlay_new(), *frame = adw_bin_new();

	cropper->picture = gtk_picture_new();
	cropper->view = crimson_zoom_view_new(cropper->picture, 0, 0);
	gtk_widget_set_size_request(frame, FRAME_SIDE, FRAME_SIDE);
	gtk_widget_add_css_class(frame, "crop-frame");
	if (is_space)
		gtk_widget_add_css_class(frame, "space");
	crimson_zoom_view_set_frame(CRIMSON_ZOOM_VIEW(cropper->view), frame);
	gtk_widget_add_css_class(cropper->view, "crop-view");
	cropper->waiting = adw_bin_new();
	gtk_widget_set_halign(cropper->waiting, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(cropper->waiting, GTK_ALIGN_CENTER);
	adw_bin_set_child(ADW_BIN(cropper->waiting), create_loading_spinner());
	gtk_overlay_set_child(GTK_OVERLAY(overlay), cropper->view);
	gtk_overlay_add_overlay(GTK_OVERLAY(overlay), cropper->waiting);
	gtk_widget_set_vexpand(overlay, TRUE);
	return overlay;
}


static void click_closer(GtkButton *button, CrimsonZoomView *view) {
	crimson_zoom_view_zoom(view, 1);
}


static void click_farther(GtkButton *button, CrimsonZoomView *view) {
	crimson_zoom_view_zoom(view, -1);
}


static GtkWidget *create_zoom_button(const char *icon, const char *tooltip, GCallback clicked, Cropper *cropper) {
	GtkWidget *button = create_icon_button(icon, tooltip, clicked, cropper->view);

	gtk_widget_add_css_class(button, "circular");
	gtk_widget_set_focus_on_click(button, FALSE);
	return button;
}


static GtkWidget *create_zoom_slider(Cropper *cropper) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL), *slider = create_slider(TEXT_ZOOM, 0, 100, 0);

	g_object_bind_property(cropper->view, "zoom-level", gtk_range_get_adjustment(GTK_RANGE(slider)), "value",
		G_BINDING_BIDIRECTIONAL);
	gtk_widget_set_hexpand(slider, TRUE);
	gtk_box_append(GTK_BOX(box),
		create_zoom_button("list-remove-symbolic", TEXT_FARTHER, G_CALLBACK(click_farther), cropper));
	gtk_box_append(GTK_BOX(box), slider);
	gtk_box_append(GTK_BOX(box), create_zoom_button("list-add-symbolic", TEXT_CLOSER, G_CALLBACK(click_closer), cropper));
	return box;
}


static GtkWidget *create_controls(Cropper *cropper) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_NORMAL);
	GtkWidget *save = create_pill_button(TEXT_SAVE, "suggested-action");

	gtk_box_append(GTK_BOX(box), create_zoom_slider(cropper));
	gtk_box_append(GTK_BOX(box), save);
	gtk_widget_set_margin_top(box, SPACING_NORMAL);
	gtk_widget_set_margin_bottom(box, SPACING_LARGE);
	gtk_widget_set_margin_start(box, SPACING_LARGE);
	gtk_widget_set_margin_end(box, SPACING_LARGE);
	gtk_widget_set_sensitive(box, FALSE);
	g_signal_connect(save, "clicked", G_CALLBACK(click_save), cropper);
	adw_dialog_set_default_widget(cropper->dialog, save);
	return box;
}


/* Enter reaches the default button of a dialog only from a text field */
static GtkEventController *create_enter_key(void) {
	GtkEventController *keys = gtk_shortcut_controller_new();

	gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys), gtk_shortcut_new(
		gtk_shortcut_trigger_parse_string("Return|KP_Enter"), gtk_named_action_new("default.activate")));
	return keys;
}


void open_picture_cropper(GtkWidget *parent, GFile *file, gboolean is_space, PictureCropped cropped, gpointer data) {
	const int WIDTH = 420, HEIGHT = 560;
	GtkWidget *page = adw_toolbar_view_new(), *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	Cropper *cropper = g_new0(Cropper, 1);

	cropper->parent = g_object_ref(parent);
	cropper->cropped = cropped;
	cropper->data = data;
	cropper->dialog = adw_dialog_new();
	g_object_set_data_full(G_OBJECT(cropper->dialog), "cropper", cropper, free_cropper);
	gtk_box_append(GTK_BOX(content), create_view(cropper, is_space));
	cropper->controls = create_controls(cropper);
	gtk_box_append(GTK_BOX(content), cropper->controls);
	gtk_widget_add_controller(content, create_enter_key());
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(page), adw_header_bar_new());
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(page), content);
	adw_dialog_set_title(cropper->dialog, TEXT_CROP_PICTURE);
	adw_dialog_set_content_width(cropper->dialog, WIDTH);
	adw_dialog_set_content_height(cropper->dialog, HEIGHT);
	adw_dialog_set_child(cropper->dialog, page);
	adw_dialog_present(cropper->dialog, parent);

	g_autoptr(GTask) task = g_task_new(NULL, NULL, show_picture, g_object_ref(cropper->dialog));
	g_task_set_task_data(task, g_object_ref(file), g_object_unref);
	g_task_run_in_thread(task, read_picture);
}
