#include "widgets/listed-group.h"


static gboolean has_items(GBinding *binding, const GValue *count, GValue *is_visible, gpointer data) {
	g_value_set_boolean(is_visible, g_value_get_uint(count) > 0);
	return TRUE;
}


void hide_while_empty(GtkWidget *widget, GListStore *items) {
	g_object_bind_property_full(items, "n-items", widget, "visible", G_BINDING_SYNC_CREATE, has_items, NULL, NULL, NULL);
}


GtkWidget *list_in_group(GtkWidget *group, GListStore *items, GtkListBoxCreateWidgetFunc create_row, gpointer data) {
	GtkWidget *list = gtk_list_box_new();

	gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(list, "boxed-list");
	gtk_list_box_bind_model(GTK_LIST_BOX(list), G_LIST_MODEL(items), create_row, data, NULL);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), list);
	return list;
}
