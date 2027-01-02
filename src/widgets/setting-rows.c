#include "app/preferences.h"
#include "lang/en.h"
#include "widgets/setting-rows.h"
#include "widgets/whole-names.h"

/* What a row changes in the preferences */
typedef struct {
	int *choice;
	void (*apply)(void);
} Kept;


GtkWidget *create_suffix_button(const char *label, GCallback clicked, gpointer data) {
	GtkWidget *button = gtk_button_new_with_label(label);

	g_signal_connect(button, "clicked", clicked, data);
	gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
	return button;
}


GtkWidget *create_icon_button(const char *icon, const char *tooltip, GCallback clicked, gpointer data) {
	GtkWidget *button = gtk_button_new_from_icon_name(icon);

	gtk_widget_set_tooltip_text(button, tooltip);
	gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
	gtk_widget_add_css_class(button, "flat");
	g_signal_connect(button, "clicked", clicked, data);
	return button;
}


GtkWidget *create_opening_row(const char *title, const char *icon) {
	GtkWidget *row = adw_action_row_new();

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
	gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name(icon));
	return row;
}


GtkWidget *create_switch_row(const char *title, const char *subtitle, gboolean is_on) {
	GtkWidget *row = adw_switch_row_new();

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
	if (subtitle)
		adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
	adw_switch_row_set_active(ADW_SWITCH_ROW(row), is_on);
	return row;
}


GtkWidget *create_combo_row(const char *title, const char *const *choices, guint selected) {
	GtkWidget *row = adw_combo_row_new();
	g_autoptr(GtkStringList) model = gtk_string_list_new(choices);

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
	adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(model));
	adw_combo_row_set_selected(ADW_COMBO_ROW(row), selected);
	return row;
}


GtkWidget *create_long_combo_row(const char *title, const char *const *choices, guint selected) {
	GtkWidget *row = create_combo_row(title, choices, selected);
	g_autoptr(GtkExpression) name = gtk_property_expression_new(GTK_TYPE_STRING_OBJECT, NULL, "string");

	adw_combo_row_set_use_subtitle(ADW_COMBO_ROW(row), TRUE);
	adw_combo_row_set_expression(ADW_COMBO_ROW(row), name);
	show_whole_names(ADW_COMBO_ROW(row));
	return row;
}


static void keep(const Kept *kept, int value) {
	*kept->choice = value;
	if (kept->apply)
		kept->apply();
	save_preferences();
}


static Kept *keep_with(GtkWidget *widget, int *choice, void (*apply)(void)) {
	Kept *kept = g_new(Kept, 1);

	*kept = (Kept){choice, apply};
	g_object_set_data_full(G_OBJECT(widget), "kept", kept, g_free);
	return kept;
}


static void follow_switch(AdwSwitchRow *row, GParamSpec *spec, const Kept *kept) {
	keep(kept, adw_switch_row_get_active(row));
}


GtkWidget *create_kept_switch_row(const char *title, const char *subtitle, gboolean *choice, void (*apply)(void)) {
	GtkWidget *row = create_switch_row(title, subtitle, *choice);

	g_signal_connect(row, "notify::active", G_CALLBACK(follow_switch), keep_with(row, choice, apply));
	return row;
}


static void follow_combo(AdwComboRow *row, GParamSpec *spec, const Kept *kept) {
	keep(kept, (int)adw_combo_row_get_selected(row));
}


GtkWidget *create_kept_combo_row(const char *title, const char *const *choices, int *choice, void (*apply)(void)) {
	GtkWidget *row = create_combo_row(title, choices, (guint)*choice);

	g_signal_connect(row, "notify::selected", G_CALLBACK(follow_combo), keep_with(row, choice, apply));
	return row;
}


static void follow_number(AdwSpinRow *row, GParamSpec *spec, const Kept *kept) {
	keep(kept, (int)adw_spin_row_get_value(row));
}


GtkWidget *create_kept_number_row(const char *title, int least, int most, int *choice, void (*apply)(void)) {
	GtkWidget *row = adw_spin_row_new_with_range(least, most, 1);

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
	adw_spin_row_set_value(ADW_SPIN_ROW(row), *choice);
	g_signal_connect(row, "notify::value", G_CALLBACK(follow_number), keep_with(row, choice, apply));
	return row;
}


static void follow_slider(GtkRange *scale, const Kept *kept) {
	keep(kept, (int)gtk_range_get_value(scale));
}


static char *describe_percent(GtkScale *scale, double value, gpointer data) {
	return g_strdup_printf(TEXT_PERCENT, (int)value);
}


/* Whoever scrolls past a slider means the page, never the slider under the pointer. GTK has no other way to say so, and
 * AdwSpinRow does the same */
static void leave_wheel_to_page(GtkWidget *scale) {
	g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(scale);

	for (guint index = 0; index < g_list_model_get_n_items(controllers); index++) {
		g_autoptr(GtkEventController) controller = g_list_model_get_item(controllers, index);
		if (GTK_IS_EVENT_CONTROLLER_SCROLL(controller))
			gtk_event_controller_set_propagation_phase(controller, GTK_PHASE_NONE);
	}
}


GtkWidget *create_slider(const char *title, int least, int most, int value) {
	const int STEP = 5;
	GtkWidget *scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, least, most, STEP);

	gtk_range_set_value(GTK_RANGE(scale), value);
	leave_wheel_to_page(scale);
	gtk_widget_set_valign(scale, GTK_ALIGN_CENTER);
	gtk_accessible_update_property(GTK_ACCESSIBLE(scale), GTK_ACCESSIBLE_PROPERTY_LABEL, title, -1);
	return scale;
}


void show_percent(GtkWidget *scale) {
	gtk_scale_set_draw_value(GTK_SCALE(scale), TRUE);
	gtk_scale_set_value_pos(GTK_SCALE(scale), GTK_POS_LEFT);
	gtk_scale_set_format_value_func(GTK_SCALE(scale), describe_percent, NULL, NULL);
}


GtkWidget *create_slider_row(const char *title, int least, int most, int *choice, void (*apply)(void), GtkWidget **made) {
	GtkWidget *row = adw_action_row_new();
	GtkWidget *scale = *made = create_slider(title, least, most, *choice);

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
	gtk_widget_set_size_request(scale, SLIDER_WIDTH, -1);
	g_signal_connect(scale, "value-changed", G_CALLBACK(follow_slider), keep_with(scale, choice, apply));
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), scale);
	return row;
}


GtkWidget *create_percent_row(const char *title, int least, int most, int *choice, void (*apply)(void)) {
	GtkWidget *scale;
	GtkWidget *row = create_slider_row(title, least, most, choice, apply, &scale);

	show_percent(scale);
	return row;
}
