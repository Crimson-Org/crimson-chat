#include "common/widgets/spacing.h"
#include "voice/voice-face.h"
#include "voice/voice-pair.h"

typedef struct {
	Session *session;
	/* Whose face `other` is */
	char *user;
	GtkWidget *other, *own;
} VoicePair;


static void free_pair(gpointer data) {
	VoicePair *shown = data;

	g_free(shown->user);
	g_free(shown);
}


GtkWidget *create_voice_pair(Session *session) {
	GtkWidget *pair = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_LARGE);
	VoicePair *shown = g_new0(VoicePair, 1);

	shown->session = session;
	shown->own = create_voice_face(session, NULL, TRUE);
	gtk_box_append(GTK_BOX(pair), shown->own);
	gtk_widget_set_halign(pair, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(pair, GTK_ALIGN_CENTER);
	gtk_widget_set_vexpand(pair, TRUE);
	g_object_set_data_full(G_OBJECT(pair), "pair", shown, free_pair);
	return pair;
}


static void show_other(GtkWidget *pair, VoicePair *shown, const Talker *other) {
	const char *user = shown->session->call.room->other;

	if (g_strcmp0(shown->user, user) != 0) {
		if (shown->other)
			gtk_box_remove(GTK_BOX(pair), shown->other);
		g_free(shown->user);
		shown->user = g_strdup(user);
		shown->other = create_voice_face(shown->session, user, TRUE);
		gtk_box_prepend(GTK_BOX(pair), shown->other);
	}
	show_voice_face(shown->other, other);
}


void show_voice_pair(GtkWidget *pair) {
	VoicePair *shown = g_object_get_data(G_OBJECT(pair), "pair");
	const Call *call = &shown->session->call;
	const Talker absent = {.person = call->room, .quality = QUALITY_EXCELLENT,
		.reach = call->state == CALL_CALLING ? REACH_CALLED : REACH_ABSENT};
	const Talker *other = &absent, *own = NULL;

	for (guint index = 0; index < call->talkers->len; index++) {
		const Talker *talker = call->talkers->pdata[index];
		if (talker->is_own)
			own = talker;
		else
			other = talker;
	}
	show_other(pair, shown, other);
	gtk_widget_set_visible(shown->own, own != NULL);
	if (own)
		show_voice_face(shown->own, own);
}
