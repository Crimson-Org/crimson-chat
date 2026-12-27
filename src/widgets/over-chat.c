#include "widgets/over-chat.h"

#define OVER_CHAT "over-chat"


void keep_over_chat(AdwDialog *dialog) {
	g_object_set_data(G_OBJECT(dialog), OVER_CHAT, GINT_TO_POINTER(TRUE));
}


void close_dialogs(AdwApplicationWindow *window, gboolean only_over_chat) {
	g_autoptr(GListModel) dialogs = adw_application_window_get_dialogs(window);

	for (guint index = g_list_model_get_n_items(dialogs); index > 0; index--) {
		g_autoptr(AdwDialog) dialog = g_list_model_get_item(dialogs, index - 1);
		if (dialog && (!only_over_chat || g_object_get_data(G_OBJECT(dialog), OVER_CHAT)))
			adw_dialog_force_close(dialog);
	}
}
