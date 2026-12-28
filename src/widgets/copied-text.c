#include "lang/en.h"
#include "widgets/copied-text.h"


void copy_with_toast(GtkWidget *widget, const char *text) {
	gdk_clipboard_set_text(gtk_widget_get_clipboard(widget), text);
	gtk_widget_activate_action(widget, "win.show-toast", "s", TEXT_COPIED);
}
