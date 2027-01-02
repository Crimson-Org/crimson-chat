#include "app/chat-look.h"
#include "app/preferences.h"
#include "common/themes/themes.h"
#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "common/widgets/toasts.h"
#include "lang/en.h"
#include "wall/chat-wall.h"
#include "wall/patterns.h"
#include "widgets/dialog-toasts.h"
#include "widgets/picture-dialog.h"
#include "widgets/setting-rows.h"
#include "window/color-row.h"
#include "window/look-page.h"
#include "window/wall-sample.h"

typedef struct {
	/* What the page is about, also when another theme comes into use while it is open */
	char *theme;
	GtkWidget *content, *parts[LOOK_PARTS], *color, *image, *choose, *waiting;
} LookPage;

typedef struct {
	LookColors *colors;
	GtkWidget *start, *end;
	const char *start_name;
} ColorRows;


const char *get_look_part_title(guint part) {
	const char *const TITLES[LOOK_PARTS] = {TEXT_MESSAGE_COLORS, TEXT_WALL_KIND, TEXT_WALL_COLOR, TEXT_WALL_PATTERN,
		TEXT_PATTERN_COLORS};

	return TITLES[part];
}


static void keep_change(void) {
	apply_wall_choice();
	save_preferences();
}


/* A part only shows while the background has it */
static void show_parts(LookPage *page) {
	WallKind kind = get_chat_look()->wall.kind;

	gtk_widget_set_visible(page->parts[LOOK_WALL_COLOR], kind != WALL_PICTURE);
	gtk_widget_set_visible(page->parts[LOOK_PATTERN], kind == WALL_PATTERN);
	gtk_widget_set_visible(page->parts[LOOK_PATTERN_COLORS], kind == WALL_PATTERN);
	gtk_widget_set_visible(page->image, get_own_look()->wall.kind == WALL_PICTURE);
}


static void switch_part(AdwExpanderRow *row, GParamSpec *spec, LookPage *page) {
	LookPart part = 0;

	while (page->parts[part] != GTK_WIDGET(row))
		part++;
	set_own_part(part, adw_expander_row_get_enable_expansion(row));
	keep_change();
	show_parts(page);
}


static void add_part_row(LookPage *page, LookPart part, GtkWidget *row) {
	adw_expander_row_add_row(ADW_EXPANDER_ROW(page->parts[part]), row);
}


static void show_blend(ColorRows *rows) {
	gtk_widget_set_visible(rows->end, rows->colors->are_blended);
	name_color_row(rows->start, rows->colors->are_blended ? rows->start_name : TEXT_COLOR);
}


static void follow_blend(AdwSwitchRow *row, GParamSpec *spec, ColorRows *rows) {
	rows->colors->are_blended = adw_switch_row_get_active(row);
	keep_change();
	show_blend(rows);
}


/* Two colors with a gradient between them, or one. The end is the upper one, as in the chat */
static void fill_colors(LookPage *page, LookPart part, LookColors *colors, const char *start_name, const char *end_name) {
	GtkWidget *blend = create_switch_row(TEXT_COLOR_BLEND, NULL, colors->are_blended);
	ColorRows *rows = g_new(ColorRows, 1);

	*rows = (ColorRows){colors, create_color_row(start_name, &colors->start, apply_wall_choice),
		create_color_row(end_name, &colors->end, apply_wall_choice), start_name};
	g_object_set_data_full(G_OBJECT(blend), "rows", rows, g_free);
	g_signal_connect(blend, "notify::active", G_CALLBACK(follow_blend), rows);
	add_part_row(page, part, blend);
	add_part_row(page, part, rows->end);
	add_part_row(page, part, rows->start);
	show_blend(rows);
}


static void free_look_page(gpointer data) {
	LookPage *page = data;

	g_free(page->theme);
	g_free(page);
}


static void show_waiting(LookPage *page, gboolean is_waiting) {
	gtk_widget_set_visible(page->waiting, is_waiting);
	gtk_widget_set_sensitive(page->choose, !is_waiting);
}


static void finish_picture(gboolean is_kept, gpointer data) {
	g_autoptr(GtkWidget) content = data;
	LookPage *page = g_object_get_data(G_OBJECT(content), "page");
	GtkWidget *dialog = gtk_widget_get_ancestor(content, ADW_TYPE_DIALOG);

	show_waiting(page, FALSE);
	if (!is_kept && dialog)
		show_dialog_toast(ADW_DIALOG(dialog), create_message_toast(TEXT_PICTURE_UNUSABLE));
}


static void use_chosen_picture(GObject *dialog, GAsyncResult *result, gpointer data) {
	g_autoptr(GtkWidget) content = data;
	LookPage *page = g_object_get_data(G_OBJECT(content), "page");
	g_autoptr(GError) error = NULL;
	g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(dialog), result, &error);
	g_autofree char *path = file ? g_file_get_path(file) : NULL;

	if (error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
		g_warning("the file dialog failed: %s", error->message);
	if (path) {
		show_waiting(page, TRUE);
		use_wall_picture(page->theme, path, finish_picture, g_object_ref(content));
	} else if (file) {
		finish_picture(FALSE, g_object_ref(content));
	}
}


static void click_choose(GtkButton *button, LookPage *page) {
	ask_for_picture(page->content, NULL, use_chosen_picture, g_object_ref(page->content));
}


static void follow_kind(AdwComboRow *row, GParamSpec *spec, LookPage *page) {
	WallChoice *choice = &get_own_look()->wall;

	choice->kind = (WallKind)adw_combo_row_get_selected(row);
	keep_change();
	show_parts(page);
	if (choice->kind == WALL_PICTURE && !has_wall_picture())
		click_choose(NULL, page);
}


static void fill_wall(LookPage *page) {
	/* In the order of WallKind */
	const char *const KINDS[] = {TEXT_WALL_GRAIN, TEXT_WALL_SOLID, TEXT_WALL_PATTERN, TEXT_WALL_IMAGE, NULL};
	GtkWidget *kind = create_combo_row(TEXT_LOOK_TYPE, KINDS, get_own_look()->wall.kind);

	g_signal_connect(kind, "notify::selected", G_CALLBACK(follow_kind), page);
	page->image = adw_action_row_new();
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(page->image), TEXT_WALL_IMAGE);
	page->waiting = create_loading_spinner();
	page->choose = create_suffix_button(TEXT_WALL_IMAGE_CHOOSE, G_CALLBACK(click_choose), page);
	show_waiting(page, FALSE);
	adw_action_row_add_suffix(ADW_ACTION_ROW(page->image), page->waiting);
	adw_action_row_add_suffix(ADW_ACTION_ROW(page->image), page->choose);
	add_part_row(page, LOOK_WALL, kind);
	add_part_row(page, LOOK_WALL, page->image);
}


/* The button has the color that the wall shows, also when that is the one of the theme */
static void show_color(CrimsonChatWall *wall, GParamSpec *spec, GtkWidget *row) {
	g_autoptr(GdkRGBA) color = NULL;

	g_object_get(wall, "color", &color, NULL);
	show_row_color(row, color);
}


static void follow_pattern(AdwComboRow *row, GParamSpec *spec, gpointer data) {
	const Pattern *pattern = g_ptr_array_index(get_patterns(), adw_combo_row_get_selected(row));

	g_set_str(&get_own_look()->wall.pattern, pattern->name);
	keep_change();
}


static GtkWidget *create_pattern_row(void) {
	GPtrArray *patterns = get_patterns();
	g_autoptr(GPtrArray) titles = g_ptr_array_new();
	guint chosen = 0;

	for (guint index = 0; index < patterns->len; index++) {
		const Pattern *pattern = g_ptr_array_index(patterns, index);
		g_ptr_array_add(titles, (char *)g_dpgettext2(NULL, "pattern", pattern->title));
		if (pattern == find_pattern(get_own_look()->wall.pattern))
			chosen = index;
	}
	g_ptr_array_add(titles, NULL);
	GtkWidget *row = create_combo_row(TEXT_LOOK_TYPE, (const char *const *)titles->pdata, chosen);
	g_signal_connect(row, "notify::selected", G_CALLBACK(follow_pattern), NULL);
	return row;
}


static void fill_pattern(LookPage *page) {
	WallChoice *choice = &get_own_look()->wall;

	add_part_row(page, LOOK_PATTERN, create_pattern_row());
	add_part_row(page, LOOK_PATTERN, create_percent_row(TEXT_PATTERN_SIZE, LEAST_PATTERN_SIZE, MOST_PATTERN_SIZE,
		&choice->pattern_size, apply_wall_choice));
	add_part_row(page, LOOK_PATTERN, create_percent_row(TEXT_PATTERN_STRENGTH, LEAST_PATTERN_STRENGTH, 100,
		&choice->pattern_strength, apply_wall_choice));
}


static GtkWidget *create_parts(LookPage *page) {
	GtkWidget *group = adw_preferences_group_new();

	adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(group), TEXT_CUSTOMIZE_DETAIL);
	for (guint part = 0; part < LOOK_PARTS; part++) {
		GtkWidget *row = page->parts[part] = adw_expander_row_new();
		adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), get_look_part_title(part));
		adw_expander_row_set_show_enable_switch(ADW_EXPANDER_ROW(row), TRUE);
		adw_expander_row_set_enable_expansion(ADW_EXPANDER_ROW(row), is_own_part(part));
		g_signal_connect(row, "notify::enable-expansion", G_CALLBACK(switch_part), page);
		adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
	}
	return group;
}


/* The sample stays in sight over the parts, as wide as they are */
static GtkWidget *hold_sample(GtkWidget *sample) {
	GtkWidget *clamp = adw_clamp_new(), *group = adw_preferences_group_new();

	add_wall_sample(ADW_PREFERENCES_GROUP(group), sample);
	gtk_widget_set_margin_top(group, SPACING_NORMAL);
	gtk_widget_set_margin_bottom(group, SPACING_NORMAL);
	gtk_widget_set_margin_start(group, SPACING_NORMAL);
	gtk_widget_set_margin_end(group, SPACING_NORMAL);
	adw_clamp_set_child(ADW_CLAMP(clamp), group);
	return clamp;
}


AdwNavigationPage *create_look_page(void) {
	LookPage *page = g_new0(LookPage, 1);
	ChatLook *own = get_own_look();
	GtkWidget *view = adw_toolbar_view_new(), *sample = create_wall_sample();
	GtkWidget *parts = create_parts(page);
	g_autofree char *title = g_strdup_printf(TEXT_CUSTOMIZE_THEME, find_theme(get_theme_id())->name);

	page->theme = g_strdup(get_theme_id());
	page->content = adw_preferences_page_new();
	/* The file dialog and the reading of a picture keep the content, and with it this, until they end */
	g_object_set_data_full(G_OBJECT(page->content), "page", page, free_look_page);
	page->color = create_color_row(TEXT_COLOR, &own->wall.color, apply_wall_choice);
	g_signal_connect_object(sample, "notify::color", G_CALLBACK(show_color), page->color, G_CONNECT_DEFAULT);
	add_part_row(page, LOOK_WALL_COLOR, page->color);
	fill_colors(page, LOOK_MESSAGES, &own->messages, TEXT_MESSAGE_COLORS_START, TEXT_MESSAGE_COLORS_END);
	fill_wall(page);
	fill_pattern(page);
	fill_colors(page, LOOK_PATTERN_COLORS, &own->wall.lines, TEXT_PATTERN_COLORS_START, TEXT_PATTERN_COLORS_END);
	show_parts(page);
	adw_preferences_page_add(ADW_PREFERENCES_PAGE(page->content), ADW_PREFERENCES_GROUP(parts));
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), hold_sample(sample));
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), page->content);
	return adw_navigation_page_new_with_tag(view, title, "look");
}
