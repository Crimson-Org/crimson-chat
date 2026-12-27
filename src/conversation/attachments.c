#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "app/preferences.h"
#include "common/storage/key-store.h"
#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "conversation/attachments.h"
#include "conversation/labels.h"
#include "lang/en.h"
#include "media/media-probe.h"
#include "media/viewer.h"
#include "session/engine.h"
#include "widgets/menu-popover.h"
#include "widgets/side-scroller.h"

/* Pasted pictures wait here until they are sent */
#define PASTED_FOLDER "pasted"

struct Attachments {
	Session *session;
	MediaCache *media;
	void (*changed)(gpointer data);
	gpointer data;
	GtkWidget *scroller, *row;
	gboolean can_write;
	/* The batch of each chat and thread that has files waiting, and the batches put aside there */
	GHashTable *waiting, *aside;
	/* The batches that the user sent, until their last file is in the chat */
	GPtrArray *leaving;
};

/* The files for one chat or thread, in the order they go out */
typedef struct {
	Attachments *owner;
	char *room, *thread;
	GPtrArray *files;
	gboolean is_sent;
} Batch;

/* What there is to read of a new file: one on the disk, or what the clipboard held, which has no file yet */
typedef struct {
	char *path;
	GdkTexture *texture;
	/* A picture that moves, which a texture cannot hold */
	GInputStream *copied;
	char *copied_mime;
	/* The largest size that the server takes, or 0 for any */
	gint64 limit;
} FileSource;

typedef struct {
	char *path, *mime;
	/* What the app made only to send it, such as a pasted picture */
	gboolean is_temporary;
	gboolean can_shrink;
	MediaFacts facts;
	/* How loud a voice message is along the way, or NULL for any other file */
	GVariant *waveform;
	/* The preview as others get it, unless the file is as small */
	GBytes *preview;
	const char *preview_mime;
} ReadFile;

typedef struct {
	/* NULL once the user took the file away */
	Batch *batch;
	/* NULL until the file is read */
	ReadFile *file;
	/* What the session calls it, once it is sent */
	gint64 number;
	/* Whether a picture goes out exactly as it is, and whether all do, here and in later messages */
	GSimpleAction *is_original, *are_original;
	GtkWidget *tile, *button, *picture, *play, *about, *icon, *name, *spinner, *quality;
} Attachment;

/* The chat that was open when the user asked for files, since the answer may come after they left it */
typedef struct {
	Attachments *owner;
	char *room, *thread;
	/* The field to paste into when nothing of what was copied is a file */
	GtkTextView *field;
} Place;


static void free_source(gpointer data) {
	FileSource *source = data;

	g_free(source->path);
	g_free(source->copied_mime);
	g_clear_object(&source->texture);
	g_clear_object(&source->copied);
	g_free(source);
}


static void free_read_file(gpointer data) {
	ReadFile *file = data;

	if (file->is_temporary && file->path)
		g_unlink(file->path);
	g_free(file->path);
	g_free(file->mime);
	g_clear_object(&file->facts.preview);
	g_clear_pointer(&file->preview, g_bytes_unref);
	g_clear_pointer(&file->waveform, g_variant_unref);
	g_free(file);
}


static void clear_attachment(gpointer data) {
	Attachment *attachment = data;

	g_clear_pointer(&attachment->file, free_read_file);
	g_object_unref(attachment->is_original);
	g_object_unref(attachment->are_original);
	g_object_unref(attachment->tile);
}


static void release_attachment(gpointer attachment) {
	g_rc_box_release_full(attachment, clear_attachment);
}


/* The file may still be read, which then finds that nobody waits for it */
static void leave_batch(gpointer data) {
	Attachment *attachment = data;

	GtkWidget *row = gtk_widget_get_parent(attachment->tile);

	attachment->batch = NULL;
	if (row)
		gtk_box_remove(GTK_BOX(row), attachment->tile);
	release_attachment(attachment);
}


static void free_batch(gpointer data) {
	Batch *batch = data;

	g_ptr_array_unref(batch->files);
	g_free(batch->room);
	g_free(batch->thread);
	g_free(batch);
}


static char *describe_place(const char *room, const char *thread) {
	return g_strdup_printf("%s %s", room, thread ? thread : "");
}


static Batch *find_batch(Attachments *attachments, const char *room, const char *thread) {
	g_autofree char *place = describe_place(room, thread);

	return g_hash_table_lookup(attachments->waiting, place);
}


static char *describe_open_place(Attachments *attachments) {
	Session *session = attachments->session;

	return describe_place(session->open_room_id ? session->open_room_id : "", session->open_thread_id);
}


static Batch *find_open_batch(Attachments *attachments) {
	g_autofree char *place = describe_open_place(attachments);

	return g_hash_table_lookup(attachments->waiting, place);
}


static Batch *create_batch(Attachments *attachments, const char *room, const char *thread) {
	Batch *batch = g_new0(Batch, 1);

	batch->owner = attachments;
	batch->room = g_strdup(room);
	batch->thread = g_strdup(thread);
	batch->files = g_ptr_array_new_with_free_func(leave_batch);
	return batch;
}


static Batch *take_batch(Attachments *attachments, const char *room, const char *thread) {
	Batch *batch = find_batch(attachments, room, thread);

	if (!batch) {
		batch = create_batch(attachments, room, thread);
		g_hash_table_insert(attachments->waiting, describe_place(room, thread), batch);
	}
	return batch;
}


gboolean has_attachments(Attachments *attachments) {
	return find_open_batch(attachments) != NULL;
}


static void refresh_row(Attachments *attachments) {
	gtk_widget_set_visible(attachments->scroller, attachments->can_write && gtk_widget_get_first_child(attachments->row));
}


static void report_change(Attachments *attachments) {
	refresh_row(attachments);
	attachments->changed(attachments->data);
}


static void forget_batch(Batch *batch) {
	Attachments *attachments = batch->owner;
	g_autofree char *place = describe_place(batch->room, batch->thread);

	if (batch->is_sent)
		g_ptr_array_remove(attachments->leaving, batch);
	else
		g_hash_table_remove(g_hash_table_lookup(attachments->aside, place) == batch ? attachments->aside
			: attachments->waiting, place);
}


static gboolean is_on(GSimpleAction *action) {
	g_autoptr(GVariant) state = g_action_get_state(G_ACTION(action));

	return g_variant_get_boolean(state);
}


static void give_attachment(Attachment *attachment) {
	Session *session = attachment->batch->owner->session;
	ReadFile *file = attachment->file;
	OutgoingFile outgoing = {.path = file->path, .mime = file->mime, .width = file->facts.width,
		.height = file->facts.height, .duration = file->facts.duration, .waveform = file->waveform,
		.is_original = is_on(attachment->is_original)};

	if (file->preview) {
		outgoing.preview = file->preview;
		outgoing.preview_mime = file->preview_mime;
		outgoing.preview_width = gdk_pixbuf_get_width(file->facts.preview);
		outgoing.preview_height = gdk_pixbuf_get_height(file->facts.preview);
	}
	give_file(session, attachment->number, &outgoing);
}


static void remove_attachment(Attachment *attachment) {
	Batch *batch = attachment->batch;
	Attachments *attachments = batch->owner;

	g_ptr_array_remove(batch->files, attachment);
	if (batch->files->len == 0)
		forget_batch(batch);
	report_change(attachments);
}


static Attachment *find_sent(Attachments *attachments, gint64 number) {
	for (guint place = 0; place < attachments->leaving->len; place++) {
		Batch *batch = attachments->leaving->pdata[place];
		for (guint index = 0; index < batch->files->len; index++) {
			Attachment *attachment = batch->files->pdata[index];
			if (attachment->number == number)
				return attachment;
		}
	}
	return NULL;
}


/* Nothing about a file changes once it is on its way */
static void set_changeable(Attachment *attachment, gboolean is_changeable) {
	gtk_widget_set_sensitive(attachment->button, is_changeable);
	g_simple_action_set_enabled(attachment->is_original, is_changeable);
}


/* A voice message shows only now, since it went out without waiting here */
static void wait_again(Attachment *attachment) {
	Batch *sent = attachment->batch;
	Batch *waiting = take_batch(sent->owner, sent->room, sent->thread);
	guint index = 0;

	g_ptr_array_find(sent->files, attachment, &index);
	g_ptr_array_steal_index(sent->files, index);
	g_ptr_array_add(waiting->files, attachment);
	attachment->batch = waiting;
	set_changeable(attachment, TRUE);
	if (!gtk_widget_get_parent(attachment->tile) && waiting == find_open_batch(waiting->owner))
		gtk_box_append(GTK_BOX(waiting->owner->row), attachment->tile);
	if (sent->files->len == 0)
		forget_batch(sent);
	report_change(waiting->owner);
}


void let_sent_file_go(Attachments *attachments, gint64 number, gboolean is_done) {
	Attachment *attachment = find_sent(attachments, number);

	if (attachment && is_done)
		remove_attachment(attachment);
	else if (attachment)
		wait_again(attachment);
}


gboolean has_sent_files(Attachments *attachments) {
	return attachments->leaving->len > 0;
}


static gboolean is_video(const ReadFile *file) {
	return g_str_has_prefix(file->mime, "video/");
}


/* The app itself names what was pasted */
static char *name_file(const ReadFile *file) {
	if (file->waveform)
		return g_strdup(TEXT_VOICE_MESSAGE);
	return file->is_temporary ? g_strdup("") : g_path_get_basename(file->path);
}


static CrimsonMessage *describe_waiting(const ReadFile *file) {
	g_autofree char *name = name_file(file);
	g_autoptr(GVariant) fields = g_variant_ref_sink(g_variant_new_parsed("{'media-kind': <%s>, 'media-name': <%s>, "
		"'media-file': <%s>, 'media-width': <%x>, 'media-height': <%x>}", is_video(file) ? "video" : "image", name,
		file->path, (gint64)file->facts.width, (gint64)file->facts.height));

	return crimson_message_new(fields);
}


static void click_tile(GtkButton *button, Attachment *attachment) {
	Attachments *attachments = attachment->batch->owner;
	GPtrArray *files = attachment->batch->files;
	g_autoptr(GListStore) waiting = g_list_store_new(CRIMSON_TYPE_MESSAGE);
	g_autoptr(CrimsonMessage) shown = NULL;

	for (guint index = files->len; index > 0; index--) {
		Attachment *other = files->pdata[index - 1];
		if (!other->file || !other->file->facts.preview)
			continue;
		g_autoptr(CrimsonMessage) message = describe_waiting(other->file);
		g_list_store_append(waiting, message);
		if (other == attachment)
			g_set_object(&shown, message);
	}
	view_waiting(GTK_WIDGET(button), attachments->session, attachments->media, G_LIST_MODEL(waiting), shown);
}


/* Only what can be looked at takes a click */
static void set_viewable(Attachment *attachment, gboolean is_viewable) {
	gtk_widget_set_can_target(attachment->button, is_viewable);
	gtk_widget_set_focusable(attachment->button, is_viewable);
}


static void show_read_file(Attachment *attachment) {
	ReadFile *file = attachment->file;
	g_autofree char *name = name_file(file);
	g_autoptr(GIcon) icon = g_content_type_get_symbolic_icon(file->mime);

	gtk_widget_set_visible(attachment->spinner, FALSE);
	gtk_widget_set_visible(attachment->about, !file->facts.preview);
	gtk_widget_set_visible(attachment->play, file->facts.preview && is_video(file));
	gtk_widget_set_visible(attachment->quality, file->can_shrink);
	set_viewable(attachment, file->facts.preview != NULL);
	gtk_image_set_from_gicon(GTK_IMAGE(attachment->icon), icon);
	gtk_label_set_text(GTK_LABEL(attachment->name), name);
	gtk_widget_set_tooltip_text(attachment->tile, name[0] ? name : NULL);
	if (file->facts.preview) {
		g_autoptr(GdkTexture) texture = make_texture(file->facts.preview);
		gtk_picture_set_paintable(GTK_PICTURE(attachment->picture), GDK_PAINTABLE(texture));
	}
}


static gboolean write_copied_file(GInputStream *copied, const char *path) {
	g_autoptr(GFile) file = g_file_new_for_path(path);
	g_autoptr(GFileOutputStream) output = g_file_create(file, G_FILE_CREATE_PRIVATE, NULL, NULL);

	return output && g_output_stream_splice(G_OUTPUT_STREAM(output), copied, G_OUTPUT_STREAM_SPLICE_CLOSE_SOURCE
		| G_OUTPUT_STREAM_SPLICE_CLOSE_TARGET, NULL, NULL) > 0;
}


static char *save_pasted_picture(FileSource *source) {
	g_autofree char *folder = get_cache_file_path(PASTED_FOLDER);
	g_autofree char *name = g_strdup_printf("%" G_GINT64_FORMAT ".%s", g_get_real_time(),
		source->copied ? strrchr(source->copied_mime, '/') + 1 : "png");
	char *path = g_build_filename(folder, name, NULL);

	if (make_private_folder(folder) && (source->copied ? write_copied_file(source->copied, path)
		: gdk_texture_save_to_png(source->texture, path))) {
		make_file_private(path);
		return path;
	}
	g_warning("a pasted picture could not be saved to %s", path);
	g_free(path);
	return NULL;
}


static char *find_mime(const char *path) {
	g_autoptr(GFile) file = path ? g_file_new_for_path(path) : NULL;
	g_autoptr(GFileInfo) info = file ? g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE,
		G_FILE_QUERY_INFO_NONE, NULL, NULL) : NULL;
	const char *type = info ? g_file_info_get_content_type(info) : NULL;
	char *mime = type ? g_content_type_get_mime_type(type) : NULL;

	return mime ? mime : g_strdup("application/octet-stream");
}


/* How large a picture becomes is known only once it goes out */
static gboolean is_sendable(const ReadFile *file, gint64 limit, GError **error) {
	GStatBuf about;

	if (!file->path || g_stat(file->path, &about) != 0 || !S_ISREG(about.st_mode)) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, TEXT_FILE_UNREADABLE);
		return FALSE;
	}
	if (limit > 0 && about.st_size > limit && !file->can_shrink) {
		g_autofree char *name = g_path_get_basename(file->path);
		g_autofree char *most = g_format_size((guint64)limit);
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, TEXT_FILE_TOO_LARGE, name, most);
		return FALSE;
	}
	return TRUE;
}


/* The error is for the user. The file may sit in a slow folder, so a thread reads it */
static void read_source(GTask *task, gpointer origin, gpointer data, GCancellable *cancellable) {
	FileSource *source = data;
	GError *error = NULL;
	ReadFile *file = g_new0(ReadFile, 1);

	file->path = source->path ? g_strdup(source->path) : save_pasted_picture(source);
	file->is_temporary = !source->path;
	file->mime = find_mime(file->path);
	/* To open anything else, such as a pipe, could take forever */
	file->can_shrink = file->path && g_file_test(file->path, G_FILE_TEST_IS_REGULAR) && picture_can_shrink(file->path);
	if (!is_sendable(file, source->limit, &error)) {
		free_read_file(file);
		g_task_return_error(task, error);
		return;
	}
	file->facts = probe_media(file->path, file->mime);
	GdkPixbuf *preview = file->facts.preview;
	gboolean is_smaller = preview && (gdk_pixbuf_get_width(preview) < file->facts.width || is_video(file));
	if (is_smaller)
		file->preview = encode_preview(preview, &file->preview_mime);
	g_task_return_pointer(task, file, free_read_file);
}


static void finish_reading(GObject *origin, GAsyncResult *result, gpointer data) {
	Attachment *attachment = data;
	g_autoptr(GError) error = NULL;
	ReadFile *file = g_task_propagate_pointer(G_TASK(result), &error);
	Batch *batch = attachment->batch;

	attachment->file = file;
	if (batch && file) {
		show_read_file(attachment);
		if (batch->is_sent)
			give_attachment(attachment);
	} else if (batch) {
		send_notice(batch->owner->session, error->message);
		if (batch->is_sent)
			give_file(batch->owner->session, attachment->number, NULL);
	}
	/* The batch goes with its last file, so nothing reads it after that */
	if (batch && !file)
		remove_attachment(attachment);
	release_attachment(attachment);
}


/* The icon and name of a file that has no picture */
static GtkWidget *create_about(Attachment *attachment) {
	GtkWidget *about = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_TIGHT);

	attachment->icon = gtk_image_new();
	gtk_image_set_icon_size(GTK_IMAGE(attachment->icon), GTK_ICON_SIZE_LARGE);
	attachment->name = create_centered_label("attachment-name");
	gtk_label_set_wrap(GTK_LABEL(attachment->name), FALSE);
	gtk_label_set_ellipsize(GTK_LABEL(attachment->name), PANGO_ELLIPSIZE_MIDDLE);
	gtk_box_append(GTK_BOX(about), attachment->icon);
	gtk_box_append(GTK_BOX(about), attachment->name);
	gtk_widget_set_valign(about, GTK_ALIGN_END);
	gtk_widget_set_visible(about, FALSE);
	return about;
}


static GtkWidget *create_play_sign(void) {
	GtkWidget *sign = gtk_image_new_from_icon_name("media-playback-start-symbolic");

	gtk_widget_add_css_class(sign, "osd");
	gtk_widget_add_css_class(sign, "attachment-play");
	gtk_widget_set_halign(sign, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(sign, GTK_ALIGN_CENTER);
	gtk_widget_set_visible(sign, FALSE);
	return sign;
}


static GtkWidget *create_remove_button(void) {
	GtkWidget *remove = gtk_button_new_from_icon_name("window-close-symbolic");

	gtk_widget_set_tooltip_text(remove, TEXT_REMOVE);
	gtk_widget_add_css_class(remove, "osd");
	gtk_widget_add_css_class(remove, "circular");
	gtk_widget_add_css_class(remove, "attachment-remove");
	gtk_widget_set_halign(remove, GTK_ALIGN_END);
	gtk_widget_set_valign(remove, GTK_ALIGN_START);
	gtk_widget_set_focus_on_click(remove, FALSE);
	gtk_actionable_set_action_name(GTK_ACTIONABLE(remove), "attachment.remove");
	return remove;
}


static GtkWidget *create_quality_button(void) {
	GtkWidget *button = gtk_toggle_button_new_with_label(TEXT_HQ);

	gtk_actionable_set_action_name(GTK_ACTIONABLE(button), "attachment.full-quality");
	gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, TEXT_FULL_QUALITY, -1);
	gtk_widget_set_tooltip_text(button, TEXT_HQ_MEANING);
	gtk_widget_add_css_class(button, "osd");
	gtk_widget_add_css_class(button, "attachment-quality");
	gtk_widget_set_halign(button, GTK_ALIGN_START);
	gtk_widget_set_valign(button, GTK_ALIGN_END);
	gtk_widget_set_focus_on_click(button, FALSE);
	gtk_widget_set_visible(button, FALSE);
	return button;
}


static gboolean are_all_original(const Batch *batch) {
	for (guint index = 0; index < batch->files->len; index++) {
		Attachment *attachment = batch->files->pdata[index];
		if (attachment->file && attachment->file->can_shrink && !is_on(attachment->is_original))
			return FALSE;
	}
	return TRUE;
}


/* The first picture of a later message starts with the choice for all */
static void choose_for_all(GSimpleAction *action, GVariant *parameter, Attachment *attachment) {
	GPtrArray *files = attachment->batch->files;
	gboolean is_original = !is_on(action);

	for (guint index = 0; index < files->len; index++)
		g_simple_action_set_state(((Attachment *)files->pdata[index])->is_original, g_variant_new_boolean(is_original));
	get_preferences()->sends_full_quality = is_original;
	save_preferences();
}


static void choose_remove(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Attachment *attachment = data;

	if (attachment->batch->is_sent)
		give_file(attachment->batch->owner->session, attachment->number, NULL);
	remove_attachment(attachment);
}


static void choose_remove_all(GSimpleAction *action, GVariant *parameter, gpointer data) {
	Attachment *attachment = data;

	drop_attachments(attachment->batch->owner);
}


static void open_file_menu(GtkWidget *tile, double x, double y, gpointer data) {
	Attachment *attachment = data;
	g_autoptr(GMenu) items = g_menu_new(), qualities = g_menu_new(), removals = g_menu_new();

	if (attachment->batch->is_sent)
		return;
	if (gtk_widget_get_visible(attachment->quality)) {
		g_simple_action_set_state(attachment->are_original,
			g_variant_new_boolean(get_preferences()->sends_full_quality && are_all_original(attachment->batch)));
		g_menu_append(qualities, TEXT_FULL_QUALITY, "attachment.full-quality");
		g_menu_append(qualities, TEXT_ALL_FULL_QUALITY, "attachment.all-full-quality");
	}
	g_menu_append(removals, TEXT_REMOVE, "attachment.remove");
	if (attachment->batch->files->len > 1)
		g_menu_append(removals, TEXT_REMOVE_ALL, "attachment.remove-all");
	g_menu_append_section(items, NULL, G_MENU_MODEL(qualities));
	g_menu_append_section(items, NULL, G_MENU_MODEL(removals));
	open_popover_at(create_menu_popover(items), tile, x, y);
}


/* A new picture starts like the newest one that waits, and the first one like the last choice for all */
static gboolean starts_original(const Batch *batch) {
	for (guint index = batch->files->len; index > 0; index--) {
		Attachment *other = batch->files->pdata[index - 1];
		if (!other->file || other->file->can_shrink)
			return is_on(other->is_original);
	}
	return get_preferences()->sends_full_quality;
}


static void add_choices(Attachment *attachment, GtkWidget *tile) {
	static const GActionEntry REMOVALS[] = {
		{"remove", choose_remove, NULL, NULL, NULL, {0}},
		{"remove-all", choose_remove_all, NULL, NULL, NULL, {0}},
	};
	g_autoptr(GSimpleActionGroup) actions = g_simple_action_group_new();
	gboolean is_original = starts_original(attachment->batch);

	attachment->is_original = g_simple_action_new_stateful("full-quality", NULL, g_variant_new_boolean(is_original));
	attachment->are_original = g_simple_action_new_stateful("all-full-quality", NULL, g_variant_new_boolean(is_original));
	g_signal_connect(attachment->are_original, "activate", G_CALLBACK(choose_for_all), attachment);
	g_action_map_add_action(G_ACTION_MAP(actions), G_ACTION(attachment->is_original));
	g_action_map_add_action(G_ACTION_MAP(actions), G_ACTION(attachment->are_original));
	g_action_map_add_action_entries(G_ACTION_MAP(actions), REMOVALS, G_N_ELEMENTS(REMOVALS), attachment);
	gtk_widget_insert_action_group(tile, "attachment", G_ACTION_GROUP(actions));
	attachment->quality = create_quality_button();
	gtk_overlay_add_overlay(GTK_OVERLAY(tile), attachment->quality);
	follow_menu_presses(tile, open_file_menu, attachment);
}


static GtkWidget *create_tile(Attachment *attachment) {
	const int SIDE = 96;
	GtkWidget *tile = gtk_overlay_new(), *layers = gtk_overlay_new();
	GtkWidget *frame = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

	/* The picture lies over the frame, since it would ask for its own size inside it */
	gtk_widget_set_size_request(frame, SIDE, SIDE);
	attachment->picture = gtk_picture_new();
	gtk_picture_set_content_fit(GTK_PICTURE(attachment->picture), GTK_CONTENT_FIT_COVER);
	attachment->about = create_about(attachment);
	attachment->play = create_play_sign();
	attachment->spinner = create_loading_spinner();
	gtk_overlay_set_child(GTK_OVERLAY(layers), frame);
	gtk_overlay_add_overlay(GTK_OVERLAY(layers), attachment->picture);
	gtk_overlay_add_overlay(GTK_OVERLAY(layers), attachment->about);
	gtk_overlay_add_overlay(GTK_OVERLAY(layers), attachment->play);
	gtk_overlay_add_overlay(GTK_OVERLAY(layers), attachment->spinner);

	attachment->button = gtk_button_new();
	gtk_button_set_child(GTK_BUTTON(attachment->button), layers);
	gtk_widget_set_overflow(attachment->button, GTK_OVERFLOW_HIDDEN);
	gtk_widget_add_css_class(attachment->button, "attachment");
	gtk_widget_set_focus_on_click(attachment->button, FALSE);
	g_signal_connect(attachment->button, "clicked", G_CALLBACK(click_tile), attachment);
	set_viewable(attachment, FALSE);
	gtk_overlay_set_child(GTK_OVERLAY(tile), attachment->button);
	add_choices(attachment, tile);
	gtk_overlay_add_overlay(GTK_OVERLAY(tile), create_remove_button());
	return tile;
}


/* GTK scrolls only to what has its place, which a new tile gets in its first frame */
static gboolean scroll_to_tile(GtkWidget *tile, GdkFrameClock *clock, gpointer data) {
	GtkWidget *viewport = gtk_widget_get_ancestor(tile, GTK_TYPE_VIEWPORT);

	if (gtk_widget_get_width(tile) == 0)
		return G_SOURCE_CONTINUE;
	gtk_viewport_scroll_to(GTK_VIEWPORT(viewport), tile, NULL);
	return G_SOURCE_REMOVE;
}


static Attachment *create_attachment(Batch *batch) {
	Attachment *attachment = g_rc_box_new0(Attachment);

	attachment->batch = batch;
	attachment->tile = g_object_ref_sink(create_tile(attachment));
	g_ptr_array_add(batch->files, attachment);
	return attachment;
}


/* Takes the source. The tile stands there at once, and shows the file when it is read */
static void add_attachment(const Place *place, FileSource *source) {
	Attachments *attachments = place->owner;
	Batch *batch = take_batch(attachments, place->room, place->thread);
	Attachment *attachment = create_attachment(batch);
	g_autoptr(GTask) task = g_task_new(NULL, NULL, finish_reading, g_rc_box_acquire(attachment));

	source->limit = attachments->session->upload_limit;
	g_task_set_task_data(task, source, free_source);
	g_task_run_in_thread(task, read_source);
	if (batch != find_open_batch(attachments))
		return;
	gtk_box_append(GTK_BOX(attachments->row), attachment->tile);
	gtk_widget_add_tick_callback(attachment->tile, scroll_to_tile, NULL, NULL);
	report_change(attachments);
}


/* A file without a local path, such as one on a phone that is not mounted, cannot be read, so it is left out */
static gboolean attach_local_file(const Place *place, GFile *file) {
	char *path = g_file_get_path(file);

	if (!path) {
		g_autofree char *uri = g_file_get_uri(file);
		g_message("a file without a local path is not sent: %s", uri);
		send_notice(place->owner->session, TEXT_FILE_UNREADABLE);
		return FALSE;
	}
	FileSource *source = g_new0(FileSource, 1);
	source->path = path;
	add_attachment(place, source);
	return TRUE;
}


static Place *new_place(Attachments *attachments, ChatAddress chat, GtkTextView *field) {
	Place *place = g_new0(Place, 1);

	*place = (Place){attachments, g_strdup(chat.room_id), g_strdup(chat.thread_id), NULL};
	g_set_weak_pointer(&place->field, field);
	return place;
}


static void free_place(Place *place) {
	g_clear_weak_pointer(&place->field);
	g_free(place->room);
	g_free(place->thread);
	g_free(place);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Place, free_place)


static gboolean attach_files(const Place *place, GdkFileList *list) {
	GSList *files = gdk_file_list_get_files(list);
	gboolean is_any_there = FALSE;

	for (GSList *file = files; file; file = file->next)
		is_any_there |= attach_local_file(place, file->data);
	g_slist_free(files);
	return is_any_there;
}


gboolean attach_file_list(Attachments *attachments, ChatAddress chat, GdkFileList *list) {
	g_autoptr(Place) place = new_place(attachments, chat, NULL);

	return place->room && attach_files(place, list);
}


void accept_files(GtkWidget *widget,
	gboolean (*dropped)(GtkDropTarget *target, const GValue *files, double x, double y, gpointer data), gpointer data) {
	GtkDropTarget *drop = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);

	/* Before a field to write in, which would take the files as text */
	gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(drop), GTK_PHASE_CAPTURE);
	g_signal_connect(drop, "drop", G_CALLBACK(dropped), data);
	gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(drop));
}


static gboolean has_local_file(GdkFileList *list) {
	GSList *files = gdk_file_list_get_files(list);
	gboolean is_any_there = FALSE;

	for (GSList *file = files; file; file = file->next)
		is_any_there |= g_file_peek_path(file->data) != NULL;
	g_slist_free(files);
	return is_any_there;
}


static void attach_picked(GObject *dialog, GAsyncResult *result, gpointer data) {
	g_autoptr(GError) error = NULL;
	g_autoptr(GListModel) files = gtk_file_dialog_open_multiple_finish(GTK_FILE_DIALOG(dialog), result, &error);
	g_autoptr(Place) place = data;

	if (error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
		g_warning("the file dialog failed: %s", error->message);
	if (!files)
		return;
	for (guint index = 0; index < g_list_model_get_n_items(files); index++) {
		g_autoptr(GFile) file = g_list_model_get_item(files, index);
		attach_local_file(place, file);
	}
}


void pick_attachments(Attachments *attachments) {
	g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
	GtkRoot *window = gtk_widget_get_root(attachments->scroller);

	if (!attachments->session->open_room_id)
		return;
	gtk_file_dialog_set_title(dialog, TEXT_SEND_FILES);
	gtk_file_dialog_open_multiple(dialog, GTK_IS_WINDOW(window) ? GTK_WINDOW(window) : NULL, NULL, attach_picked,
		new_place(attachments, get_open_address(attachments->session), NULL));
}


/* Only a window of its own for a message tells where the files are, since the message field shows them */
static void tell_of_files(const Place *place) {
	if (place->field)
		gtk_widget_activate_action(GTK_WIDGET(place->field), "composer.tell-of-files", NULL);
}


static void insert_pasted_text(GObject *clipboard, GAsyncResult *result, gpointer data) {
	g_autoptr(GtkTextView) field = data;
	g_autofree char *text = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(clipboard), result, NULL);

	/* A list of addresses ends each one with a line break */
	if (text)
		gtk_text_buffer_insert_at_cursor(gtk_text_view_get_buffer(field), g_strchomp(text), -1);
}


static void report_unreadable(const Place *place, const GError *error) {
	g_warning("what was copied could not be read: %s", error->message);
	send_notice(place->owner->session, TEXT_FILE_UNREADABLE);
}


/* Copied web addresses also arrive as a list of files, and none of them is local, so they paste as text */
static void attach_copied_files(GObject *clipboard, GAsyncResult *result, gpointer data) {
	g_autoptr(GError) error = NULL;
	const GValue *value = gdk_clipboard_read_value_finish(GDK_CLIPBOARD(clipboard), result, &error);
	g_autoptr(Place) place = data;

	if (!value) {
		report_unreadable(place, error);
	} else if (has_local_file(g_value_get_boxed(value))) {
		attach_files(place, g_value_get_boxed(value));
		tell_of_files(place);
	} else if (place->field) {
		gdk_clipboard_read_text_async(GDK_CLIPBOARD(clipboard), NULL, insert_pasted_text, g_object_ref(place->field));
	}
}


static void attach_copied_picture(GObject *clipboard, GAsyncResult *result, gpointer data) {
	g_autoptr(GError) error = NULL;
	GdkTexture *texture = gdk_clipboard_read_texture_finish(GDK_CLIPBOARD(clipboard), result, &error);
	g_autoptr(Place) place = data;

	if (!texture) {
		report_unreadable(place, error);
		return;
	}
	FileSource *source = g_new0(FileSource, 1);
	source->texture = texture;
	add_attachment(place, source);
	tell_of_files(place);
}


static void attach_moving_picture(GObject *clipboard, GAsyncResult *result, gpointer data) {
	g_autoptr(GError) error = NULL;
	const char *mime = NULL;
	GInputStream *copied = gdk_clipboard_read_finish(GDK_CLIPBOARD(clipboard), result, &mime, &error);
	g_autoptr(Place) place = data;

	if (!copied) {
		report_unreadable(place, error);
		return;
	}
	FileSource *source = g_new0(FileSource, 1);
	source->copied = copied;
	source->copied_mime = g_strdup(mime);
	add_attachment(place, source);
	tell_of_files(place);
}


/* Files copied in a file manager are sent as files, and a copied picture, such as a screenshot, as a picture. Anything
 * with text pastes as text, since a spreadsheet's cells also come as a picture of them */
gboolean attach_pasted(Attachments *attachments, ChatAddress chat, GtkTextView *field) {
	static const char *MOVING[] = {"image/gif", "image/webp", "image/apng", NULL};
	GdkClipboard *clipboard = gtk_widget_get_clipboard(GTK_WIDGET(field));
	/* Another app's clipboard lists only its MIME types, such as text/uri-list, which GTK reads as files */
	g_autoptr(GdkContentFormats) formats = gdk_content_formats_union_deserialize_gtypes(
		gdk_content_formats_ref(gdk_clipboard_get_formats(clipboard)));
	gboolean has_files = gdk_content_formats_contain_gtype(formats, GDK_TYPE_FILE_LIST);
	gboolean has_picture = gdk_content_formats_contain_gtype(formats, GDK_TYPE_TEXTURE)
		&& !gdk_content_formats_contain_gtype(formats, G_TYPE_STRING);
	gboolean may_move = FALSE;

	if (!chat.room_id || (!has_files && !has_picture))
		return FALSE;
	for (const char **mime = MOVING; *mime; mime++)
		may_move |= gdk_content_formats_contain_mime_type(formats, *mime);
	Place *place = new_place(attachments, chat, field);
	if (has_files)
		gdk_clipboard_read_value_async(clipboard, GDK_TYPE_FILE_LIST, G_PRIORITY_DEFAULT, NULL, attach_copied_files, place);
	else if (may_move)
		gdk_clipboard_read_async(clipboard, MOVING, G_PRIORITY_DEFAULT, NULL, attach_moving_picture, place);
	else
		gdk_clipboard_read_texture_async(clipboard, NULL, attach_copied_picture, place);
	return TRUE;
}


static void show_batch(Batch *batch) {
	for (guint index = 0; index < batch->files->len; index++)
		gtk_box_append(GTK_BOX(batch->owner->row), ((Attachment *)batch->files->pdata[index])->tile);
}


void show_attachments(Attachments *attachments, gboolean can_write) {
	Session *session = attachments->session;
	Batch *waiting = find_open_batch(attachments);
	GtkWidget *tile;

	attachments->can_write = can_write;
	while ((tile = gtk_widget_get_first_child(attachments->row)))
		gtk_box_remove(GTK_BOX(attachments->row), tile);
	for (guint index = 0; index < attachments->leaving->len; index++) {
		Batch *batch = attachments->leaving->pdata[index];
		if (g_strcmp0(batch->room, session->open_room_id) == 0 && g_strcmp0(batch->thread, session->open_thread_id) == 0)
			show_batch(batch);
	}
	if (waiting)
		show_batch(waiting);
	report_change(attachments);
}


static Batch *steal_batch(GHashTable *batches, const char *place) {
	g_autofree char *kept_place = NULL;
	Batch *batch = NULL;

	g_hash_table_steal_extended(batches, place, (gpointer *)&kept_place, (gpointer *)&batch);
	return batch;
}


void swap_attachments(Attachments *attachments) {
	g_autofree char *place = describe_open_place(attachments);
	Batch *waiting = steal_batch(attachments->waiting, place);
	Batch *aside = steal_batch(attachments->aside, place);

	if (waiting)
		g_hash_table_insert(attachments->aside, g_strdup(place), waiting);
	if (aside)
		g_hash_table_insert(attachments->waiting, g_strdup(place), aside);
	if (waiting || aside)
		show_attachments(attachments, attachments->can_write);
}


gboolean has_attachments_aside(Attachments *attachments) {
	g_autofree char *place = describe_open_place(attachments);

	return g_hash_table_contains(attachments->aside, place);
}


void drop_attachments(Attachments *attachments) {
	Batch *batch = find_open_batch(attachments);

	if (!batch)
		return;
	forget_batch(batch);
	report_change(attachments);
}


void forget_attachments(Attachments *attachments) {
	g_hash_table_remove_all(attachments->waiting);
	g_hash_table_remove_all(attachments->aside);
	g_ptr_array_set_size(attachments->leaving, 0);
	report_change(attachments);
}


/* Takes the batch */
static void send_batch(Batch *batch, const char *words, const char *reply_to) {
	Attachments *attachments = batch->owner;
	gint64 first = send_files(attachments->session, &(OutgoingFiles){.room = batch->room, .thread = batch->thread,
		.reply_to = reply_to, .words = words, .count = batch->files->len});
	for (guint index = 0; index < batch->files->len; index++) {
		Attachment *attachment = batch->files->pdata[index];
		attachment->number = first + index;
		set_changeable(attachment, FALSE);
		if (attachment->file)
			give_attachment(attachment);
	}
	batch->is_sent = TRUE;
	g_ptr_array_add(attachments->leaving, batch);
}


void send_attachments(Attachments *attachments, const char *words, const char *reply_to) {
	g_autofree char *place = describe_open_place(attachments);
	Batch *batch = steal_batch(attachments->waiting, place);

	if (!batch)
		return;
	send_batch(batch, words, reply_to);
	report_change(attachments);
}


void send_recording(Attachments *attachments, const VoiceRecording *recording, const char *reply_to) {
	Session *session = attachments->session;
	Batch *batch = create_batch(attachments, session->open_room_id, session->open_thread_id);
	Attachment *attachment = create_attachment(batch);
	ReadFile *file = g_new0(ReadFile, 1);

	file->path = g_strdup(recording->path);
	file->mime = g_strdup("audio/ogg");
	file->is_temporary = TRUE;
	file->facts.duration = recording->duration;
	file->waveform = g_variant_ref_sink(g_variant_new_fixed_array(G_VARIANT_TYPE_DOUBLE, recording->loudness,
		recording->count, sizeof(double)));
	attachment->file = file;
	show_read_file(attachment);
	send_batch(batch, NULL, reply_to);
}


Attachments *create_attachments(Session *session, MediaCache *media, void (*changed)(gpointer data), gpointer data) {
	Attachments *attachments = g_new0(Attachments, 1);
	g_autofree char *pasted = get_cache_file_path(PASTED_FOLDER);

	/* What a crash left there */
	remove_old_files(pasted, 0);
	attachments->session = session;
	attachments->media = media;
	attachments->changed = changed;
	attachments->data = data;
	attachments->waiting = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_batch);
	attachments->aside = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_batch);
	attachments->leaving = g_ptr_array_new_with_free_func(free_batch);
	attachments->row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);
	gtk_widget_add_css_class(attachments->row, "attachments");
	attachments->scroller = create_side_scroller(attachments->row, NULL);
	gtk_widget_set_visible(attachments->scroller, FALSE);
	return attachments;
}


void free_attachments(Attachments *attachments) {
	g_hash_table_unref(attachments->waiting);
	g_hash_table_unref(attachments->aside);
	g_ptr_array_unref(attachments->leaving);
	g_free(attachments);
}


GtkWidget *get_attachments_widget(Attachments *attachments) {
	return attachments->scroller;
}
