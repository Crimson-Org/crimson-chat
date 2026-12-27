#include "app/preferences.h"
#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "wall/chat-wall.h"
#include "wall/patterns.h"
#include "wall/tinted.h"
#include "widgets/dialog-toasts.h"
#include "widgets/picture-dialog.h"
#include "widgets/setting-rows.h"
#include "window/chats-group.h"
#include "window/color-pair-row.h"

typedef struct {
	GtkWidget *rows, *wall, *kind, *color, *color_button, *reset, *image, *waiting;
	/* What belongs to a pattern alone */
	GtkWidget *pattern_rows[4];
	gulong color_handler;
} ChatsGroup;


static void save_text(char **choice, const char *text) {
	g_free(*choice);
	*choice = g_strdup(text);
	apply_wall_choice();
	save_preferences();
}


static void show_rows(ChatsGroup *group) {
	const WallChoice *choice = &get_preferences()->wall;

	for (guint index = 0; index < G_N_ELEMENTS(group->pattern_rows); index++)
		gtk_widget_set_visible(group->pattern_rows[index], choice->kind == WALL_PATTERN);
	gtk_widget_set_visible(group->image, choice->kind == WALL_PICTURE);
	gtk_widget_set_visible(group->color, choice->kind != WALL_PICTURE);
	gtk_widget_set_visible(group->reset, is_own_theme_text(&choice->color));
}


static void finish_picture(gboolean is_kept, gpointer data) {
	g_autoptr(GtkWidget) rows = data;
	ChatsGroup *group = g_object_get_data(G_OBJECT(rows), "group");
	GtkWidget *dialog = gtk_widget_get_ancestor(rows, ADW_TYPE_DIALOG);

	gtk_widget_set_visible(group->waiting, FALSE);
	if (!is_kept && dialog)
		show_dialog_toast(ADW_DIALOG(dialog), TEXT_PICTURE_UNUSABLE);
}


static void use_chosen_picture(GObject *dialog, GAsyncResult *result, gpointer data) {
	g_autoptr(GtkWidget) rows = data;
	ChatsGroup *group = g_object_get_data(G_OBJECT(rows), "group");
	g_autoptr(GError) error = NULL;
	g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(dialog), result, &error);
	g_autofree char *path = file ? g_file_get_path(file) : NULL;

	if (error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
		g_warning("the file dialog failed: %s", error->message);
	if (path) {
		gtk_widget_set_visible(group->waiting, TRUE);
		use_wall_picture(path, finish_picture, g_object_ref(rows));
	} else if (file) {
		finish_picture(FALSE, g_object_ref(rows));
	}
}


static void click_choose(GtkButton *button, ChatsGroup *group) {
	ask_for_picture(group->rows, NULL, use_chosen_picture, g_object_ref(group->rows));
}


static void follow_kind(AdwComboRow *row, GParamSpec *spec, ChatsGroup *group) {
	get_preferences()->wall.kind = (WallKind)adw_combo_row_get_selected(row);
	apply_wall_choice();
	save_preferences();
	show_rows(group);
	if (get_preferences()->wall.kind == WALL_PICTURE && !has_wall_picture())
		click_choose(NULL, group);
}


static void follow_pattern(AdwComboRow *row, GParamSpec *spec, gpointer data) {
	const Pattern *pattern = g_ptr_array_index(get_patterns(), adw_combo_row_get_selected(row));

	save_text(&get_preferences()->wall.pattern, pattern->name);
}


static GtkWidget *create_pattern_row(void) {
	GPtrArray *patterns = get_patterns();
	g_autoptr(GPtrArray) titles = g_ptr_array_new();
	guint chosen = 0;

	for (guint index = 0; index < patterns->len; index++) {
		const Pattern *pattern = g_ptr_array_index(patterns, index);
		g_ptr_array_add(titles, (char *)g_dpgettext2(NULL, "pattern", pattern->title));
		if (pattern == find_pattern(get_preferences()->wall.pattern))
			chosen = index;
	}
	g_ptr_array_add(titles, NULL);
	GtkWidget *row = create_combo_row(TEXT_WALL_PATTERN, (const char *const *)titles->pdata, chosen);
	g_signal_connect(row, "notify::selected", G_CALLBACK(follow_pattern), NULL);
	return row;
}


static void follow_color(GtkColorDialogButton *button, GParamSpec *spec, ChatsGroup *group) {
	g_autofree char *color = gdk_rgba_to_string(gtk_color_dialog_button_get_rgba(button));

	save_text(&get_preferences()->wall.color, color);
	show_rows(group);
}


/* The button has the color that the wall shows, also when that is the one of a theme that just changed */
static void show_color(CrimsonChatWall *wall, GParamSpec *spec, ChatsGroup *group) {
	g_autoptr(GdkRGBA) color = NULL;

	g_object_get(wall, "color", &color, NULL);
	g_signal_handler_block(group->color_button, group->color_handler);
	gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(group->color_button), color);
	g_signal_handler_unblock(group->color_button, group->color_handler);
}


static void click_reset(GtkButton *button, ChatsGroup *group) {
	char **color = &get_preferences()->wall.color;

	save_text(color, get_first_theme_text(color));
	show_rows(group);
}


static GtkWidget *create_sample_text(const char *text) {
	GtkWidget *label = gtk_label_new(text);

	gtk_label_set_wrap(GTK_LABEL(label), TRUE);
	gtk_widget_add_css_class(label, "message-text");
	return label;
}


static void add_sample(GtkWidget *box, GtkWidget *sample, const char *css_class, GtkAlign side) {
	gtk_widget_set_halign(sample, side);
	gtk_widget_add_css_class(sample, css_class);
	gtk_box_append(GTK_BOX(box), sample);
}


static void add_own_sample(GtkWidget *box, const char *text) {
	GtkWidget *bubble = create_tinted(create_sample_text(text), TINT_BEHIND);

	show_tint(CRIMSON_TINTED(bubble), TRUE);
	gtk_widget_add_css_class(bubble, "own");
	add_sample(box, bubble, "message-bubble", GTK_ALIGN_END);
}


static GtkWidget *create_wall_sample(void) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_TIGHT);

	gtk_widget_add_css_class(box, "wall-sample");
	add_sample(box, create_sample_text(TEXT_TODAY), "message-day", GTK_ALIGN_CENTER);
	add_own_sample(box, TEXT_WALL_SAMPLE_START);
	add_sample(box, create_sample_text(TEXT_WALL_SAMPLE), "message-bubble", GTK_ALIGN_START);
	add_own_sample(box, TEXT_WALL_SAMPLE_ANSWER);
	return create_chat_wall(box);
}


static GtkWidget *add_row(GtkWidget *group, const char *title) {
	GtkWidget *row = adw_action_row_new();

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
	return row;
}


static void add_sample_row(GtkWidget *group, GtkWidget *wall) {
	GtkWidget *row = adw_preferences_row_new();

	gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
	gtk_widget_set_focusable(row, FALSE);
	gtk_widget_add_css_class(row, "wall-row");
	/* The wall ends where the corners of the list are rounded */
	gtk_widget_set_overflow(row, GTK_OVERFLOW_HIDDEN);
	gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), wall);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
}


static void follow_blend(AdwSwitchRow *row, GParamSpec *spec, gpointer data) {
	get_preferences()->messages.are_blended = adw_switch_row_get_active(row);
	apply_wall_choice();
	save_preferences();
}


static void add_message_rows(GtkWidget *rows) {
	MessageLook *look = &get_preferences()->messages;
	const ColorPair colors = {TEXT_MESSAGE_COLORS, TEXT_MESSAGE_COLORS_DETAIL, TEXT_MESSAGE_COLORS_START,
		TEXT_MESSAGE_COLORS_END,
		&look->start_color, &look->end_color};
	GtkWidget *blend = adw_switch_row_new(), *pair = create_color_pair_row(&colors);

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(blend), TEXT_MESSAGE_BLEND);
	adw_switch_row_set_active(ADW_SWITCH_ROW(blend), look->are_blended);
	g_signal_connect(blend, "notify::active", G_CALLBACK(follow_blend), NULL);
	g_object_bind_property(blend, "active", pair, "visible", G_BINDING_SYNC_CREATE);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(rows), blend);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(rows), pair);
}


static void add_pattern_rows(ChatsGroup *group) {
	WallChoice *choice = &get_preferences()->wall;
	const ColorPair lines = {TEXT_WALL_LINES, TEXT_WALL_LINES_DETAIL, TEXT_WALL_LINES_START, TEXT_WALL_LINES_END,
		&choice->start_color, &choice->end_color};
	GtkWidget *rows[G_N_ELEMENTS(group->pattern_rows)] = {
		create_pattern_row(),
		create_percent_row(TEXT_WALL_PATTERN_SIZE, LEAST_PATTERN_SIZE, MOST_PATTERN_SIZE, &choice->pattern_size,
			apply_wall_choice),
		create_percent_row(TEXT_WALL_PATTERN_STRENGTH, LEAST_PATTERN_STRENGTH, 100, &choice->pattern_strength,
			apply_wall_choice),
		create_color_pair_row(&lines),
	};

	for (guint index = 0; index < G_N_ELEMENTS(rows); index++) {
		group->pattern_rows[index] = rows[index];
		adw_preferences_group_add(ADW_PREFERENCES_GROUP(group->rows), rows[index]);
	}
}


GtkWidget *create_chats_group(void) {
	/* In the order of WallKind */
	const char *const KINDS[] = {TEXT_WALL_GRAIN, TEXT_WALL_SOLID, TEXT_WALL_PATTERN, TEXT_WALL_IMAGE, NULL};
	WallChoice *choice = &get_preferences()->wall;
	ChatsGroup *group = g_new0(ChatsGroup, 1);
	GtkWidget *rows = group->rows = adw_preferences_group_new();

	adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(rows), TEXT_CHATS_GROUP);
	group->wall = create_wall_sample();
	add_sample_row(rows, group->wall);
	add_message_rows(rows);
	group->kind = create_combo_row(TEXT_WALL_KIND, KINDS, choice->kind);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(rows), group->kind);
	group->color = add_row(rows, TEXT_WALL_COLOR);
	group->reset = create_icon_button("edit-undo-symbolic", TEXT_WALL_COLOR_RESET, G_CALLBACK(click_reset), group);
	group->color_button = create_color_button(TEXT_WALL_COLOR);
	adw_action_row_add_suffix(ADW_ACTION_ROW(group->color), group->reset);
	adw_action_row_add_suffix(ADW_ACTION_ROW(group->color), group->color_button);
	add_pattern_rows(group);
	group->image = add_row(rows, TEXT_WALL_IMAGE);
	group->waiting = create_loading_spinner();
	gtk_widget_set_visible(group->waiting, FALSE);
	adw_action_row_add_suffix(ADW_ACTION_ROW(group->image), group->waiting);
	adw_action_row_add_suffix(ADW_ACTION_ROW(group->image),
		create_suffix_button(TEXT_WALL_IMAGE_CHOOSE, G_CALLBACK(click_choose), group));
	/* The file dialog and the reading of a picture keep the rows, and with them this, until they end */
	g_object_set_data_full(G_OBJECT(rows), "group", group, g_free);

	g_signal_connect(group->kind, "notify::selected", G_CALLBACK(follow_kind), group);
	group->color_handler = g_signal_connect(group->color_button, "notify::rgba", G_CALLBACK(follow_color), group);
	g_signal_connect(group->wall, "notify::color", G_CALLBACK(show_color), group);
	show_rows(group);
	return rows;
}
