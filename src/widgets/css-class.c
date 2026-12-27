#include "widgets/css-class.h"


void set_css_class(GtkWidget *widget, const char *css_class, gboolean is_set) {
	if (is_set)
		gtk_widget_add_css_class(widget, css_class);
	else
		gtk_widget_remove_css_class(widget, css_class);
}
