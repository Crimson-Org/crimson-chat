#include <errno.h>
#include <math.h>

#include <adwaita.h>
#include <glib/gstdio.h>

#include "app/chat-look.h"
#include "common/storage/key-store.h"
#include "common/themes/themes.h"
#include "common/widgets/loading.h"
#include "media/media-probe.h"
#include "wall/chat-wall.h"
#include "wall/message-colors.h"
#include "wall/patterns.h"
#include "wall/tinted.h"
#include "widgets/css-class.h"

/* The picture of each theme lies in a file with this before the ID of the theme */
#define PICTURE_START "background-"

struct _CrimsonChatWall {
	GtkWidget parent;
	GtkWidget *child;
	/* How much of the picture shows while it fades in, from nothing to one */
	double shown;
	AdwAnimation *fade;
};

G_DEFINE_FINAL_TYPE(CrimsonChatWall, crimson_chat_wall, GTK_TYPE_WIDGET)

enum {
	PROPERTY_COLOR = 1,
	PROPERTY_COUNT,
};

typedef struct {
	const Pattern *pattern;
	GdkRGBA color;
	double scale;
	GdkTexture *texture;
} CutPattern;

typedef struct {
	GdkTexture *whole;
	/* For a wall that the picture is too small for */
	GdkTexture *blurred, *soft;
} WallPicture;

typedef struct {
	/* The picture of a theme that is kept */
	char *kept;
	/* The file that the user picked now to take its place, or NULL to read the one kept, and where its copy waits */
	char *picked, *copy;
	WallPictureFunction finished;
	gpointer data;
} Reading;

static GParamSpec *properties[PROPERTY_COUNT];
/* What every wall shows, which reads and cuts it only once */
static GPtrArray *walls;
static CutPattern cut;
/* The former one shows under the picture that fades in over it */
static WallPicture picture, former_picture;
/* The file of the picture that shows or is read to show, or NULL */
static char *shown_path;
/* The newest reading of a kept picture, which counts, since a slow one may end after it */
static GTask *reading;


static WallKind get_shown_kind(void) {
	WallKind kind = get_chat_look()->wall.kind;

	return kind == WALL_PICTURE && !picture.whole ? WALL_GRAIN : kind;
}


static gboolean has_wall_color(void) {
	const WallChoice *choice = &get_chat_look()->wall;
	GdkRGBA color;

	return choice->kind != WALL_PICTURE && gdk_rgba_parse(&color, choice->color);
}


static void style_wall(CrimsonChatWall *wall) {
	WallKind kind = get_shown_kind();

	/* The grain lies under a picture too while it fades in */
	set_css_class(GTK_WIDGET(wall), "grain-wall", kind == WALL_GRAIN || kind == WALL_PICTURE);
	set_css_class(GTK_WIDGET(wall), "pattern-wall", kind == WALL_PATTERN);
	set_css_class(GTK_WIDGET(wall), "with-pills", kind == WALL_PATTERN || kind == WALL_PICTURE || has_wall_color());
	gtk_widget_queue_draw(GTK_WIDGET(wall));
}


/* Gives the style the colors of the look, where that of messages is halfway between both */
static char *write_colors(void) {
	g_autofree char *wall = has_wall_color() ? g_strdup_printf("--look-wall: %s;", get_chat_look()->wall.color)
		: g_strdup("");
	const MessageColors colors = read_message_colors();
	g_autofree char *bottom = gdk_rgba_to_string(&colors.stops[0].color);
	g_autofree char *top = gdk_rgba_to_string(&colors.stops[1].color);
	g_autofree char *words = gdk_rgba_to_string(&colors.words);

	return g_strdup_printf("wall { %s --message-color: color-mix(in srgb, %s, %s); --message-words: %s; }", wall, top,
		bottom, words);
}


static void style_walls(void) {
	static GtkCssProvider *provider;
	static char *shown_colors;
	char *colors = write_colors();

	if (!provider) {
		provider = gtk_css_provider_new();
		gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(provider),
			GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
	}
	/* New colors make GTK style the whole window again, which is too slow for each step of a slider */
	if (g_strcmp0(colors, shown_colors) != 0) {
		gtk_css_provider_load_from_string(provider, colors);
		redraw_tints();
	}
	g_free(shown_colors);
	shown_colors = colors;
	for (guint index = 0; walls && index < walls->len; index++)
		style_wall(g_ptr_array_index(walls, index));
}


static void show_part(double shown, gpointer data) {
	CrimsonChatWall *wall = data;

	wall->shown = shown;
	gtk_widget_queue_draw(GTK_WIDGET(wall));
}


static void clear_picture(WallPicture *cleared) {
	g_clear_object(&cleared->whole);
	g_clear_object(&cleared->blurred);
	g_clear_object(&cleared->soft);
}


static void end_fade(AdwAnimation *fade, gpointer data) {
	for (guint index = 0; index < walls->len; index++) {
		if (((CrimsonChatWall *)g_ptr_array_index(walls, index))->shown < 1)
			return;
	}
	clear_picture(&former_picture);
}


/* The user's picture for a theme */
static char *get_picture_path(const char *theme) {
	g_autofree char *id = g_uri_escape_string(theme, NULL, TRUE);
	g_autofree char *name = g_strconcat(PICTURE_START, id, NULL);

	return get_data_file_path(name);
}


gboolean has_wall_picture(void) {
	g_autofree char *path = get_picture_path(get_theme_id());

	return g_file_test(path, G_FILE_TEST_EXISTS);
}


void forget_wall_pictures(void) {
	g_autofree char *folder = get_data_file_path(NULL);
	g_autoptr(GDir) directory = g_dir_open(folder, 0, NULL);
	const char *name;

	while (directory && (name = g_dir_read_name(directory))) {
		g_autofree char *path = g_build_filename(folder, name, NULL);
		if (g_str_has_prefix(name, PICTURE_START) && g_remove(path) != 0)
			g_warning("a picture for the wall was left behind: %s", g_strerror(errno));
	}
}


static void free_reading(gpointer data) {
	Reading *read = data;

	g_free(read->kept);
	g_free(read->picked);
	g_free(read->copy);
	g_free(read);
}


static gboolean copy_picture(const char *picked, const char *copy, GError **error) {
	g_autoptr(GFile) source = g_file_new_for_path(picked), target = g_file_new_for_path(copy);

	return g_file_copy(source, target, G_FILE_COPY_OVERWRITE | G_FILE_COPY_TARGET_DEFAULT_PERMS, NULL, NULL, NULL, error);
}


static void read_in_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancellable) {
	/* As wide as a 4K screen */
	const int MOST_PIXELS = 3840;
	Reading *read = data;
	GError *error = NULL;
	g_autoptr(GdkPixbuf) pixels = read_upright_picture(read->picked ? read->picked : read->kept, MOST_PIXELS,
		MOST_PIXELS, &error);

	if (pixels && (!read->picked || copy_picture(read->picked, read->copy, &error)))
		g_task_return_pointer(task, make_texture(pixels), g_object_unref);
	else
		g_task_return_error(task, error);
}


static void show_picture(GdkTexture *texture) {
	clear_picture(&former_picture);
	former_picture = picture;
	picture = (WallPicture){.whole = g_object_ref(texture)};
	style_walls();
	for (guint index = 0; walls && index < walls->len; index++)
		((CrimsonChatWall *)g_ptr_array_index(walls, index))->shown = 0;
	for (guint index = 0; walls && index < walls->len; index++)
		adw_animation_play(((CrimsonChatWall *)g_ptr_array_index(walls, index))->fade);
}


/* The copy of a picked picture takes the place of the one kept before, unless it is no picture */
static gboolean keep_copy(const Reading *read, gboolean is_picture) {
	gboolean is_kept = is_picture && g_rename(read->copy, read->kept) == 0;

	if (is_picture && !is_kept)
		g_warning("a picture for the wall could not be kept: %s", g_strerror(errno));
	if (!is_kept && g_remove(read->copy) != 0 && errno != ENOENT)
		g_warning("the copy of a picture for the wall was left behind: %s", g_strerror(errno));
	return is_kept;
}


/* What the theme in use shows, or NULL when that is no picture */
static char *find_shown_picture(void) {
	g_autofree char *path = get_picture_path(get_theme_id());

	return get_chat_look()->wall.kind == WALL_PICTURE && g_file_test(path, G_FILE_TEST_EXISTS)
		? g_steal_pointer(&path) : NULL;
}


static void finish_reading(GObject *source, GAsyncResult *result, gpointer data) {
	Reading *read = g_task_get_task_data(G_TASK(result));
	gboolean is_newest = G_TASK(result) == reading;
	g_autoptr(GError) error = NULL;
	g_autoptr(GdkTexture) texture = g_task_propagate_pointer(G_TASK(result), &error);

	if (error)
		g_message("the picture of the wall could not be read: %s", error->message);
	/* A picked picture is newer than what is still read of the one before it */
	gboolean is_good = read->picked ? keep_copy(read, texture != NULL) : texture && is_newest;
	g_autofree char *path = find_shown_picture();
	if (is_newest || (is_good && g_strcmp0(path, read->kept) == 0))
		reading = NULL;
	if (is_good && g_strcmp0(path, read->kept) == 0) {
		g_set_str(&shown_path, path);
		show_picture(texture);
	}
	if (read->finished)
		read->finished(is_good, read->data);
}


static void read_picture(const char *kept, const char *picked, WallPictureFunction finished, gpointer data) {
	static guint number;
	Reading *read = g_new(Reading, 1);
	g_autoptr(GTask) task = g_task_new(NULL, NULL, finish_reading, NULL);

	/* Two at once never write to one file */
	*read = (Reading){g_strdup(kept), g_strdup(picked), picked ? g_strdup_printf("%s-%u", kept, ++number) : NULL, finished,
		data};
	if (!picked)
		reading = task;
	g_task_set_task_data(task, read, free_reading);
	g_task_run_in_thread(task, read_in_thread);
}


void use_wall_picture(const char *theme, const char *path, WallPictureFunction finished, gpointer data) {
	g_autofree char *kept = get_picture_path(theme);

	read_picture(kept, path, finished, data);
}


void apply_wall_choice(void) {
	update_chat_look();
	g_autofree char *path = find_shown_picture();
	if (g_strcmp0(path, shown_path) != 0) {
		clear_picture(&picture);
		clear_picture(&former_picture);
		g_set_str(&shown_path, path);
		if (path)
			read_picture(path, NULL, NULL, NULL);
	}
	style_walls();
}


static double get_scale(GtkWidget *widget) {
	return gdk_surface_get_scale(gtk_native_get_surface(gtk_widget_get_native(widget)));
}


/* How far left and up of the widget the nearest whole pixel of the screen is, or the edges of what repeats would share
 * a pixel and show as thin lines */
static graphene_point_t find_whole_pixel(GtkWidget *widget, double scale) {
	GtkNative *native = gtk_widget_get_native(widget);
	graphene_point_t place;
	double left, top;

	if (!gtk_widget_compute_point(widget, GTK_WIDGET(native), &GRAPHENE_POINT_INIT(0, 0), &place))
		return GRAPHENE_POINT_INIT(0, 0);
	gtk_native_get_surface_transform(native, &left, &top);
	left = (left + place.x) * scale;
	top = (top + place.y) * scale;
	return GRAPHENE_POINT_INIT((float)((floor(left) - left) / scale), (float)((floor(top) - top) / scale));
}


/* A color as it shows through the wall at a share of up to one */
static GdkRGBA mix_into_wall(const GdkRGBA *wall, const GdkRGBA *color, float share) {
	return (GdkRGBA){wall->red + (color->red - wall->red) * share, wall->green + (color->green - wall->green) * share,
		wall->blue + (color->blue - wall->blue) * share, 1};
}


/* The colors run under a wall with the lines cut out of it, which costs a frame far less than a mask does */
static void draw_pattern(GtkWidget *widget, GtkSnapshot *snapshot, const graphene_rect_t *area) {
	const WallChoice *choice = &get_chat_look()->wall;
	const Pattern *pattern = find_pattern(choice->pattern);
	const double FULL_SIZE = 1.1;
	double scale = get_scale(widget), line_scale = scale * FULL_SIZE * choice->pattern_size / 100;
	GskColorStop stops[] = {{.offset = 0}, {.offset = 1}};
	GdkRGBA color;

	if (!pattern || !gdk_rgba_parse(&stops[0].color, choice->lines.start)
		|| !gdk_rgba_parse(&stops[1].color, choice->lines.end))
		return;
	gtk_widget_get_color(widget, &color);
	for (guint index = 0; index < G_N_ELEMENTS(stops); index++)
		stops[index].color = mix_into_wall(&color, &stops[index].color, (float)choice->pattern_strength / 100);
	if (!cut.texture || cut.pattern != pattern || cut.scale != line_scale || !gdk_rgba_equal(&cut.color, &color)) {
		g_clear_object(&cut.texture);
		cut = (CutPattern){pattern, color, line_scale, cut_pattern(pattern, &color, line_scale)};
	}
	float side = (float)(gdk_texture_get_width(cut.texture) / scale);
	graphene_rect_t piece = {find_whole_pixel(widget, scale), GRAPHENE_SIZE_INIT(side, side)};
	gtk_snapshot_append_linear_gradient(snapshot, area, &GRAPHENE_POINT_INIT(0, area->size.height),
		&GRAPHENE_POINT_INIT(area->size.width, 0), stops, G_N_ELEMENTS(stops));
	gtk_snapshot_push_repeat(snapshot, area, &piece);
	gtk_snapshot_append_texture(snapshot, cut.texture, &piece);
	gtk_snapshot_pop(snapshot);
}


/* The picture in the middle of the area at so many units to a pixel */
static graphene_rect_t place_picture(GdkTexture *whole, const graphene_rect_t *area, double zoom) {
	float width = (float)(gdk_texture_get_width(whole) * zoom), height = (float)(gdk_texture_get_height(whole) * zoom);

	return GRAPHENE_RECT_INIT((area->size.width - width) / 2, (area->size.height - height) / 2, width, height);
}


static GdkTexture *render_part(GtkWidget *widget, GtkSnapshot *drawing, const graphene_rect_t *part) {
	g_autoptr(GskRenderNode) node = gtk_snapshot_free_to_node(drawing);

	return gsk_renderer_render_texture(gtk_native_get_renderer(gtk_widget_get_native(widget)), node, part);
}


/* The area of the whole picture at the size to blur at, which is small, since a blur costs more the wider it is, has
 * nothing sharp in it, and is stretched again */
static graphene_rect_t measure_blur(GdkTexture *whole) {
	const float LONGEST_SIDE = 256;
	float width = (float)gdk_texture_get_width(whole), height = (float)gdk_texture_get_height(whole);
	float zoom = LONGEST_SIDE / MAX(width, height);

	return GRAPHENE_RECT_INIT(0, 0, width * zoom, height * zoom);
}


/* The blur fades out at the picture's edges, so those are left out */
static GdkTexture *blur_picture(GtkWidget *widget, GdkTexture *whole) {
	const float RADIUS = 12;
	graphene_rect_t area = measure_blur(whole), inner;
	GtkSnapshot *drawing = gtk_snapshot_new();

	gtk_snapshot_push_blur(drawing, RADIUS);
	gtk_snapshot_append_scaled_texture(drawing, whole, GSK_SCALING_FILTER_TRILINEAR, &area);
	gtk_snapshot_pop(drawing);
	graphene_rect_inset_r(&area, MIN(RADIUS, area.size.width / 4), MIN(RADIUS, area.size.height / 4), &inner);
	return render_part(widget, drawing, &inner);
}


static GdkTexture *make_soft_mask(GtkWidget *widget, GdkTexture *whole) {
	const float EDGE_SHARE = 0.12f;
	graphene_rect_t area = measure_blur(whole), inner;
	float edge = MIN(area.size.width, area.size.height) * EDGE_SHARE;
	GtkSnapshot *drawing = gtk_snapshot_new();

	graphene_rect_inset_r(&area, edge, edge, &inner);
	gtk_snapshot_push_blur(drawing, edge);
	gtk_snapshot_append_color(drawing, &(GdkRGBA){0, 0, 0, 1}, &inner);
	gtk_snapshot_pop(drawing);
	return render_part(widget, drawing, &area);
}


/* The picture with edges that fade out, to melt into what lies around it */
static GdkTexture *soften_picture(GtkWidget *widget, GdkTexture *whole) {
	graphene_rect_t area = GRAPHENE_RECT_INIT(0, 0, gdk_texture_get_width(whole), gdk_texture_get_height(whole));
	g_autoptr(GdkTexture) mask = make_soft_mask(widget, whole);
	GtkSnapshot *drawing = gtk_snapshot_new();

	gtk_snapshot_push_mask(drawing, GSK_MASK_MODE_ALPHA);
	gtk_snapshot_append_scaled_texture(drawing, mask, GSK_SCALING_FILTER_LINEAR, &area);
	gtk_snapshot_pop(drawing);
	gtk_snapshot_append_texture(drawing, whole, &area);
	gtk_snapshot_pop(drawing);
	return render_part(widget, drawing, &area);
}


/* Fills the wall, but a small picture grows no more than it can bear, and melts into itself blurred around it */
static void draw_picture(GtkWidget *widget, GtkSnapshot *snapshot, const graphene_rect_t *area, WallPicture *drawn) {
	const double MOST_GROWN = 1.5;
	double most = MOST_GROWN / get_scale(widget);
	double fill = MAX(area->size.width / gdk_texture_get_width(drawn->whole),
		area->size.height / gdk_texture_get_height(drawn->whole));
	gboolean is_small = fill > most;
	graphene_rect_t filled = place_picture(drawn->whole, area, fill), middle = place_picture(drawn->whole, area, most);

	if (is_small && !drawn->blurred) {
		drawn->blurred = blur_picture(widget, drawn->whole);
		drawn->soft = soften_picture(widget, drawn->whole);
	}
	gtk_snapshot_push_clip(snapshot, area);
	gtk_snapshot_append_texture(snapshot, is_small ? drawn->blurred : drawn->whole, &filled);
	if (is_small)
		gtk_snapshot_append_texture(snapshot, drawn->soft, &middle);
	gtk_snapshot_pop(snapshot);
}


static void draw_pictures(GtkWidget *widget, GtkSnapshot *snapshot, const graphene_rect_t *area) {
	double shown = CRIMSON_CHAT_WALL(widget)->shown;

	if (shown < 1 && former_picture.whole)
		draw_picture(widget, snapshot, area, &former_picture);
	gtk_snapshot_push_opacity(snapshot, shown);
	draw_picture(widget, snapshot, area, &picture);
	gtk_snapshot_pop(snapshot);
}


static void crimson_chat_wall_snapshot(GtkWidget *widget, GtkSnapshot *snapshot) {
	WallKind kind = get_shown_kind();
	graphene_rect_t area = GRAPHENE_RECT_INIT(0, 0, gtk_widget_get_width(widget), gtk_widget_get_height(widget));

	if (kind == WALL_PATTERN)
		draw_pattern(widget, snapshot, &area);
	else if (kind == WALL_PICTURE)
		draw_pictures(widget, snapshot, &area);
	gtk_widget_snapshot_child(widget, CRIMSON_CHAT_WALL(widget)->child, snapshot);
}


static void crimson_chat_wall_css_changed(GtkWidget *widget, GtkCssStyleChange *change) {
	GTK_WIDGET_CLASS(crimson_chat_wall_parent_class)->css_changed(widget, change);
	g_object_notify_by_pspec(G_OBJECT(widget), properties[PROPERTY_COLOR]);
}


static void crimson_chat_wall_get_property(GObject *object, guint id, GValue *value, GParamSpec *spec) {
	GdkRGBA color;

	if (id != PROPERTY_COLOR) {
		G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, spec);
		return;
	}
	gtk_widget_get_color(GTK_WIDGET(object), &color);
	g_value_set_boxed(value, &color);
}


static void crimson_chat_wall_dispose(GObject *object) {
	CrimsonChatWall *wall = CRIMSON_CHAT_WALL(object);

	g_ptr_array_remove(walls, wall);
	g_clear_object(&wall->fade);
	g_clear_pointer(&wall->child, gtk_widget_unparent);
	G_OBJECT_CLASS(crimson_chat_wall_parent_class)->dispose(object);
}


static void crimson_chat_wall_class_init(CrimsonChatWallClass *class) {
	GObjectClass *object_class = G_OBJECT_CLASS(class);
	GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(class);

	object_class->get_property = crimson_chat_wall_get_property;
	object_class->dispose = crimson_chat_wall_dispose;
	widget_class->snapshot = crimson_chat_wall_snapshot;
	widget_class->css_changed = crimson_chat_wall_css_changed;
	properties[PROPERTY_COLOR] = g_param_spec_boxed("color", NULL, NULL, GDK_TYPE_RGBA,
		G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
	g_object_class_install_properties(object_class, PROPERTY_COUNT, properties);
	gtk_widget_class_set_layout_manager_type(widget_class, GTK_TYPE_BIN_LAYOUT);
	gtk_widget_class_set_css_name(widget_class, "wall");
}


static void crimson_chat_wall_init(CrimsonChatWall *wall) {
	const guint FADE_MILLISECONDS = 400;

	if (!walls)
		walls = g_ptr_array_new();
	g_ptr_array_add(walls, wall);
	wall->shown = 1;
	wall->fade = adw_timed_animation_new(GTK_WIDGET(wall), 0, 1, FADE_MILLISECONDS,
		adw_callback_animation_target_new(show_part, wall, NULL));
	g_signal_connect(wall->fade, "done", G_CALLBACK(end_fade), NULL);
	style_wall(wall);
}


GtkWidget *create_wall_spinner(void) {
	GtkWidget *spinner = create_loading_spinner();

	gtk_widget_add_css_class(spinner, "wall-note");
	return spinner;
}


GtkWidget *create_chat_wall(GtkWidget *child) {
	CrimsonChatWall *wall = g_object_new(CRIMSON_TYPE_CHAT_WALL, NULL);

	wall->child = child;
	gtk_widget_set_parent(child, GTK_WIDGET(wall));
	return GTK_WIDGET(wall);
}
