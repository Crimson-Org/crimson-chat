#include <adwaita.h>

#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "widgets/dialog-toasts.h"
#include "widgets/questions.h"
#include "window/recovery.h"

struct RecoveryPrompt {
	Session *session;
	/* The key dialog while it is open, or NULL, with the widgets inside it */
	AdwDialog *dialog;
	AdwPasswordEntryRow *key;
	GtkWidget *pages, *waiting, *problem, *button, *button_label, *spinner, *lost;
	gboolean was_needed;
	/* The engine waits for the user to approve a new key, or makes it */
	gboolean is_starting_over;
};


static void set_busy(RecoveryPrompt *prompt, gboolean is_busy) {
	const char *key = gtk_editable_get_text(GTK_EDITABLE(prompt->key));

	gtk_widget_set_sensitive(GTK_WIDGET(prompt->key), !is_busy);
	gtk_widget_set_sensitive(prompt->button, !is_busy && key[0]);
	gtk_widget_set_visible(prompt->spinner, is_busy);
	gtk_widget_set_sensitive(prompt->lost, !is_busy);
	gtk_label_set_text(GTK_LABEL(prompt->button_label), is_busy ? TEXT_UNLOCKING : TEXT_UNLOCK);
}


static void request_unlock(RecoveryPrompt *prompt) {
	const char *key = gtk_editable_get_text(GTK_EDITABLE(prompt->key));

	if (!key[0] || !gtk_widget_get_sensitive(GTK_WIDGET(prompt->key)))
		return;
	gtk_widget_set_visible(prompt->problem, FALSE);
	set_busy(prompt, TRUE);
	recover_history(prompt->session, key);
}


static void click_unlock(GtkButton *button, RecoveryPrompt *prompt) {
	request_unlock(prompt);
}


/* The new device shows emoji to compare, and gets the keys once they match */
static void click_other_device(GtkButton *button, RecoveryPrompt *prompt) {
	adw_dialog_force_close(prompt->dialog);
	start_verification(prompt->session, "");
}


static void start_over(const char *password, gpointer data) {
	RecoveryPrompt *prompt = data;

	if (!prompt->dialog)
		return;
	prompt->is_starting_over = TRUE;
	gtk_label_set_text(GTK_LABEL(prompt->waiting), TEXT_START_OVER_WORKING);
	gtk_stack_set_visible_child_name(GTK_STACK(prompt->pages), "waiting");
	start_recovery_over(prompt->session, password);
}


static void click_lost(GtkButton *button, RecoveryPrompt *prompt) {
	const Question question = {.title = TEXT_START_OVER_TITLE, .description = TEXT_START_OVER_DESCRIPTION,
		.accept = TEXT_START_OVER, .hint = prompt->session->confirms_on_page ? NULL : TEXT_PASSWORD, .is_secret = TRUE};

	ask_question(GTK_WIDGET(prompt->dialog), &question, start_over, prompt, NULL);
}


static void click_cancel(GtkButton *button, RecoveryPrompt *prompt) {
	adw_dialog_close(prompt->dialog);
}


static void press_enter(AdwEntryRow *row, RecoveryPrompt *prompt) {
	request_unlock(prompt);
}


static void follow_typing(GtkEditable *editable, RecoveryPrompt *prompt) {
	gtk_widget_set_visible(prompt->problem, FALSE);
	gtk_widget_set_sensitive(prompt->button, gtk_editable_get_text(editable)[0] != '\0');
}


static void end_start_over(RecoveryPrompt *prompt) {
	if (prompt->is_starting_over)
		call_off_recovery_start(prompt->session);
	prompt->is_starting_over = FALSE;
}


static void forget_dialog(AdwDialog *dialog, RecoveryPrompt *prompt) {
	prompt->dialog = NULL;
	end_start_over(prompt);
}


static GtkWidget *create_text(const char *text) {
	GtkWidget *label = gtk_label_new(text);

	gtk_label_set_wrap(GTK_LABEL(label), TRUE);
	gtk_label_set_justify(GTK_LABEL(label), GTK_JUSTIFY_CENTER);
	return label;
}


static GtkWidget *add_button(GtkWidget *box, const char *label, const char *css_class, GCallback clicked,
	RecoveryPrompt *prompt) {
	GtkWidget *button = gtk_button_new_with_label(label);

	gtk_widget_add_css_class(button, css_class);
	gtk_widget_set_halign(button, GTK_ALIGN_CENTER);
	g_signal_connect(button, "clicked", clicked, prompt);
	gtk_box_append(GTK_BOX(box), button);
	return button;
}


static GtkWidget *create_waiting_page(RecoveryPrompt *prompt) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_LARGE);
	GtkWidget *spinner = create_loading_spinner();

	gtk_widget_set_halign(spinner, GTK_ALIGN_CENTER);
	prompt->waiting = create_text(NULL);
	gtk_box_append(GTK_BOX(box), prompt->waiting);
	gtk_box_append(GTK_BOX(box), spinner);
	add_button(box, TEXT_CANCEL, "pill", G_CALLBACK(click_cancel), prompt);
	gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
	return box;
}


static GtkWidget *create_key_page(RecoveryPrompt *prompt) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_LARGE);
	GtkWidget *fields = gtk_list_box_new();
	GtkWidget *button_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SNUG);

	prompt->key = ADW_PASSWORD_ENTRY_ROW(adw_password_entry_row_new());
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(prompt->key), TEXT_RECOVERY_KEY);
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(fields), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(fields, "boxed-list");
	gtk_list_box_append(GTK_LIST_BOX(fields), GTK_WIDGET(prompt->key));

	prompt->problem = create_text(NULL);
	gtk_widget_add_css_class(prompt->problem, "error");
	gtk_widget_set_visible(prompt->problem, FALSE);

	prompt->spinner = create_loading_spinner();
	gtk_widget_set_visible(prompt->spinner, FALSE);
	prompt->button_label = gtk_label_new(TEXT_UNLOCK);
	gtk_box_append(GTK_BOX(button_box), prompt->spinner);
	gtk_box_append(GTK_BOX(button_box), prompt->button_label);
	prompt->button = gtk_button_new();
	gtk_button_set_child(GTK_BUTTON(prompt->button), button_box);
	gtk_widget_add_css_class(prompt->button, "suggested-action");
	gtk_widget_add_css_class(prompt->button, "pill");
	gtk_widget_set_halign(prompt->button, GTK_ALIGN_CENTER);
	gtk_widget_set_sensitive(prompt->button, FALSE);

	gtk_box_append(GTK_BOX(box), create_text(TEXT_UNLOCK_DESCRIPTION));
	gtk_box_append(GTK_BOX(box), fields);
	gtk_box_append(GTK_BOX(box), prompt->problem);
	gtk_box_append(GTK_BOX(box), prompt->button);
	add_button(box, TEXT_USE_OTHER_DEVICE, "flat", G_CALLBACK(click_other_device), prompt);
	prompt->lost = add_button(box, TEXT_LOST_KEY, "flat", G_CALLBACK(click_lost), prompt);
	/* A message can also wait for a key that no recovery key opens, which a new one would not help */
	gtk_widget_set_visible(prompt->lost, prompt->session->needs_recovery);
	g_signal_connect(prompt->button, "clicked", G_CALLBACK(click_unlock), prompt);
	g_signal_connect(prompt->key, "entry-activated", G_CALLBACK(press_enter), prompt);
	g_signal_connect(prompt->key, "changed", G_CALLBACK(follow_typing), prompt);
	return box;
}


static GtkWidget *create_pages(RecoveryPrompt *prompt) {
	prompt->pages = gtk_stack_new();
	gtk_stack_set_transition_type(GTK_STACK(prompt->pages), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
	gtk_stack_add_named(GTK_STACK(prompt->pages), create_key_page(prompt), "key");
	gtk_stack_add_named(GTK_STACK(prompt->pages), create_waiting_page(prompt), "waiting");
	gtk_widget_set_margin_start(prompt->pages, SPACING_LARGE);
	gtk_widget_set_margin_end(prompt->pages, SPACING_LARGE);
	gtk_widget_set_margin_bottom(prompt->pages, SPACING_LARGE);
	return prompt->pages;
}


void open_unlock_guide(RecoveryPrompt *prompt, GtkWidget *parent) {
	const int DIALOG_WIDTH = 400;

	if (prompt->dialog)
		return;
	GtkWidget *view = adw_toolbar_view_new();
	prompt->dialog = adw_dialog_new();
	adw_dialog_set_title(prompt->dialog, TEXT_UNLOCK_TITLE);
	adw_dialog_set_content_width(prompt->dialog, DIALOG_WIDTH);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), create_pages(prompt));
	set_dialog_content(prompt->dialog, view);
	adw_dialog_set_focus(prompt->dialog, GTK_WIDGET(prompt->key));
	g_signal_connect(prompt->dialog, "closed", G_CALLBACK(forget_dialog), prompt);
	adw_dialog_present(prompt->dialog, parent);
}


RecoveryPrompt *create_recovery_prompt(Session *session) {
	RecoveryPrompt *prompt = g_new0(RecoveryPrompt, 1);

	prompt->session = session;
	return prompt;
}


void follow_recovery_need(RecoveryPrompt *prompt) {
	gboolean is_needed = prompt->session->needs_recovery;
	/* A single message may be locked while the rest is not, and then the guide opened for it stays. A start over needs
	 * the old key no more before the new one is there */
	gboolean is_unlocked = prompt->was_needed && !is_needed && !prompt->is_starting_over;

	if (is_unlocked || !is_signed_in(prompt->session))
		close_unlock_guide(prompt);
	prompt->was_needed = is_needed;
}


void follow_opened_page(RecoveryPrompt *prompt) {
	if (prompt->is_starting_over)
		gtk_label_set_text(GTK_LABEL(prompt->waiting), TEXT_START_OVER_WAITING);
}


void close_unlock_guide(RecoveryPrompt *prompt) {
	if (prompt->dialog)
		adw_dialog_force_close(prompt->dialog);
}


gboolean show_recovery_answer(RecoveryPrompt *prompt, const char *reason) {
	if (!prompt->dialog)
		return FALSE;
	if (!reason) {
		close_unlock_guide(prompt);
		return FALSE;
	}
	end_start_over(prompt);
	set_busy(prompt, FALSE);
	gtk_stack_set_visible_child_name(GTK_STACK(prompt->pages), "key");
	gtk_label_set_text(GTK_LABEL(prompt->problem), reason);
	gtk_widget_set_visible(prompt->problem, TRUE);
	gtk_widget_grab_focus(GTK_WIDGET(prompt->key));
	return TRUE;
}
