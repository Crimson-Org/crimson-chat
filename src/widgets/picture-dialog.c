#include "lang/en.h"
#include "widgets/picture-dialog.h"


static void add_readable_formats(GtkFileFilter *filter) {
	g_autoptr(GSList) formats = gdk_pixbuf_get_formats();

	for (GSList *format = formats; format; format = format->next) {
		g_auto(GStrv) kinds = gdk_pixbuf_format_get_mime_types(format->data);
		for (guint index = 0; kinds[index]; index++)
			gtk_file_filter_add_mime_type(filter, kinds[index]);
	}
}


void ask_for_picture(GtkWidget *widget, GtkFileFilter *filter, GAsyncReadyCallback picked, gpointer data) {
	g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
	g_autoptr(GtkFileFilter) pictures = filter ? g_object_ref(filter) : gtk_file_filter_new();
	GtkRoot *window = gtk_widget_get_root(widget);

	if (!filter)
		add_readable_formats(pictures);
	gtk_file_dialog_set_title(dialog, TEXT_CHOOSE_PICTURE);
	gtk_file_dialog_set_default_filter(dialog, pictures);
	gtk_file_dialog_open(dialog, GTK_IS_WINDOW(window) ? GTK_WINDOW(window) : NULL, NULL, picked, data);
}
