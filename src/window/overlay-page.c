#include "app/preferences.h"
#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "voice/call.h"
#include "voice/overlay-list.h"
#include "voice/overlay.h"
#include "widgets/setting-rows.h"
#include "window/color-row.h"
#include "window/overlay-page.h"

#define SAMPLE_PICTURE "/io/github/CrimsonOrg/CrimsonChat/overlay-sample.svg"

/* People who take turns to talk, so each choice shows */
typedef struct {
	GtkWidget *list;
	GPtrArray *talkers;
	guint step, timer;
} Sample;

static void fill_page(AdwToolbarView *view);


static void add_talker(Sample *sample, const char *name, gboolean is_own) {
	g_autoptr(GVariant) fields = g_variant_ref_sink(g_variant_new_parsed("{'id': <%s>, 'name': <%s>}", name, name));
	Talker *talker = g_new0(Talker, 1);

	talker->person = crimson_room_new(fields);
	talker->is_own = is_own;
	g_ptr_array_add(sample->talkers, talker);
}


static gboolean take_turns(gpointer data) {
	Sample *sample = data;
	guint turn = sample->step++ % sample->talkers->len;

	for (guint index = 0; index < sample->talkers->len; index++)
		((Talker *)g_ptr_array_index(sample->talkers, index))->is_talking = index == turn;
	show_overlay_people(sample->list, sample->talkers);
	return G_SOURCE_CONTINUE;
}


static void free_sample(gpointer data) {
	Sample *sample = data;

	g_source_remove(sample->timer);
	g_ptr_array_unref(sample->talkers);
	g_free(sample);
}


/* The sample is at the same side as the real one, on a screen that is smaller */
static void place_list(GtkWidget *list, gpointer data) {
	const int SHARE = 4;
	int distance = get_overlay_distance() / SHARE;

	gtk_widget_set_halign(list, get_overlay_column());
	gtk_widget_set_valign(list, get_overlay_line());
	gtk_widget_set_margin_start(list, distance);
	gtk_widget_set_margin_end(list, distance);
	gtk_widget_set_margin_top(list, distance);
	gtk_widget_set_margin_bottom(list, distance);
	/* GTK moves a child to another side only when its parent is laid out again */
	gtk_widget_queue_allocate(gtk_widget_get_parent(list));
}


static GtkWidget *create_sample(void) {
	const int HEIGHT = 200, TURN = 2000;
	GtkWidget *clamp = adw_clamp_new(), *overlay = gtk_overlay_new();
	GtkWidget *picture = gtk_picture_new_for_resource(SAMPLE_PICTURE);
	Sample *sample = g_new0(Sample, 1);

	sample->list = create_overlay_list(TRUE, place_list, NULL);
	sample->talkers = g_ptr_array_new_with_free_func(free_talker);
	add_talker(sample, "Alex", FALSE);
	add_talker(sample, "Robin", FALSE);
	add_talker(sample, TEXT_YOU, TRUE);
	gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_COVER);
	gtk_widget_set_size_request(overlay, -1, HEIGHT);
	gtk_widget_set_overflow(overlay, GTK_OVERFLOW_HIDDEN);
	gtk_widget_add_css_class(overlay, "card");
	gtk_overlay_set_child(GTK_OVERLAY(overlay), picture);
	gtk_overlay_add_overlay(GTK_OVERLAY(overlay), sample->list);
	take_turns(sample);
	sample->timer = g_timeout_add(TURN, take_turns, sample);
	g_object_set_data_full(G_OBJECT(overlay), "sample", sample, free_sample);
	gtk_widget_set_margin_top(overlay, SPACING_NORMAL);
	gtk_widget_set_margin_bottom(overlay, SPACING_NORMAL);
	gtk_widget_set_margin_start(overlay, SPACING_NORMAL);
	gtk_widget_set_margin_end(overlay, SPACING_NORMAL);
	adw_clamp_set_child(ADW_CLAMP(clamp), overlay);
	return clamp;
}


static void follow_place(GtkToggleButton *button, gpointer data) {
	if (!gtk_toggle_button_get_active(button))
		return;
	get_preferences()->overlay.place = GPOINTER_TO_INT(data);
	apply_overlay_look();
	save_preferences();
}


/* A small screen with a button at each place */
static GtkWidget *create_place_row(void) {
	const char *const PLACES[OVERLAY_PLACES] = {TEXT_TOP_LEFT, TEXT_TOP, TEXT_TOP_RIGHT, TEXT_MIDDLE_LEFT, TEXT_MIDDLE,
		TEXT_MIDDLE_RIGHT, TEXT_BOTTOM_LEFT, TEXT_BOTTOM, TEXT_BOTTOM_RIGHT};
	GtkWidget *row = adw_action_row_new(), *screen = gtk_grid_new(), *first = NULL;

	for (int place = 0; place < OVERLAY_PLACES; place++) {
		GtkWidget *button = gtk_toggle_button_new();
		gtk_widget_set_tooltip_text(button, PLACES[place]);
		gtk_toggle_button_set_group(GTK_TOGGLE_BUTTON(button), first ? GTK_TOGGLE_BUTTON(first) : NULL);
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(button), place == get_preferences()->overlay.place);
		g_signal_connect(button, "toggled", G_CALLBACK(follow_place), GINT_TO_POINTER(place));
		gtk_grid_attach(GTK_GRID(screen), button, place % OVERLAY_SIDES, place / OVERLAY_SIDES, 1, 1);
		first = first ? first : button;
	}
	gtk_widget_add_css_class(screen, "screen-places");
	gtk_widget_set_valign(screen, GTK_ALIGN_CENTER);
	gtk_widget_set_margin_top(screen, SPACING_SNUG);
	gtk_widget_set_margin_bottom(screen, SPACING_SNUG);
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), TEXT_PLACE_ON_SCREEN);
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), screen);
	return row;
}


static void follow_screen(AdwComboRow *row, GParamSpec *spec, gpointer data) {
	guint chosen = adw_combo_row_get_selected(row);
	g_autoptr(GdkMonitor) screen = chosen ? g_list_model_get_item(gdk_display_get_monitors(gtk_widget_get_display(
		GTK_WIDGET(row))), chosen - 1) : NULL;

	g_set_str(&get_preferences()->overlay.screen, screen ? gdk_monitor_get_connector(screen) : OVERLAY_ANY_SCREEN);
	apply_overlay_look();
	save_preferences();
}


/* NULL with a single screen */
static GtkWidget *create_screen_row(void) {
	GListModel *screens = gdk_display_get_monitors(gdk_display_get_default());
	g_autoptr(GStrvBuilder) titles = g_strv_builder_new();
	guint count = g_list_model_get_n_items(screens), chosen = 0;

	if (count < 2)
		return NULL;
	g_strv_builder_add(titles, TEXT_ANY_SCREEN);
	for (guint index = 0; index < count; index++) {
		g_autoptr(GdkMonitor) screen = g_list_model_get_item(screens, index);
		const char *model = gdk_monitor_get_model(screen), *connector = gdk_monitor_get_connector(screen);
		g_strv_builder_add(titles, model ? model : connector ? connector : TEXT_SCREEN);
		if (g_strcmp0(connector, get_preferences()->overlay.screen) == 0)
			chosen = index + 1;
	}
	g_auto(GStrv) listed = g_strv_builder_end(titles);
	GtkWidget *row = create_long_combo_row(TEXT_SCREEN, (const char *const *)listed, chosen);
	g_signal_connect(row, "notify::selected", G_CALLBACK(follow_screen), NULL);
	return row;
}


static void add_group(AdwPreferencesPage *page, GtkWidget *const *rows, guint count) {
	GtkWidget *group = adw_preferences_group_new();

	for (guint index = 0; index < count; index++) {
		if (rows[index])
			adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), rows[index]);
	}
	adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(group));
}


static void follow_own_colors(AdwExpanderRow *row, GParamSpec *spec, gpointer data) {
	get_preferences()->overlay.has_own_colors = adw_expander_row_get_enable_expansion(row);
	apply_overlay_look();
	save_preferences();
}


static GtkWidget *create_colors_row(void) {
	OverlayLook *look = &get_preferences()->overlay;
	GtkWidget *row = adw_expander_row_new();

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), TEXT_OWN_COLORS);
	adw_expander_row_set_show_enable_switch(ADW_EXPANDER_ROW(row), TRUE);
	adw_expander_row_set_enable_expansion(ADW_EXPANDER_ROW(row), look->has_own_colors);
	adw_expander_row_set_expanded(ADW_EXPANDER_ROW(row), look->has_own_colors);
	adw_expander_row_add_row(ADW_EXPANDER_ROW(row), create_color_row(TEXT_RING_COLOR, &look->ring, apply_overlay_look));
	adw_expander_row_add_row(ADW_EXPANDER_ROW(row), create_color_row(TEXT_NAME_BACKGROUND, &look->background,
		apply_overlay_look));
	adw_expander_row_add_row(ADW_EXPANDER_ROW(row), create_color_row(TEXT_NAME_COLOR, &look->text, apply_overlay_look));
	g_signal_connect(row, "notify::enable-expansion", G_CALLBACK(follow_own_colors), NULL);
	return row;
}


/* Every row shows what it is now, so the page starts anew */
static void click_reset(AdwButtonRow *row, AdwToolbarView *view) {
	reset_overlay();
	apply_overlay_look();
	fill_page(view);
}


static GtkWidget *create_reset_row(AdwToolbarView *view) {
	GtkWidget *row = adw_button_row_new();

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), TEXT_RESET_OVERLAY);
	g_signal_connect(row, "activated", G_CALLBACK(click_reset), view);
	return row;
}


static void fill_page(AdwToolbarView *view) {
	/* In the order of OverlayQuiet and OverlayNames */
	const char *const QUIET[] = {TEXT_QUIET_BOTH, TEXT_QUIET_GRAY, TEXT_QUIET_DIMMED, TEXT_QUIET_NORMAL,
		TEXT_QUIET_HIDDEN, NULL};
	const char *const NAMES[] = {TEXT_NAMES_ALWAYS, TEXT_NAMES_WHILE_TALKING, TEXT_NAMES_NEVER, NULL};
	const char *const ORDERS[] = {TEXT_ORDER_JOINED, TEXT_ORDER_LAST_FIRST, NULL};
	const char *const NAME_PLACES[] = {TEXT_NAME_BESIDE, TEXT_NAME_BELOW, NULL};
	const char *const DIRECTIONS[] = {TEXT_LIST_DOWN, TEXT_LIST_ACROSS, NULL};
	OverlayLook *look = &get_preferences()->overlay;
	GtkWidget *place[] = {
		create_place_row(),
		create_percent_row(TEXT_EDGE_DISTANCE, 0, 100, &look->distance, apply_overlay_look),
		create_screen_row(),
	};
	GtkWidget *people[] = {
		create_kept_combo_row(TEXT_QUIET_PEOPLE, QUIET, (int *)&look->quiet, apply_overlay_look),
		create_kept_combo_row(TEXT_PEOPLE_ORDER, ORDERS, &look->shows_last_first, apply_overlay_look),
		create_kept_switch_row(TEXT_SHOW_MYSELF, NULL, &look->shows_own, apply_overlay_look),
		create_kept_number_row(TEXT_MOST_PEOPLE, 1, MOST_OVERLAY_PEOPLE, &look->most_people, apply_overlay_look),
		create_kept_number_row(TEXT_STAY_SECONDS, 0, MOST_OVERLAY_STAY, &look->stay, apply_overlay_look),
	};
	GtkWidget *shape[] = {
		create_kept_combo_row(TEXT_OVERLAY_NAMES, NAMES, (int *)&look->names, apply_overlay_look),
		create_kept_combo_row(TEXT_NAME_PLACE, NAME_PLACES, &look->has_names_below, apply_overlay_look),
		create_kept_combo_row(TEXT_LIST_DIRECTION, DIRECTIONS, &look->runs_across, apply_overlay_look),
		create_percent_row(TEXT_OVERLAY_SIZE, LEAST_OVERLAY_SIZE, MOST_OVERLAY_SIZE, &look->size, apply_overlay_look),
		create_percent_row(TEXT_NAME_BACKGROUND_STRENGTH, 0, 100, &look->background_strength, apply_overlay_look),
		create_percent_row(TEXT_OVERLAY_STRENGTH, LEAST_OVERLAY_STRENGTH, 100, &look->strength, apply_overlay_look),
		create_colors_row(),
	};
	GtkWidget *reset[] = {create_reset_row(view)};
	AdwPreferencesPage *page = ADW_PREFERENCES_PAGE(adw_preferences_page_new());

	add_group(page, place, G_N_ELEMENTS(place));
	add_group(page, people, G_N_ELEMENTS(people));
	add_group(page, shape, G_N_ELEMENTS(shape));
	add_group(page, reset, G_N_ELEMENTS(reset));
	adw_toolbar_view_set_content(view, GTK_WIDGET(page));
}


static void open_page(GtkWidget *row) {
	GtkWidget *view = adw_toolbar_view_new();
	GtkWidget *dialog = gtk_widget_get_ancestor(row, ADW_TYPE_PREFERENCES_DIALOG);

	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), create_sample());
	fill_page(ADW_TOOLBAR_VIEW(view));
	adw_preferences_dialog_push_subpage(ADW_PREFERENCES_DIALOG(dialog), adw_navigation_page_new(view, TEXT_CUSTOMIZE_OVERLAY));
}


GtkWidget *create_overlay_group(Session *session) {
	GtkWidget *group = adw_preferences_group_new();
	gboolean is_offered = has_overlay();
	GtkWidget *shown = create_kept_switch_row(TEXT_OVERLAY, is_offered ? TEXT_OVERLAY_DETAIL : TEXT_OVERLAY_NOT_OFFERED,
		&get_preferences()->shows_overlay, NULL);
	GtkWidget *customize = create_opening_row(TEXT_CUSTOMIZE_OVERLAY, "go-next-symbolic");

	g_signal_connect_swapped(shown, "notify::active", G_CALLBACK(report_call), session);
	g_signal_connect(customize, "activated", G_CALLBACK(open_page), NULL);
	gtk_widget_set_sensitive(shown, is_offered);
	gtk_widget_set_visible(customize, is_offered);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), shown);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), customize);
	return group;
}
