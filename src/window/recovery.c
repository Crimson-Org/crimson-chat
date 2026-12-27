#include <adwaita.h>

#include "common/app/browser.h"
#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "widgets/dialog-toasts.h"
#include "widgets/pill-button.h"
#include "widgets/questions.h"
#include "widgets/wrapped-label.h"
#include "window/recovery.h"

struct RecoveryPrompt {
	Session *session;
	/* The key dialog while it is open, or NULL, with the widgets inside it */
	AdwDialog *dialog;
	AdwPasswordEntryRow *key;
	GtkWidget *pages, *waiting, *open_again, *problem, *button, *lost;
	/* The page where the user approves a new key, or NULL */
	char *page;
	gboolean was_needed;
	/* The engine waits for the user to approve a new key, or makes it */
	gboolean is_starting_over;
};


static void set_busy(RecoveryPrompt *prompt, gboolean is_busy) {
	const char *key = gtk_editable_get_text(GTK_EDITABLE(prompt->key));

	gtk_widget_set_sensitive(GTK_WIDGET(prompt->key), !is_busy);
	gtk_widget_set_sensitive(prompt->button, !is_busy && key[0]);
	set_button_busy(prompt->button, is_busy);
	gtk_widget_set_sensitive(prompt->lost, !is_busy);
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
	gtk_widget_set_visible(prompt->open_again, prompt->session->confirms_on_page);
	gtk_widget_set_sensitive(prompt->open_again, FALSE);
	gtk_stack_set_visible_child_name(GTK_STACK(prompt->pages), "waiting");
	start_recovery_over(prompt->session, password);
}


static void click_lost(GtkButton *button, RecoveryPrompt *prompt) {
	const char *description = prompt->session->has_confirmer ? TEXT_START_OVER_DESCRIPTION : TEXT_START_OVER_ALONE;
	const Question question = {.title = TEXT_START_OVER_TITLE, .description = description,
		.accept = TEXT_START_OVER, .hint = prompt->session->confirms_on_page ? NULL : TEXT_PASSWORD, .is_secret = TRUE};

	ask_question(GTK_WIDGET(prompt->dialog), &question, start_over, prompt, NULL);
}


static void show_browser_failure(gpointer data) {
	RecoveryPrompt *prompt = data;

	if (prompt->dialog)
		gtk_label_set_text(GTK_LABEL(prompt->waiting), TEXT_BROWSER_FAILED);
}


static void click_open_again(GtkButton *button, RecoveryPrompt *prompt) {
	gtk_label_set_text(GTK_LABEL(prompt->waiting), TEXT_START_OVER_WAITING);
	open_in_browser(prompt->page, show_browser_failure, prompt);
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


static GtkWidget *add_button(GtkWidget *box, const char *text, const char *style, GCallback clicked,
	RecoveryPrompt *prompt) {
	GtkWidget *button = create_pill_button(text, style);

	g_signal_connect(button, "clicked", clicked, prompt);
	gtk_box_append(GTK_BOX(box), button);
	return button;
}


static GtkWidget *create_waiting_page(RecoveryPrompt *prompt) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_LARGE);
	GtkWidget *spinner = create_loading_spinner();

	gtk_widget_set_halign(spinner, GTK_ALIGN_CENTER);
	prompt->waiting = create_wrapped_label(NULL);
	gtk_box_append(GTK_BOX(box), prompt->waiting);
	gtk_box_append(GTK_BOX(box), spinner);
	prompt->open_again = add_button(box, TEXT_OPEN_PAGE_AGAIN, "suggested-action", G_CALLBACK(click_open_again), prompt);
	add_button(box, TEXT_CANCEL, NULL, G_CALLBACK(click_cancel), prompt);
	gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
	return box;
}


static void add_easiest_way(GtkWidget *box, RecoveryPrompt *prompt) {
	gtk_box_append(GTK_BOX(box), create_wrapped_label(TEXT_EASIEST_WAY));
	add_button(box, TEXT_USE_OTHER_DEVICE, "suggested-action", G_CALLBACK(click_other_device), prompt);
}


static GtkWidget *create_key_page(RecoveryPrompt *prompt) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_LARGE);
	GtkWidget *fields = gtk_list_box_new();
	gboolean has_easier_way = prompt->session->has_confirmer;

	prompt->key = ADW_PASSWORD_ENTRY_ROW(adw_password_entry_row_new());
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(prompt->key), TEXT_KEY_OR_PHRASE);
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(fields), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(fields, "boxed-list");
	gtk_list_box_append(GTK_LIST_BOX(fields), GTK_WIDGET(prompt->key));

	prompt->problem = create_wrapped_label(NULL);
	gtk_widget_add_css_class(prompt->problem, "error");
	gtk_widget_set_visible(prompt->problem, FALSE);

	prompt->button = create_busy_button(prompt->session->must_confirm ? TEXT_CONFIRM_DEVICE : TEXT_UNLOCK,
		has_easier_way ? NULL : "suggested-action");
	gtk_widget_set_sensitive(prompt->button, FALSE);

	if (has_easier_way)
		add_easiest_way(box, prompt);
	gtk_box_append(GTK_BOX(box), create_wrapped_label(has_easier_way ? TEXT_OR_ENTER_KEY : TEXT_UNLOCK_DESCRIPTION));
	gtk_box_append(GTK_BOX(box), fields);
	gtk_box_append(GTK_BOX(box), prompt->problem);
	gtk_box_append(GTK_BOX(box), prompt->button);
	prompt->lost = add_button(box, TEXT_LOST_KEY, "flat", G_CALLBACK(click_lost), prompt);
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


/* No recovery key opens a message whose key was never kept, and only a device that can read it can share that key */
static void explain_locked_message(GtkWidget *parent) {
	AdwDialog *dialog = adw_alert_dialog_new(TEXT_STAYS_LOCKED_TITLE, TEXT_STAYS_LOCKED);

	adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "close", TEXT_CLOSE);
	adw_dialog_present(dialog, parent);
}


void open_unlock_guide(RecoveryPrompt *prompt, GtkWidget *parent) {
	const int DIALOG_WIDTH = 400;
	const Session *session = prompt->session;

	if (prompt->dialog)
		return;
	if (session->is_unlocked && !session->must_confirm) {
		explain_locked_message(parent);
		return;
	}
	GtkWidget *view = adw_toolbar_view_new();
	prompt->dialog = adw_dialog_new();
	adw_dialog_set_title(prompt->dialog, session->must_confirm ? TEXT_CONFIRM_THIS_DEVICE : TEXT_UNLOCK_TITLE);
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
	/* A start over needs the old key no more before the new one is there */
	gboolean is_unlocked = prompt->was_needed && !is_needed && !prompt->is_starting_over;

	if (is_unlocked || !is_signed_in(prompt->session))
		close_unlock_guide(prompt);
	prompt->was_needed = is_needed;
}


void follow_opened_page(RecoveryPrompt *prompt, const char *address) {
	if (!prompt->is_starting_over)
		return;
	g_set_str(&prompt->page, address);
	gtk_label_set_text(GTK_LABEL(prompt->waiting), TEXT_START_OVER_WAITING);
	gtk_widget_set_sensitive(prompt->open_again, TRUE);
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
