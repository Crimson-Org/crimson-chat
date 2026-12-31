#include "app/preferences.h"
#include "lang/en.h"
#include "widgets/setting-rows.h"

typedef struct {
	int *choice;
	void (*apply)(void);
} PercentRow;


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


static void follow_percent(GtkRange *scale, PercentRow *percent) {
	*percent->choice = (int)gtk_range_get_value(scale);
	if (percent->apply)
		percent->apply();
	save_preferences();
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


GtkWidget *create_percent_row(const char *title, int least, int most, int *choice, void (*apply)(void)) {
	const int SCALE_WIDTH = 240, STEP = 5;
	GtkWidget *row = adw_action_row_new();
	GtkWidget *scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, least, most, STEP);
	PercentRow *percent = g_new(PercentRow, 1);

	*percent = (PercentRow){choice, apply};
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
	gtk_range_set_value(GTK_RANGE(scale), *choice);
	leave_wheel_to_page(scale);
	gtk_scale_set_draw_value(GTK_SCALE(scale), TRUE);
	gtk_scale_set_value_pos(GTK_SCALE(scale), GTK_POS_LEFT);
	gtk_scale_set_format_value_func(GTK_SCALE(scale), describe_percent, NULL, NULL);
	gtk_widget_set_size_request(scale, SCALE_WIDTH, -1);
	gtk_widget_set_valign(scale, GTK_ALIGN_CENTER);
	gtk_accessible_update_property(GTK_ACCESSIBLE(scale), GTK_ACCESSIBLE_PROPERTY_LABEL, title, -1);
	g_object_set_data_full(G_OBJECT(scale), "percent", percent, g_free);
	g_signal_connect(scale, "value-changed", G_CALLBACK(follow_percent), percent);
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), scale);
	return row;
}
