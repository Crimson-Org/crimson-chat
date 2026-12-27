#include <gtk/gtk.h>

#include "common/widgets/spacing.h"
#include "conversation/labels.h"
#include "conversation/poll-row.h"
#include "widgets/css-class.h"

struct PollRow {
	Session *session;
	GtkWidget *box, *question, *answers;
	/* The poll that shows, whose votes go to this message */
	char *event_id;
};

typedef struct {
	PollRow *row;
	GtkWidget *button, *mark, *text, *count, *share;
	char *id;
} AnswerRow;


static void free_poll_row(gpointer data) {
	PollRow *row = data;

	g_free(row->event_id);
	g_free(row);
}


static void free_answer_row(gpointer data) {
	AnswerRow *answer = data;

	g_free(answer->id);
	g_free(answer);
}


static void click_answer(GtkButton *button, AnswerRow *answer) {
	vote(answer->row->session, answer->row->event_id, answer->id);
}


static GtkWidget *create_answer(PollRow *row) {
	AnswerRow *answer = g_new0(AnswerRow, 1);
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_HAIRLINE);
	GtkWidget *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);

	answer->row = row;
	answer->text = create_label("poll-answer-text");
	gtk_widget_set_hexpand(answer->text, TRUE);
	/* An answer without the user's vote keeps the mark's room, so nothing moves when they vote */
	answer->mark = gtk_image_new_from_icon_name("object-select-symbolic");
	gtk_widget_set_valign(answer->mark, GTK_ALIGN_START);
	answer->count = gtk_label_new(NULL);
	gtk_widget_set_valign(answer->count, GTK_ALIGN_START);
	gtk_widget_add_css_class(answer->count, "numeric");
	answer->share = gtk_progress_bar_new();
	gtk_box_append(GTK_BOX(line), answer->text);
	gtk_box_append(GTK_BOX(line), answer->mark);
	gtk_box_append(GTK_BOX(line), answer->count);
	gtk_box_append(GTK_BOX(box), line);
	gtk_box_append(GTK_BOX(box), answer->share);
	answer->button = gtk_button_new();
	gtk_widget_set_focus_on_click(answer->button, FALSE);
	gtk_button_set_child(GTK_BUTTON(answer->button), box);
	gtk_widget_add_css_class(answer->button, "poll-answer");
	g_signal_connect(answer->button, "clicked", G_CALLBACK(click_answer), answer);
	g_object_set_data_full(G_OBJECT(answer->button), "answer", answer, free_answer_row);
	return answer->button;
}


/* An answer that takes no votes stays readable, so it stops answering clicks rather than turn grey */
static void show_answer(AnswerRow *answer, GVariant *fields, gint64 voters, gboolean hides_votes, gboolean takes_votes) {
	const char *id = "", *text = "";
	gint64 votes = 0;
	gboolean is_chosen = FALSE, is_winner = FALSE;

	g_variant_lookup(fields, "id", "&s", &id);
	g_variant_lookup(fields, "text", "&s", &text);
	g_variant_lookup(fields, "votes", "x", &votes);
	g_variant_lookup(fields, "is-chosen", "b", &is_chosen);
	g_variant_lookup(fields, "is-winner", "b", &is_winner);
	g_autofree char *count = g_strdup_printf("%" G_GINT64_FORMAT, votes);
	g_free(answer->id);
	answer->id = g_strdup(id);
	gtk_label_set_text(GTK_LABEL(answer->text), text);
	gtk_widget_set_opacity(answer->mark, is_chosen ? 1 : 0);
	gtk_accessible_update_state(GTK_ACCESSIBLE(answer->button), GTK_ACCESSIBLE_STATE_PRESSED,
		is_chosen ? GTK_ACCESSIBLE_TRISTATE_TRUE : GTK_ACCESSIBLE_TRISTATE_FALSE, -1);
	gtk_label_set_text(GTK_LABEL(answer->count), count);
	gtk_widget_set_visible(answer->count, !hides_votes);
	gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(answer->share), voters > 0 ? (double)votes / (double)voters : 0);
	gtk_widget_set_visible(answer->share, !hides_votes);
	gtk_widget_set_can_target(answer->button, takes_votes);
	gtk_widget_set_focusable(answer->button, takes_votes);
	set_css_class(answer->button, "winner", is_winner);
}


/* The answers keep their buttons as votes come in, so a click or the keyboard's focus is never lost */
static void show_answers(PollRow *row, GVariant *poll, gint64 voters, gboolean hides_votes, gboolean takes_votes) {
	g_autoptr(GVariant) answers = g_variant_lookup_value(poll, "answers", G_VARIANT_TYPE("av"));
	gsize count = answers ? g_variant_n_children(answers) : 0;
	GtkWidget *button = gtk_widget_get_first_child(row->answers);

	for (gsize index = 0; index < count; index++) {
		g_autoptr(GVariant) boxed = g_variant_get_child_value(answers, index);
		g_autoptr(GVariant) fields = g_variant_get_variant(boxed);
		if (!button) {
			button = create_answer(row);
			gtk_box_append(GTK_BOX(row->answers), button);
		}
		show_answer(g_object_get_data(G_OBJECT(button), "answer"), fields, voters, hides_votes, takes_votes);
		button = gtk_widget_get_next_sibling(button);
	}
	while (button) {
		GtkWidget *next = gtk_widget_get_next_sibling(button);
		gtk_box_remove(GTK_BOX(row->answers), button);
		button = next;
	}
}


void show_poll(PollRow *row, CrimsonMessage *message) {
	const char *question = "";
	gint64 voters = 0;
	gboolean hides_votes = FALSE, has_ended = FALSE;

	gtk_widget_set_visible(row->box, message->poll != NULL);
	if (!message->poll)
		return;
	g_variant_lookup(message->poll, "question", "&s", &question);
	g_variant_lookup(message->poll, "voters", "x", &voters);
	g_variant_lookup(message->poll, "hides-votes", "b", &hides_votes);
	g_variant_lookup(message->poll, "has-ended", "b", &has_ended);
	g_free(row->event_id);
	row->event_id = g_strdup(message->event_id);
	gtk_label_set_text(GTK_LABEL(row->question), question);
	show_answers(row, message->poll, voters, hides_votes, !has_ended && may_write(row->session));
}


GtkWidget *get_poll_widget(PollRow *row) {
	return row->box;
}


PollRow *create_poll_row(Session *session) {
	PollRow *row = g_new0(PollRow, 1);

	row->session = session;
	row->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_SMALL);
	row->question = create_label("poll-question");
	row->answers = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_HAIRLINE);
	gtk_box_append(GTK_BOX(row->box), row->question);
	gtk_box_append(GTK_BOX(row->box), row->answers);
	gtk_widget_add_css_class(row->box, "poll");
	g_object_set_data_full(G_OBJECT(row->box), "poll-row", row, free_poll_row);
	return row;
}
