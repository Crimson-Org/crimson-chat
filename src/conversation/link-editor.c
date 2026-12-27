#include <adwaita.h>

#include "conversation/formatting.h"
#include "conversation/link-editor.h"
#include "lang/en.h"
#include "widgets/over-chat.h"

typedef struct {
	GtkTextBuffer *buffer;
	AdwAlertDialog *dialog;
	GtkEditable *words, *address;
	gboolean is_new;
} LinkEditor;


/* An old link without its address goes back to plain words */
static void follow_typing(GtkEditable *entry, LinkEditor *editor) {
	const char *needed = gtk_editable_get_text(editor->is_new ? editor->address : editor->words);

	adw_alert_dialog_set_response_enabled(editor->dialog, "write", needed[0] != 0);
}


static void answer(AdwAlertDialog *dialog, const char *response, LinkEditor *editor) {
	if (g_str_equal(response, "write"))
		replace_link(editor->buffer, gtk_editable_get_text(editor->words), gtk_editable_get_text(editor->address));
}


static GtkEditable *add_entry(GtkWidget *list, const char *title, const char *text) {
	GtkWidget *entry = adw_entry_row_new();

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(entry), title);
	gtk_editable_set_text(GTK_EDITABLE(entry), text);
	adw_entry_row_set_activates_default(ADW_ENTRY_ROW(entry), TRUE);
	gtk_list_box_append(GTK_LIST_BOX(list), entry);
	return GTK_EDITABLE(entry);
}


static void free_editor(gpointer data) {
	LinkEditor *editor = data;

	g_object_unref(editor->buffer);
	g_free(editor);
}


void open_link_editor(GtkWidget *parent, GtkTextBuffer *buffer) {
	LinkEditor *editor = g_new(LinkEditor, 1);
	GtkWidget *list = gtk_list_box_new();
	g_autofree char *words = NULL, *address = NULL;

	editor->is_new = !find_link(buffer, &words, &address);
	editor->buffer = g_object_ref(buffer);
	editor->dialog = ADW_ALERT_DIALOG(adw_alert_dialog_new(editor->is_new ? TEXT_ADD_LINK : TEXT_CHANGE_LINK, NULL));
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(list, "boxed-list");
	editor->words = add_entry(list, TEXT_LINK_WORDS, words);
	editor->address = add_entry(list, TEXT_LINK_ADDRESS, address);
	adw_entry_row_set_input_purpose(ADW_ENTRY_ROW(editor->address), GTK_INPUT_PURPOSE_URL);
	adw_alert_dialog_set_extra_child(editor->dialog, list);
	adw_alert_dialog_add_responses(editor->dialog, "cancel", TEXT_CANCEL, "write",
		editor->is_new ? TEXT_ADD : TEXT_SAVE, NULL);
	adw_alert_dialog_set_response_appearance(editor->dialog, "write", ADW_RESPONSE_SUGGESTED);
	adw_alert_dialog_set_default_response(editor->dialog, "write");
	adw_alert_dialog_set_close_response(editor->dialog, "cancel");
	g_signal_connect(editor->words, "changed", G_CALLBACK(follow_typing), editor);
	g_signal_connect(editor->address, "changed", G_CALLBACK(follow_typing), editor);
	follow_typing(NULL, editor);
	g_object_set_data_full(G_OBJECT(editor->dialog), "link-editor", editor, free_editor);
	g_signal_connect(editor->dialog, "response", G_CALLBACK(answer), editor);
	adw_dialog_set_focus(ADW_DIALOG(editor->dialog), GTK_WIDGET(words[0] ? editor->address : editor->words));
	/* What it writes belongs in this chat */
	keep_over_chat(ADW_DIALOG(editor->dialog));
	adw_dialog_present(ADW_DIALOG(editor->dialog), parent);
}
