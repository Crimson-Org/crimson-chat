#include "common/widgets/toasts.h"
#include "widgets/dialog-toasts.h"


void set_dialog_content(AdwDialog *dialog, GtkWidget *content) {
	GtkWidget *toasts = adw_toast_overlay_new();

	adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(toasts), content);
	adw_dialog_set_child(dialog, toasts);
}


gboolean show_dialog_toast(AdwDialog *dialog, const char *text) {
	GtkWidget *content = adw_dialog_get_child(dialog);

	if (ADW_IS_PREFERENCES_DIALOG(dialog)) {
		adw_preferences_dialog_add_toast(ADW_PREFERENCES_DIALOG(dialog), create_message_toast(text));
		return TRUE;
	}
	if (!ADW_IS_TOAST_OVERLAY(content))
		return FALSE;
	adw_toast_overlay_add_toast(ADW_TOAST_OVERLAY(content), create_message_toast(text));
	return TRUE;
}
