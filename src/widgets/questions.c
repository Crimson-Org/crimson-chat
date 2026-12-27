#include <adwaita.h>

#include "lang/en.h"
#include "widgets/questions.h"

typedef struct {
	QuestionAccepted accepted;
	gpointer data;
	GDestroyNotify free_data;
	GtkWidget *entry;
} Asked;


static void free_asked(gpointer data) {
	Asked *asked = data;

	if (asked->free_data)
		asked->free_data(asked->data);
	g_free(asked);
}


static void answer(AdwAlertDialog *dialog, const char *response, Asked *asked) {
	if (g_str_equal(response, "accept"))
		asked->accepted(asked->entry ? gtk_editable_get_text(GTK_EDITABLE(asked->entry)) : "", asked->data);
}


void ask_question(GtkWidget *parent, const Question *question, QuestionAccepted accepted, gpointer data,
	GDestroyNotify free_data) {
	/* What others see of a reason */
	const int MOST_CHARACTERS = 300;
	AdwAlertDialog *dialog = ADW_ALERT_DIALOG(adw_alert_dialog_new(question->title, question->description));
	Asked *asked = g_new0(Asked, 1);

	*asked = (Asked){accepted, data, free_data, NULL};
	if (question->hint) {
		asked->entry = question->is_secret ? gtk_password_entry_new() : gtk_entry_new();
		g_object_set(asked->entry, "placeholder-text", question->hint, "activates-default", TRUE, NULL);
		if (!question->is_secret)
			gtk_entry_set_max_length(GTK_ENTRY(asked->entry), MOST_CHARACTERS);
		adw_alert_dialog_set_extra_child(dialog, asked->entry);
		adw_dialog_set_focus(ADW_DIALOG(dialog), asked->entry);
	}
	adw_alert_dialog_add_responses(dialog, "cancel", TEXT_CANCEL, "accept", question->accept, NULL);
	adw_alert_dialog_set_response_appearance(dialog, "accept",
		question->is_harmless ? ADW_RESPONSE_SUGGESTED : ADW_RESPONSE_DESTRUCTIVE);
	adw_alert_dialog_set_default_response(dialog, question->hint ? "accept" : "cancel");
	adw_alert_dialog_set_close_response(dialog, "cancel");
	g_object_set_data_full(G_OBJECT(dialog), "asked", asked, free_asked);
	g_signal_connect(dialog, "response", G_CALLBACK(answer), asked);
	adw_dialog_present(ADW_DIALOG(dialog), parent);
}


void ask_to_report(GtkWidget *parent, const char *name, QuestionAccepted accepted, gpointer data,
	GDestroyNotify free_data) {
	g_autofree char *title = g_strdup_printf(TEXT_REPORT_NAMED_TITLE, name);
	const Question question = {.title = title, .description = TEXT_REPORT_DESCRIPTION,
		.accept = TEXT_REPORT, .hint = TEXT_REPORT_HINT};

	ask_question(parent, &question, accepted, data, free_data);
}
