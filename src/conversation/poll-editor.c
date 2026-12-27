#include <adwaita.h>

#include "conversation/poll-editor.h"
#include "lang/en.h"
#include "widgets/dialog-toasts.h"

/* The most that Matrix takes */
#define MOST_ANSWERS 20
#define FEWEST_ANSWERS 2

typedef struct {
	Session *session;
	/* The chat and thread that the poll is for, since another may open meanwhile */
	char *room_id, *thread_id;
	/* Runs once the poll goes to the chat that is open */
	void (*sent)(gpointer data);
	gpointer data;
	AdwDialog *dialog;
	GtkWidget *question, *allows_several, *hides_votes, *send;
	/* The group of answers, and its rows, of AdwEntryRow */
	GtkWidget *answers;
	GPtrArray *rows;
} PollEditor;


static void free_editor(gpointer data) {
	PollEditor *editor = data;

	g_ptr_array_unref(editor->rows);
	g_free(editor->room_id);
	g_free(editor->thread_id);
	g_free(editor);
}


static char *read_row(GtkWidget *row) {
	return g_strstrip(g_strdup(gtk_editable_get_text(GTK_EDITABLE(row))));
}


/* The answers without the empty rows, up to a NULL */
static char **read_answers(PollEditor *editor) {
	g_autoptr(GStrvBuilder) answers = g_strv_builder_new();

	for (guint index = 0; index < editor->rows->len; index++) {
		g_autofree char *answer = read_row(editor->rows->pdata[index]);
		if (answer[0])
			g_strv_builder_add(answers, answer);
	}
	return g_strv_builder_end(answers);
}


static void add_answer(PollEditor *editor);


/* The list ends in an empty row, so writing an answer makes room for the next */
static void follow_text(GtkEditable *editable, PollEditor *editor) {
	g_autofree char *question = read_row(editor->question);
	g_auto(GStrv) answers = read_answers(editor);
	g_autofree char *last = read_row(editor->rows->pdata[editor->rows->len - 1]);

	gtk_widget_set_sensitive(editor->send, question[0] && g_strv_length(answers) >= FEWEST_ANSWERS);
	if (last[0] && editor->rows->len < MOST_ANSWERS)
		add_answer(editor);
}


/* Enter goes on to the next row */
static void press_enter(AdwEntryRow *row, PollEditor *editor) {
	guint index = 0;
	guint next = g_ptr_array_find(editor->rows, row, &index) ? index + 1 : 0;

	if (next < editor->rows->len)
		gtk_widget_grab_focus(editor->rows->pdata[next]);
}


static GtkWidget *create_entry(PollEditor *editor, const char *title) {
	GtkWidget *row = adw_entry_row_new();

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
	g_signal_connect(row, "changed", G_CALLBACK(follow_text), editor);
	g_signal_connect(row, "entry-activated", G_CALLBACK(press_enter), editor);
	return row;
}


static void add_answer(PollEditor *editor) {
	g_autofree char *title = g_strdup_printf(TEXT_POLL_ANSWER, editor->rows->len + 1);
	GtkWidget *row = create_entry(editor, title);

	g_ptr_array_add(editor->rows, row);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(editor->answers), row);
}


static void click_send(GtkButton *button, PollEditor *editor) {
	g_autofree char *question = read_row(editor->question);
	g_auto(GStrv) answers = read_answers(editor);

	send_poll(editor->session, &(NewPoll){editor->room_id, editor->thread_id, question, (const char *const *)answers,
		adw_switch_row_get_active(ADW_SWITCH_ROW(editor->allows_several)),
		adw_switch_row_get_active(ADW_SWITCH_ROW(editor->hides_votes))});
	if (is_chat_open(editor->session, editor->room_id, editor->thread_id))
		editor->sent(editor->data);
	adw_dialog_close(editor->dialog);
}


static GtkWidget *add_switch(GtkWidget *group, const char *title) {
	GtkWidget *row = adw_switch_row_new();

	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
	return row;
}


static GtkWidget *create_page(PollEditor *editor) {
	GtkWidget *page = adw_preferences_page_new();
	GtkWidget *question = adw_preferences_group_new();
	GtkWidget *choices = adw_preferences_group_new();

	editor->question = create_entry(editor, TEXT_POLL_QUESTION);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(question), editor->question);
	editor->allows_several = add_switch(choices, TEXT_POLL_SEVERAL);
	editor->hides_votes = add_switch(choices, TEXT_POLL_HIDDEN);
	editor->answers = adw_preferences_group_new();
	for (guint index = 0; index < FEWEST_ANSWERS; index++)
		add_answer(editor);
	adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(question));
	adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(choices));
	/* The answers grow, so they go last */
	adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(editor->answers));
	return page;
}


void open_poll_editor(GtkWidget *parent, Session *session, void (*sent)(gpointer data), gpointer data) {
	const int DIALOG_WIDTH = 420, DIALOG_HEIGHT = 560;
	PollEditor *editor = g_new0(PollEditor, 1);
	GtkWidget *view = adw_toolbar_view_new();
	GtkWidget *bar = adw_header_bar_new();

	editor->session = session;
	editor->sent = sent;
	editor->data = data;
	editor->room_id = g_strdup(session->open_room_id);
	editor->thread_id = g_strdup(session->open_thread_id);
	editor->rows = g_ptr_array_new();
	editor->dialog = adw_dialog_new();
	editor->send = gtk_button_new_with_label(TEXT_SEND);
	gtk_widget_add_css_class(editor->send, "suggested-action");
	gtk_widget_set_sensitive(editor->send, FALSE);
	g_signal_connect(editor->send, "clicked", G_CALLBACK(click_send), editor);
	adw_header_bar_pack_start(ADW_HEADER_BAR(bar), editor->send);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), bar);
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), create_page(editor));
	adw_dialog_set_title(editor->dialog, TEXT_NEW_POLL);
	adw_dialog_set_content_width(editor->dialog, DIALOG_WIDTH);
	adw_dialog_set_content_height(editor->dialog, DIALOG_HEIGHT);
	set_dialog_content(editor->dialog, view);
	adw_dialog_set_focus(editor->dialog, editor->question);
	g_object_set_data_full(G_OBJECT(editor->dialog), "poll-editor", editor, free_editor);
	adw_dialog_present(editor->dialog, parent);
}
