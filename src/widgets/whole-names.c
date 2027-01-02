#include "common/widgets/spacing.h"
#include "widgets/whole-names.h"


static void set_up_name(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data) {
	/* In letters, and a longer one goes on below */
	const int LONGEST_LINE = 40;
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);
	GtkWidget *name = gtk_label_new(NULL);
	GtkWidget *mark = g_object_new(GTK_TYPE_IMAGE, "accessible-role", GTK_ACCESSIBLE_ROLE_PRESENTATION, "icon-name",
		"object-select-symbolic", NULL);

	gtk_label_set_xalign(GTK_LABEL(name), 0);
	gtk_label_set_wrap(GTK_LABEL(name), TRUE);
	gtk_label_set_wrap_mode(GTK_LABEL(name), PANGO_WRAP_WORD_CHAR);
	gtk_label_set_max_width_chars(GTK_LABEL(name), LONGEST_LINE);
	gtk_widget_set_hexpand(name, TRUE);
	gtk_box_append(GTK_BOX(box), name);
	gtk_box_append(GTK_BOX(box), mark);
	gtk_list_item_set_child(item, box);
}


static void show_mark(AdwComboRow *row, GParamSpec *spec, GtkListItem *item) {
	GtkWidget *mark = gtk_widget_get_last_child(gtk_list_item_get_child(item));

	gtk_widget_set_opacity(mark, adw_combo_row_get_selected_item(row) == gtk_list_item_get_item(item));
}


static void bind_name(GtkSignalListItemFactory *factory, GtkListItem *item, AdwComboRow *row) {
	GtkLabel *name = GTK_LABEL(gtk_widget_get_first_child(gtk_list_item_get_child(item)));
	g_auto(GValue) text = G_VALUE_INIT;

	if (gtk_expression_evaluate(adw_combo_row_get_expression(row), gtk_list_item_get_item(item), &text))
		gtk_label_set_text(name, g_value_get_string(&text));
	g_signal_connect(row, "notify::selected-item", G_CALLBACK(show_mark), item);
	show_mark(row, NULL, item);
}


static void unbind_name(GtkSignalListItemFactory *factory, GtkListItem *item, AdwComboRow *row) {
	g_signal_handlers_disconnect_by_data(row, item);
}


GtkListItemFactory *show_whole_names(AdwComboRow *row) {
	g_autoptr(GtkListItemFactory) factory = gtk_signal_list_item_factory_new();

	g_signal_connect(factory, "setup", G_CALLBACK(set_up_name), NULL);
	g_signal_connect_object(factory, "bind", G_CALLBACK(bind_name), row, 0);
	g_signal_connect_object(factory, "unbind", G_CALLBACK(unbind_name), row, 0);
	adw_combo_row_set_list_factory(row, factory);
	return factory;
}
