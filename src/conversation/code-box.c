#include "conversation/code-box.h"
#include "lang/en.h"
#include "source/code-colours.h"


void copy_code(GtkWidget *widget, const char *code) {
	gdk_clipboard_set_text(gtk_widget_get_clipboard(widget), code);
	gtk_widget_activate_action(widget, "win.show-toast", "s", TEXT_COPIED);
}


static void copy_label(GtkWidget *button, GtkLabel *code) {
	copy_code(button, gtk_label_get_text(code));
}


static GtkWidget *create_header(GtkLabel *code, const char *language) {
	GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	GtkWidget *name = gtk_label_new(*language ? language : _(TEXT_CODE));
	GtkWidget *button = gtk_button_new_from_icon_name("edit-copy-symbolic");

	gtk_label_set_xalign(GTK_LABEL(name), 0);
	gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
	gtk_widget_set_hexpand(name, TRUE);
	gtk_widget_add_css_class(name, "code-language");
	gtk_widget_set_tooltip_text(button, TEXT_COPY);
	gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
	gtk_widget_set_focus_on_click(button, FALSE);
	gtk_widget_add_css_class(button, "flat");
	g_signal_connect(button, "clicked", G_CALLBACK(copy_label), code);
	gtk_widget_add_css_class(header, "code-header");
	gtk_box_append(GTK_BOX(header), name);
	gtk_box_append(GTK_BOX(header), button);
	return header;
}


GtkWidget *create_code_box(GtkWidget *frame, GtkLabel *code, const char *language) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	GtkSourceLanguage *known = find_code_language(language);

	if (known)
		colour_code(code, known);
	gtk_widget_add_css_class(box, "code-box");
	gtk_box_append(GTK_BOX(box), create_header(code, language));
	gtk_box_append(GTK_BOX(box), frame);
	return box;
}
