#include <adwaita.h>

#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "widgets/dialog-toasts.h"
#include "window/new-room.h"

struct NewRoomPrompt {
	Session *session;
	/* The dialog while it is open, or NULL, with the widgets inside it */
	AdwDialog *dialog;
	AdwEntryRow *name;
	GtkWidget *problem, *button, *button_label, *spinner;
	gboolean is_space;
	char *space_id;
};


static void set_busy(NewRoomPrompt *prompt, gboolean is_busy) {
	const char *name = gtk_editable_get_text(GTK_EDITABLE(prompt->name));

	gtk_widget_set_sensitive(GTK_WIDGET(prompt->name), !is_busy);
	gtk_widget_set_sensitive(prompt->button, !is_busy && name[0]);
	gtk_widget_set_visible(prompt->spinner, is_busy);
	gtk_label_set_text(GTK_LABEL(prompt->button_label), is_busy ? TEXT_CREATING : TEXT_CREATE);
}


static void request_room(NewRoomPrompt *prompt) {
	g_autofree char *name = g_strstrip(g_strdup(gtk_editable_get_text(GTK_EDITABLE(prompt->name))));

	if (!name[0] || !gtk_widget_get_sensitive(GTK_WIDGET(prompt->name)))
		return;
	gtk_widget_set_visible(prompt->problem, FALSE);
	set_busy(prompt, TRUE);
	make_room(prompt->session, name, prompt->is_space, prompt->space_id);
}


static void click_create(GtkButton *button, NewRoomPrompt *prompt) {
	request_room(prompt);
}


static void press_enter(AdwEntryRow *row, NewRoomPrompt *prompt) {
	request_room(prompt);
}


static void follow_typing(GtkEditable *editable, NewRoomPrompt *prompt) {
	g_autofree char *name = g_strstrip(g_strdup(gtk_editable_get_text(editable)));

	gtk_widget_set_visible(prompt->problem, FALSE);
	gtk_widget_set_sensitive(prompt->button, name[0] != '\0');
}


static void forget_dialog(AdwDialog *dialog, NewRoomPrompt *prompt) {
	prompt->dialog = NULL;
}


static GtkWidget *create_wrapped_label(const char *text) {
	GtkWidget *label = gtk_label_new(text);

	gtk_label_set_wrap(GTK_LABEL(label), TRUE);
	gtk_label_set_justify(GTK_LABEL(label), GTK_JUSTIFY_CENTER);
	return label;
}


static GtkWidget *create_dialog_content(NewRoomPrompt *prompt, const char *space_name) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_LARGE);
	g_autofree char *about = prompt->is_space ? g_strdup(TEXT_NEW_SPACE_DESCRIPTION)
		: space_name ? g_strdup_printf(TEXT_NEW_ROOM_IN_SPACE, space_name) : g_strdup(TEXT_NEW_ROOM_DESCRIPTION);
	GtkWidget *fields = gtk_list_box_new();
	GtkWidget *button_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SNUG);

	prompt->name = ADW_ENTRY_ROW(adw_entry_row_new());
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(prompt->name), TEXT_NAME);
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(fields), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(fields, "boxed-list");
	gtk_list_box_append(GTK_LIST_BOX(fields), GTK_WIDGET(prompt->name));

	prompt->problem = create_wrapped_label(NULL);
	gtk_widget_add_css_class(prompt->problem, "error");
	gtk_widget_set_visible(prompt->problem, FALSE);

	prompt->spinner = create_loading_spinner();
	gtk_widget_set_visible(prompt->spinner, FALSE);
	prompt->button_label = gtk_label_new(TEXT_CREATE);
	gtk_box_append(GTK_BOX(button_box), prompt->spinner);
	gtk_box_append(GTK_BOX(button_box), prompt->button_label);
	prompt->button = gtk_button_new();
	gtk_button_set_child(GTK_BUTTON(prompt->button), button_box);
	gtk_widget_add_css_class(prompt->button, "suggested-action");
	gtk_widget_add_css_class(prompt->button, "pill");
	gtk_widget_set_halign(prompt->button, GTK_ALIGN_CENTER);
	gtk_widget_set_sensitive(prompt->button, FALSE);

	gtk_box_append(GTK_BOX(box), create_wrapped_label(about));
	gtk_box_append(GTK_BOX(box), fields);
	gtk_box_append(GTK_BOX(box), prompt->problem);
	gtk_box_append(GTK_BOX(box), prompt->button);
	gtk_widget_set_margin_start(box, SPACING_LARGE);
	gtk_widget_set_margin_end(box, SPACING_LARGE);
	gtk_widget_set_margin_bottom(box, SPACING_LARGE);
	g_signal_connect(prompt->button, "clicked", G_CALLBACK(click_create), prompt);
	g_signal_connect(prompt->name, "entry-activated", G_CALLBACK(press_enter), prompt);
	g_signal_connect(prompt->name, "changed", G_CALLBACK(follow_typing), prompt);
	return box;
}


void open_new_room_dialog(NewRoomPrompt *prompt, GtkWidget *parent, gboolean is_space, const char *space_id,
	const char *space_name) {
	const int DIALOG_WIDTH = 400;

	if (prompt->dialog)
		return;
	prompt->is_space = is_space;
	g_free(prompt->space_id);
	prompt->space_id = is_space ? NULL : g_strdup(space_id);
	GtkWidget *view = adw_toolbar_view_new();
	prompt->dialog = adw_dialog_new();
	adw_dialog_set_title(prompt->dialog, is_space ? TEXT_NEW_SPACE : TEXT_NEW_ROOM);
	adw_dialog_set_content_width(prompt->dialog, DIALOG_WIDTH);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), create_dialog_content(prompt, space_id ? space_name : NULL));
	set_dialog_content(prompt->dialog, view);
	adw_dialog_set_focus(prompt->dialog, GTK_WIDGET(prompt->name));
	g_signal_connect(prompt->dialog, "closed", G_CALLBACK(forget_dialog), prompt);
	adw_dialog_present(prompt->dialog, parent);
}


void show_new_room_answer(NewRoomPrompt *prompt, const char *reason) {
	if (!prompt->dialog) {
		if (reason)
			send_notice(prompt->session, reason);
		return;
	}
	if (!reason) {
		adw_dialog_force_close(prompt->dialog);
		return;
	}
	set_busy(prompt, FALSE);
	gtk_label_set_text(GTK_LABEL(prompt->problem), reason);
	gtk_widget_set_visible(prompt->problem, TRUE);
	gtk_widget_grab_focus(GTK_WIDGET(prompt->name));
}


NewRoomPrompt *create_new_room_prompt(Session *session) {
	NewRoomPrompt *prompt = g_new0(NewRoomPrompt, 1);

	prompt->session = session;
	return prompt;
}
