#pragma once

#include <adwaita.h>

/* Gives a dialog its content with room for a toast over it, since those of the window hide behind the dialog */
void set_dialog_content(AdwDialog *dialog, GtkWidget *content);
/* Shows and takes the toast, unless the dialog has no room for one */
gboolean show_dialog_toast(AdwDialog *dialog, AdwToast *toast);
