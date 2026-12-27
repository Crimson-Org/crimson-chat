#include <adwaita.h>

#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "widgets/dialog-toasts.h"
#include "widgets/pill-button.h"
#include "widgets/wrapped-label.h"
#include "window/verification.h"

struct VerificationPrompt {
	Session *session;
	/* The dialog while it is open, or NULL, with the widgets inside it */
	AdwDialog *dialog;
	GtkWidget *content, *title, *description, *emoji, *spinner, *no, *yes;
	/* The comparison ended, so closing the dialog stops nothing */
	gboolean is_over;
	/* It asks whether a device of the account is the user's own */
	gboolean asks_if_own;
};

/* What the dialog says at one step, to the other device and to another person. A button without a label is hidden */
typedef struct {
	const char *title, *description, *no;
} StepTexts;

typedef struct {
	const char *step;
	StepTexts device, person;
	const char *yes;
	gboolean is_waiting, is_over;
} Step;


static void click_no(GtkButton *button, VerificationPrompt *prompt) {
	GtkWidget *window = GTK_WIDGET(gtk_widget_get_root(GTK_WIDGET(button)));
	gboolean is_stranger = prompt->asks_if_own;

	adw_dialog_close(prompt->dialog);
	if (is_stranger)
		gtk_widget_activate_action(window, "win.show-toast", "s", TEXT_VERIFY_NOT_ME_ADVICE);
}


static void click_yes(GtkButton *button, VerificationPrompt *prompt) {
	if (prompt->is_over)
		adw_dialog_close(prompt->dialog);
	else
		answer_verification(prompt->session, TRUE);
}


static void forget_dialog(AdwDialog *dialog, VerificationPrompt *prompt) {
	prompt->dialog = NULL;
	if (!prompt->is_over)
		answer_verification(prompt->session, FALSE);
}


static void open_dialog(VerificationPrompt *prompt, GtkWidget *parent) {
	const int DIALOG_WIDTH = 440;
	GtkWidget *view = adw_toolbar_view_new();
	GtkWidget *box = prompt->content = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_LARGE);
	GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_NORMAL);

	prompt->title = create_wrapped_label(NULL);
	gtk_widget_add_css_class(prompt->title, "title-2");
	prompt->description = create_wrapped_label(NULL);
	prompt->emoji = adw_wrap_box_new();
	adw_wrap_box_set_justify(ADW_WRAP_BOX(prompt->emoji), ADW_JUSTIFY_NONE);
	adw_wrap_box_set_align(ADW_WRAP_BOX(prompt->emoji), 0.5);
	adw_wrap_box_set_child_spacing(ADW_WRAP_BOX(prompt->emoji), SPACING_NORMAL);
	adw_wrap_box_set_line_spacing(ADW_WRAP_BOX(prompt->emoji), SPACING_NORMAL);
	prompt->spinner = create_loading_spinner();
	gtk_widget_set_halign(prompt->spinner, GTK_ALIGN_CENTER);
	prompt->no = create_pill_button(NULL, NULL);
	prompt->yes = create_pill_button(NULL, "suggested-action");
	g_signal_connect(prompt->no, "clicked", G_CALLBACK(click_no), prompt);
	g_signal_connect(prompt->yes, "clicked", G_CALLBACK(click_yes), prompt);
	gtk_box_append(GTK_BOX(buttons), prompt->no);
	gtk_box_append(GTK_BOX(buttons), prompt->yes);
	gtk_widget_set_halign(buttons, GTK_ALIGN_CENTER);
	gtk_box_append(GTK_BOX(box), prompt->title);
	gtk_box_append(GTK_BOX(box), prompt->description);
	gtk_box_append(GTK_BOX(box), prompt->emoji);
	gtk_box_append(GTK_BOX(box), prompt->spinner);
	gtk_box_append(GTK_BOX(box), buttons);
	/* A dialog has a least height, which the shortest step does not fill */
	gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
	gtk_widget_set_focusable(box, TRUE);
	gtk_widget_set_margin_start(box, SPACING_LARGE);
	gtk_widget_set_margin_end(box, SPACING_LARGE);
	gtk_widget_set_margin_bottom(box, SPACING_LARGE);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), box);
	prompt->dialog = adw_dialog_new();
	adw_dialog_set_content_width(prompt->dialog, DIALOG_WIDTH);
	set_dialog_content(prompt->dialog, view);
	g_signal_connect(prompt->dialog, "closed", G_CALLBACK(forget_dialog), prompt);
	adw_dialog_present(prompt->dialog, parent);
}


static void show_emoji(VerificationPrompt *prompt) {
	const int EMOJI_WIDTH = 88;
	g_autoptr(GVariant) list = g_variant_lookup_value(prompt->session->verification, "emoji", G_VARIANT_TYPE("av"));
	gsize count = list ? g_variant_n_children(list) : 0;
	GtkWidget *child;

	while ((child = gtk_widget_get_first_child(prompt->emoji)))
		adw_wrap_box_remove(ADW_WRAP_BOX(prompt->emoji), child);
	for (gsize index = 0; index < count; index++) {
		g_autoptr(GVariant) boxed = g_variant_get_child_value(list, index);
		g_autoptr(GVariant) fields = g_variant_get_variant(boxed);
		const char *symbol = "", *name = "";
		g_variant_lookup(fields, "symbol", "&s", &symbol);
		g_variant_lookup(fields, "name", "&s", &name);
		GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_TIGHT);
		GtkWidget *picture = gtk_label_new(symbol);
		gtk_widget_add_css_class(picture, "verification-emoji");
		gtk_box_append(GTK_BOX(box), picture);
		gtk_box_append(GTK_BOX(box), gtk_label_new(name));
		gtk_widget_set_size_request(box, EMOJI_WIDTH, -1);
		adw_wrap_box_append(ADW_WRAP_BOX(prompt->emoji), box);
	}
	gtk_widget_set_visible(prompt->emoji, count > 0);
}


static void show_button(GtkWidget *button, const char *label) {
	gtk_widget_set_visible(button, label != NULL);
	if (label)
		gtk_button_set_label(GTK_BUTTON(button), label);
}


/* Finds what the dialog says at the step of this name, and tells whether it knows the step */
static gboolean find_step(const char *name, Step *step) {
	const Step STEPS[] = {
		{"asked", {TEXT_VERIFY_ASKED_TITLE, TEXT_VERIFY_ASKED, TEXT_VERIFY_NOT_ME},
			{TEXT_VERIFY_PERSON_ASKED_TITLE, TEXT_VERIFY_PERSON_ASKED, TEXT_VERIFY_NOT_NOW}, TEXT_CONTINUE, FALSE, FALSE},
		{"waiting", {TEXT_VERIFY_WAITING_TITLE, TEXT_VERIFY_WAITING, TEXT_CANCEL},
			{TEXT_VERIFY_PERSON_WAITING_TITLE, TEXT_VERIFY_PERSON_WAITING, TEXT_CANCEL}, NULL, TRUE, FALSE},
		{"starting", {TEXT_VERIFY_EMOJI_TITLE, TEXT_VERIFY_STARTING, TEXT_CANCEL},
			{TEXT_VERIFY_EMOJI_TITLE, TEXT_VERIFY_STARTING, TEXT_CANCEL}, NULL, TRUE, FALSE},
		{"emoji", {TEXT_VERIFY_EMOJI_TITLE, TEXT_VERIFY_EMOJI, TEXT_VERIFY_DIFFERENT},
			{TEXT_VERIFY_EMOJI_TITLE, TEXT_VERIFY_PERSON_EMOJI, TEXT_VERIFY_DIFFERENT}, TEXT_VERIFY_SAME, FALSE, FALSE},
		{"confirming", {TEXT_VERIFY_CONFIRMING_TITLE, TEXT_VERIFY_CONFIRMING, TEXT_CANCEL},
			{TEXT_VERIFY_CONFIRMING_TITLE, TEXT_VERIFY_PERSON_CONFIRMING, TEXT_CANCEL}, NULL, TRUE, FALSE},
		{"done", {TEXT_VERIFY_DONE_TITLE, TEXT_VERIFY_DONE, NULL},
			{TEXT_VERIFY_PERSON_DONE_TITLE, TEXT_VERIFY_PERSON_DONE, NULL}, TEXT_DONE, FALSE, TRUE},
		{"cancelled", {TEXT_VERIFY_STOPPED_TITLE, TEXT_VERIFY_STOPPED, NULL},
			{TEXT_VERIFY_STOPPED_TITLE, TEXT_VERIFY_PERSON_STOPPED, NULL}, TEXT_CLOSE, FALSE, TRUE},
	};

	for (guint index = 0; index < G_N_ELEMENTS(STEPS); index++) {
		if (g_str_equal(STEPS[index].step, name)) {
			*step = STEPS[index];
			return TRUE;
		}
	}
	return FALSE;
}


/* Puts the name in each place that the text has for one */
static void show_text(GtkWidget *label, const char *text, const char *name) {
	g_autoptr(GString) shown = g_string_new(text);

	g_string_replace(shown, "%s", name, 0);
	gtk_label_set_text(GTK_LABEL(label), shown->str);
}


void close_verification(VerificationPrompt *prompt) {
	prompt->is_over = TRUE;
	if (prompt->dialog)
		adw_dialog_force_close(prompt->dialog);
}


void show_verification_step(VerificationPrompt *prompt, GtkWidget *parent) {
	const char *step_name = "", *person = "", *name = "";

	g_variant_lookup(prompt->session->verification, "step", "&s", &step_name);
	g_variant_lookup(prompt->session->verification, "person", "&s", &person);
	g_variant_lookup(prompt->session->verification, "name", "&s", &name);
	/* It ended here or on another device of the user */
	if (g_str_equal(step_name, "closed"))
		close_verification(prompt);
	Step step;
	if (!find_step(step_name, &step))
		return;
	prompt->is_over = step.is_over;
	/* The user closed the dialog, so the end is no news */
	if (!prompt->dialog && step.is_over)
		return;
	if (!prompt->dialog)
		open_dialog(prompt, parent);
	const StepTexts *texts = person[0] ? &step.person : &step.device;
	gboolean is_question = g_str_equal(step_name, "asked");
	prompt->asks_if_own = is_question && !person[0];
	show_text(prompt->title, texts->title, name);
	/* Anyone can take any name, so the question also shows the ID, which nobody else can have */
	show_text(prompt->description, prompt->asks_if_own && name[0] ? TEXT_VERIFY_ASKED_BY : texts->description,
		is_question && person[0] ? person : name);
	gtk_widget_set_visible(prompt->spinner, step.is_waiting);
	show_button(prompt->no, texts->no);
	show_button(prompt->yes, step.yes);
	show_emoji(prompt);
	/* Enter goes on, but never cancels, says that emoji match before the user looked at them, or answers a question that
	 * came while the user typed a message */
	gboolean needs_thought = is_question || g_str_equal(step_name, "emoji");
	adw_dialog_set_focus(prompt->dialog, step.yes && !needs_thought ? prompt->yes : prompt->content);
}


VerificationPrompt *create_verification_prompt(Session *session) {
	VerificationPrompt *prompt = g_new0(VerificationPrompt, 1);

	prompt->session = session;
	return prompt;
}
