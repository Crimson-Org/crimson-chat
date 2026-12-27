#pragma once

#include <adwaita.h>

/* Gives a dialog its content with room for a toast over it, since those of the window hide behind the dialog */
void set_dialog_content(AdwDialog *dialog, GtkWidget *content);
/* Shows the text on the dialog, unless it has no room for one */
gboolean show_dialog_toast(AdwDialog *dialog, const char *text);
