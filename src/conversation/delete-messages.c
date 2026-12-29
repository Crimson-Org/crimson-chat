#include "conversation/delete-messages.h"
#include "lang/en.h"
#include "widgets/questions.h"

typedef struct {
	Session *session;
	/* The chat may be another by the time the user answers */
	char *room_id;
	GPtrArray *messages;
	void (*deleted)(gpointer data);
	gpointer data;
} Deletion;


gboolean can_delete_message(Session *session, CrimsonMessage *message) {
	return !session->previewed_room && (message->is_own || session->can_delete);
}


static void free_deletion(gpointer data) {
	Deletion *deletion = data;

	g_ptr_array_unref(deletion->messages);
	g_free(deletion->room_id);
	g_free(deletion);
}


/* A message that never went out is not on the server, so it only leaves the chat here */
static void delete_all(const char *reason, gpointer data) {
	Deletion *deletion = data;
	g_autoptr(GStrvBuilder) event_ids = g_strv_builder_new();

	for (guint index = 0; index < deletion->messages->len; index++) {
		CrimsonMessage *message = deletion->messages->pdata[index];
		if (message->failed)
			resolve_unsent(deletion->session, deletion->room_id, message->transaction, FALSE);
		else
			g_strv_builder_add(event_ids, message->event_id);
	}
	g_auto(GStrv) sent = g_strv_builder_end(event_ids);
	if (sent[0])
		delete_messages(deletion->session, deletion->room_id, (const char *const *)sent, reason);
	if (deletion->deleted)
		deletion->deleted(deletion->data);
}


void ask_to_delete(GtkWidget *parent, Session *session, GPtrArray *messages, void (*deleted)(gpointer data), gpointer data) {
	Deletion *deletion = g_new(Deletion, 1);
	gboolean is_one = messages->len == 1;
	g_autofree char *title = is_one ? g_strdup(TEXT_DELETE_MESSAGE_TITLE)
		: g_strdup_printf(TEXT_DELETE_MESSAGES_TITLE(messages->len), messages->len);

	*deletion = (Deletion){session, g_strdup(session->open_room_id), g_ptr_array_ref(messages), deleted, data};
	const Question question = {.title = title,
		.description = is_one ? TEXT_DELETE_MESSAGE_DESCRIPTION : TEXT_DELETE_MESSAGES_DESCRIPTION,
		.accept = TEXT_DELETE, .hint = TEXT_REASON_HINT};
	ask_question(parent, &question, delete_all, deletion, free_deletion);
}
